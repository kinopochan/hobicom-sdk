/* sndtest.c -- 音の lib (vgm.c と htrk*.c) を実機で確かめる .SYS。SPDX-License-Identifier: 0BSD
 *
 * SD のルートの .VGM と .HBT を一覧にして、選んで鳴らす。どちらも 1ms 割り込みから回す。
 *   ↑ ↓: 選ぶ  Enter: 鳴らす  Space: 止める
 *   B: PCM プレイヤで 1kHz を 0.5 秒 (ゲームの効果音の代わり)。PCM を使わない VGM (OPLL + PSG) を
 *      鳴らしながら押して、VGM がループしても効果音が切れないことを確かめる。
 *      曲が PCM を使っている間 (PCM 入りの VGM、HBT) は効かない (vgm_uses_pcm())
 *
 * 画面: VGM は時間・ループの数、HBT は順番・行・PCM の書き遅れ。下に PCM のレジスタ
 * (CTL = AUD_PCTL の [3:0]、[0] 再生 [1] ループ [2] 16kHz [3] 16bit)。
 *
 * 組み方 (SDK の中で):
 *   cd examples/sndtest
 *   HOBICOM_OPT="-O2 -I../../lib" ../../build.sh sndtest sndtest.c ../../lib/vgm.c ../../lib/vgm_file.c \
 *     ../../lib/lze.c ../../lib/inflate.c ../../lib/htrk.c ../../lib/htrk_file.c ../../lib/htrk_hw.c ../../libc_min.c
 */
#include <stdint.h>
#include "iocs.h"
#include "hwmap.h"
#include "vgm.h"
#include "htrk.h"
#include "htrk_file.h"
#include "htrk_hw.h"

#define FILEBUF  0x20400000u               /* .HBT を読む所 (8MB) */
#define FILECAP  0x00800000u
#define PATBUF   0x20C00000u               /* パターン (1.9MB) */
#define PATCELLS (64u * 256u * HTRK_MAXTRK)
#define SMPDATA  0x20E00000u               /* サンプルの中身 (16MB) */
#define SMPCAP   0x01000000u
#define PCMRING  0x21E00000u               /* htrk の PCM の輪 (1024 語) */
#define BEEPBUF  0x21F00000u               /* B の音 (8000 バイト) */
#define VGMBUF   0x22000000u               /* .VGM を読む所 (8MB)。鳴らしている間はここを読む */
#define VGMDST   0x22800000u               /* .VGZ / .VGL を展開する所 (8MB) */
#define VGMCAP   0x00800000

static HtrkSong   g_song;
static HtrkIns    g_ins[HTRK_MAXINS];
static uint8_t    g_order[256];
static HtrkSample g_smp[HTRK_MAXSMP];

/* ---- 1ms 割り込み: 両方を回す (鳴らしていない方はすぐ戻る) ---- */
#pragma GCC optimize ("no-delayed-branch")
void __attribute__((interrupt_handler)) tick_isr(void) { IRQ_PEND = 0x02u; vgm_pump(); htrk_tick_ms(); }
void __attribute__((interrupt_handler)) stub_isr(void) { }
#pragma GCC reset_options

static uint32_t g_vectab[256] __attribute__((aligned(1024)));

static void irq_init(void)
{
    const volatile uint32_t *rom;
    uint32_t i, sr;
    __asm__ volatile ("mov #0, %0" : "=r"(rom));
    for (i = 0; i < 0x40u; i++) g_vectab[i] = rom[i];
    for (i = 0x40u; i < 256u; i++) g_vectab[i] = (uint32_t)&stub_isr;
    g_vectab[0x41] = (uint32_t)&tick_isr;
    __asm__ volatile ("ldc %0, vbr" : : "r"(g_vectab));
    IRQ_ENABLE = 0x02u;
    __asm__ volatile ("stc sr, %0" : "=r"(sr));
    sr &= ~0xF0u;
    __asm__ volatile ("ldc %0, sr" : : "r"(sr));
}

