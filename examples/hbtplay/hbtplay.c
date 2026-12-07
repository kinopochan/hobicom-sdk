/* hbtplay.c -- ほびこんトラッカーの曲 (.HBT) を鳴らす見本。SPDX-License-Identifier: 0BSD
 *
 * SD のルートの .HBT を一覧にして、選んで鳴らす。PCM のトラックも鳴らす。
 * ↑ ↓: 選ぶ  Enter: 鳴らす  Space: 止める
 *
 * 組み方 (SDK の中で):
 *   cd examples/hbtplay
 *   HOBICOM_OPT="-O2 -I../../lib" ../../build.sh hbtplay hbtplay.c ../../lib/htrk.c ../../lib/htrk_file.c ../../lib/htrk_hw.c ../../libc_min.c
 *
 * 使うのは: 1ms 割り込み (htrk_tick_ms を呼ぶ)、曲を置く場所 (下の番地)、PCM の輪のバッファ。
 * 番地は見本の物。自分のプログラムでは空いている所を使う。
 */
#include <stdint.h>
#include "iocs.h"
#include "hwmap.h"
#include "htrk.h"
#include "htrk_file.h"
#include "htrk_hw.h"

#define FILEBUF  0x20400000u               /* ファイルを読む所 (8MB) */
#define FILECAP  0x00800000u
#define PATBUF   0x20C00000u               /* パターン (64 × 256 行 × 24 トラック × 5 = 1.9MB) */
#define PATCELLS (64u * 256u * HTRK_MAXTRK)
#define SMPDATA  0x20E00000u               /* サンプルの中身 (16MB) */
#define SMPCAP   0x01000000u
#define PCMRING  0x21E00000u               /* PCM の輪のバッファ (1024 語 = 16kHz で 128ms) */

static HtrkSong   g_song;
static HtrkIns    g_ins[HTRK_MAXINS];
static uint8_t    g_order[256];
static HtrkSample g_smp[HTRK_MAXSMP];

/* ---- 1ms 割り込み ---- */
#pragma GCC optimize ("no-delayed-branch")
void __attribute__((interrupt_handler)) tick_isr(void) { IRQ_PEND = 0x02u; htrk_tick_ms(); }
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

/* ---- 曲を読む ---- */
static const char *load(const char *path)
{
    int n = iocs_fs_read(path, 0, (int)FILECAP, (void *)FILEBUF);
    if (n <= 0) return "CANNOT READ";
    HtrkLoadBuf lb = { (HtrkCell *)PATBUF, PATCELLS, g_ins, HTRK_MAXINS, g_order,
                       g_smp, HTRK_MAXSMP, (int8_t *)SMPDATA, SMPCAP };
    htrk_stop();                                  /* 鳴らしている曲の置き場を書き換える前に止める */
    int e = htrk_load_mem(&g_song, (const uint8_t *)FILEBUF, (uint32_t)n, &lb);
    if (e == HTRK_E_MAGIC) return "NOT A .HBT FILE";
    if (e == HTRK_E_VERSION) return "NEWER FILE VERSION";
    if (e == HTRK_E_SPACE) return "TOO BIG";
    if (e) return "BROKEN FILE";
    return 0;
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

static int key_down(const unsigned char *k, int code)
{
    for (int i = 2; i < 8; i++) if (k[i] == code) return 1;
    return 0;
}

static int is_hbt(const char *n)
{
    int l = 0;
    while (n[l]) l++;
    return l > 4 && n[l - 4] == '.' && n[l - 3] == 'H' && n[l - 2] == 'B' && n[l - 1] == 'T';
}

#define MAXF 8
static struct iocs_file_info g_f[MAXF];
static int g_nf;

int main(void)
{
    struct iocs_file_info tmp[16];
    unsigned char k[8], prev[8] = {0};
    uint8_t kind[HTRK_MAXTRK], hw[HTRK_MAXTRK];
    int ofs = 0, got, sel = 0, ntrk = 0;
    HtrkStatus st;

    iocs_cls();
    htrk_init();
    irq_init();
    htrk_hw_pcm_init(PCMRING, 1024);              /* PCM を使うなら htrk_play より前に */

    do {
        got = iocs_fs_list("/", ofs, tmp, 16);
        for (int i = 0; i < got && g_nf < MAXF; i++)
            if (!(tmp[i].attr & IOCS_ATTR_DIR) && is_hbt(tmp[i].name)) g_f[g_nf++] = tmp[i];
        ofs += got;
    } while (got == 16);
    iocs_locate(1, 1); iocs_puts("HBT PLAYER (htrk)");
    if (!g_nf) { iocs_locate(1, 3); iocs_puts("NO .HBT FILES ON SD"); }
    for (int i = 0; i < g_nf; i++) { iocs_locate(4, (unsigned)(3 + i)); iocs_puts(g_f[i].name); }
    iocs_locate(1, 28); iocs_puts("UP/DOWN=SELECT  ENTER=PLAY  SPACE=STOP");

    for (;;) {
        for (int i = 0; i < g_nf; i++) { iocs_locate(2, (unsigned)(3 + i)); iocs_puts(i == sel ? ">" : " "); }
        htrk_status(&st);
        iocs_locate(1, 12); iocs_puts("ORD    ROW    SPD    BPM");
        put_hex(5, 12, st.order, 2); put_hex(12, 12, st.row, 2); put_hex(19, 12, st.speed, 2); put_hex(26, 12, st.bpm, 2);
        for (int t = 0; t < ntrk; t++) {             /* トラックごとの音量 (12 本ずつ 2 列) */
            unsigned x = (unsigned)(t < 12 ? 1 : 21), y = (unsigned)(14 + t % 12);
            char bar[9];
            iocs_locate(x, y); iocs_puts(htrk_track_name(kind[t], hw[t]));
            for (int i = 0; i < 8; i++) bar[i] = i < st.level[t] / 2 ? '#' : '.';
            bar[8] = 0;
            iocs_locate(x + 4, y); iocs_puts(bar);
        }
        iocs_getkey(k);
        if (key_down(k, 0x52) && !key_down(prev, 0x52) && sel > 0) sel--;
        if (key_down(k, 0x51) && !key_down(prev, 0x51) && sel < g_nf - 1) sel++;
        if (key_down(k, 0x28) && !key_down(prev, 0x28) && g_nf) {
            char path[20] = "/";
            for (int i = 0; i < 18 && g_f[sel].name[i]; i++) { path[i + 1] = g_f[sel].name[i]; path[i + 2] = 0; }
            const char *err = load(path);
            iocs_locate(1, 10);
            if (err) { iocs_puts(err); iocs_puts("            "); }
            else {
                htrk_play(&g_song, 0, 0);
                ntrk = htrk_layout(&g_song, kind, hw);
                for (unsigned y = 14; y < 26; y++) { iocs_locate(1, y); iocs_puts("                                      "); }
                iocs_locate(1, 10); iocs_puts("PLAYING "); iocs_puts(g_song.name); iocs_puts("                ");
            }
        }
        if (key_down(k, 0x2C) && !key_down(prev, 0x2C)) { htrk_stop(); iocs_locate(1, 10); iocs_puts("STOPPED                         "); }
        for (int i = 0; i < 8; i++) prev[i] = k[i];
    }
    return 0;
}