/* ---- 表示 ---- */
static void put_hex(unsigned x, unsigned y, uint32_t v, int digits)
{
    char b[9];
    for (int i = digits - 1; i >= 0; i--) { b[i] = "0123456789ABCDEF"[v & 15u]; v >>= 4; }
    b[digits] = 0;
    iocs_locate(x, y);
    iocs_puts(b);
}

static void put_dec(unsigned x, unsigned y, uint32_t v, int w)
{
    char b[12];
    for (int i = w - 1; i >= 0; i--) { b[i] = (char)(v || i == w - 1 ? '0' + v % 10 : ' '); v /= 10; }
    b[w] = 0;
    iocs_locate(x, y);
    iocs_puts(b);
}

static void msg(const char *s)
{
    iocs_locate(1, 16);
    iocs_puts("                                      ");
    iocs_locate(1, 16);
    iocs_puts(s);
}

static int key_down(const unsigned char *k, int code)
{
    for (int i = 2; i < 8; i++) if (k[i] == code) return 1;
    return 0;
}

static int ends(const char *n, const char *ext)
{
    int l = 0;
    while (n[l]) l++;
    return l > 4 && n[l - 4] == '.' && n[l - 3] == ext[0] && n[l - 2] == ext[1] && n[l - 1] == ext[2];
}

#define MAXF 12
static struct iocs_file_info g_f[MAXF];
static int g_nf;

enum { NONE, VGM, HBT };
static int g_mode;

static void stop_all(void)
{
    vgm_stop();
    htrk_stop();
    htrk_hw_pcm_release();            /* PCM プレイヤを VGM や B に使わせる。HBT を鳴らすときに reclaim */
    AUD_PCTL = 0;                     /* htrk の輪も止める (htrk_stop も release も PCM プレイヤを止めない) */
    g_mode = NONE;
}

static const char *play_vgm(const char *path)
{
    uint32_t len;
    const uint8_t *v = vgm_load(path, (uint8_t *)VGMBUF, VGMCAP, (uint8_t *)VGMDST, VGMCAP, &len);
    if (!v) return "CANNOT READ VGM";
    if (!vgm_start_mem(v, len)) return "NOT A PLAYABLE VGM";
    g_mode = VGM;
    return 0;
}

static const char *play_hbt(const char *path)
{
    int n = iocs_fs_read(path, 0, (int)FILECAP, (void *)FILEBUF);
    if (n <= 0) return "CANNOT READ HBT";
    HtrkLoadBuf lb = { (HtrkCell *)PATBUF, PATCELLS, g_ins, HTRK_MAXINS, g_order,
                       g_smp, HTRK_MAXSMP, (int8_t *)SMPDATA, SMPCAP };
    int e = htrk_load_mem(&g_song, (const uint8_t *)FILEBUF, (uint32_t)n, &lb);
    if (e == HTRK_E_MAGIC) return "NOT A .HBT FILE";
    if (e == HTRK_E_VERSION) return "NEWER FILE VERSION";
    if (e == HTRK_E_SPACE) return "TOO BIG";
    if (e) return "BROKEN FILE";
    htrk_hw_pcm_reclaim();            /* VGM や B が PCM プレイヤを使ったあとでも輪を張り直す */
    if (!htrk_play(&g_song, 0, 0)) return "CANNOT PLAY";
    g_mode = HBT;
    return 0;
}

/* B: 1kHz 0.5 秒 (8bit unsigned、16kHz、ループなし)。1 周期 16 サンプル */
static void beep(void)
{
    static const uint8_t sine16[16] = { 128, 167, 202, 226, 234, 226, 202, 167, 128, 89, 54, 30, 22, 30, 54, 89 };
    volatile uint8_t *b = (volatile uint8_t *)BEEPBUF;
    for (uint32_t i = 0; i < 8000u; i++) b[i] = sine16[i & 15u];
    uint32_t sta = (BEEPBUF - 0x20000000u) >> 2;
    AUD_PCTL = 0;
    AUD_PSTA = sta;
    AUD_PEND = sta + 8000u / 4u;
    AUD_PCTL = 1u | 4u;
}

int main(void)
{
    struct iocs_file_info tmp[16];
    unsigned char k[8], prev[8] = {0};
    int ofs = 0, got, sel = 0, shown = -1;

    iocs_cls();
    htrk_init();
    irq_init();
    htrk_hw_pcm_init(PCMRING, 1024);  /* htrk の PCM の輪 (htrk_play より前に) */

    do {
        got = iocs_fs_list("/", ofs, tmp, 16);
        for (int i = 0; i < got && g_nf < MAXF; i++)
            if (!(tmp[i].attr & IOCS_ATTR_DIR)
                && (ends(tmp[i].name, "VGM") || ends(tmp[i].name, "VGZ") || ends(tmp[i].name, "HBT")))
                g_f[g_nf++] = tmp[i];
        ofs += got;
    } while (got == 16);

    iocs_locate(1, 1); iocs_puts("SOUND TEST (SDK lib/vgm.c + htrk)");
    if (!g_nf) { iocs_locate(1, 3); iocs_puts("NO .VGM / .HBT FILES ON SD"); }
    for (int i = 0; i < g_nf; i++) { iocs_locate(4, (unsigned)(3 + i)); iocs_puts(g_f[i].name); }
    iocs_locate(1, 26); iocs_puts("UP/DOWN=SELECT ENTER=PLAY SPACE=STOP");
    iocs_locate(1, 27); iocs_puts("B=PCM BEEP (TRY WITH OPLL/PSG VGM)");
    iocs_locate(1, 22); iocs_puts("PCM CTL   STA      END      POS");
    msg("READY");

    for (;;) {
        for (int i = 0; i < g_nf; i++) { iocs_locate(2, (unsigned)(3 + i)); iocs_puts(i == sel ? ">" : " "); }

        if (g_mode != shown) {                            /* 見出しは変わったときだけ書く */
            iocs_locate(1, 18); iocs_puts("                                      ");
            iocs_locate(1, 18);
            if (g_mode == VGM) iocs_puts("TIME            LOOPS");
            if (g_mode == HBT) iocs_puts("ORD    ROW    LOOPS     UNDR");
            shown = g_mode;
        }
        if (g_mode == VGM) {
            VgmStatus st;
            vgm_status(&st);
            put_dec(6, 18, st.played_samples / 441u, 7);      /* 1/100 秒 */
            put_dec(23, 18, st.loops, 4);
        } else if (g_mode == HBT) {
            HtrkStatus st;
            htrk_status(&st);
            put_hex(5, 18, st.order, 2); put_hex(12, 18, st.row, 2);
            put_dec(21, 18, st.loops, 3); put_dec(31, 18, htrk_hw_pcm_underruns(), 5);
        }
        put_hex(5, 23, AUD_PCTL & 0x1Fu, 2);
        put_hex(10, 23, AUD_PSTA, 8); put_hex(19, 23, AUD_PEND, 8); put_hex(28, 23, AUD_PPOS & 0x07FFFFFFu, 8);

        iocs_getkey(k);
        if (key_down(k, 0x52) && !key_down(prev, 0x52) && sel > 0) sel--;
        if (key_down(k, 0x51) && !key_down(prev, 0x51) && sel < g_nf - 1) sel++;
        if (key_down(k, 0x28) && !key_down(prev, 0x28) && g_nf) {
            char path[20] = "/";
            for (int i = 0; i < 18 && g_f[sel].name[i]; i++) { path[i + 1] = g_f[sel].name[i]; path[i + 2] = 0; }
            stop_all();
            msg("LOADING...");
            const char *err = ends(path, "HBT") ? play_hbt(path) : play_vgm(path);
            if (err) msg(err);
            else { msg("PLAYING "); iocs_locate(9, 16); iocs_puts(g_f[sel].name); }
        }
        if (key_down(k, 0x2C) && !key_down(prev, 0x2C)) { stop_all(); msg("STOPPED"); }
        if (key_down(k, 0x05) && !key_down(prev, 0x05)) {           /* B */
            if (g_mode == HBT || vgm_uses_pcm()) msg("B: NOT NOW (SONG USES PCM)");
            else { beep(); msg(g_mode == VGM ? "BEEP (VGM GOING ON)" : "BEEP"); }
        }
        for (int i = 0; i < 8; i++) prev[i] = k[i];
    }
    return 0;
}
