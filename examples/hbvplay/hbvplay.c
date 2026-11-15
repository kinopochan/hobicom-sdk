/* hbvplay.c -- lib/hbv_play.c の確認用の最小プレイヤー。SD 直下の MOVIE.HBV を再生する。
 *
 *   PCM 分散配置 (tools/hbv_encode.py --stream) なら hbv_play_stream (読みながら、上限なし)、
 *   それ以外は hbv_load + hbv_play (全部読み込む。artix で 509MB、kintex で 253MB まで)。
 *   操作 (キーボード): → / ← で 30 秒進む / 10 秒戻る、PageDown / PageUp で 60 秒、
 *   Enter / Space で停止。終わったら Enter でもう一度。パッドは使わない。
 *
 * 計測付きの版は betty の src/hbvplay.c (betty 版の再生処理を使う)。
 *
 *   cd examples/hbvplay && ../../build.sh hbvplay hbvplay.c ../../lib/hbv.c ../../lib/hbv_play.c
 *   → HBVPLAY.SYS を SD 直下の HOBICOM.SYS に */
#include "iocs.h"
#include "hwmap.h"
#include "lib/hbv.h"
#include <stdint.h>

#define DDR3     0x20000000u
#define WADDR(a) (((uint32_t)(a) - DDR3) >> 4)
#define MMIO(a)  (*(volatile uint32_t *)(uint32_t)(a))
#define GLYR(i)  MMIO(0x0B000200u + ((i) << 2))   /* レイヤ 0 */
#define GCOM(i)  MMIO(0x0B000280u + ((i) << 2))   /* 共通 */
#define KBD_INDEX MMIO(0x020000CCu)
#define KBD_KEYMAP MMIO(0x020000D0u)

/* DDR3 の割り当て (betty の hbvplay と同じ) */
#define RING0    0x20100000u        /* 153600 x 3 */
#define RING1    0x20125800u
#define RING2    0x2014B000u
#define PCM_RING 0x20180000u        /* 256KB */
#define BUF      0x20200000u        /* 読み込みリング / 全読み込み先 */
/* 読み込みリングの大きさは実容量から決める (hw_mem_user_end、hwmap.h)。
 * artix 512MB → 509MB、kintex 256MB → 253MB。以前は 448MB の決め打ちで、
 * kintex では約 253MB 読んだところで IOCS の RAM を上書きして黙って止まった。 */
#define BUF_SIZE ((hw_mem_user_end() - BUF) & ~0xFu)

#define PATH "/MOVIE.HBV"

static unsigned char g_fscache[IOCS_FS_SLOT_BYTES];

/* キーボードの押下状態: bit0 決定 1 ← 2 → 3 PageUp 4 PageDown */
static unsigned keys(void)
{
    uint32_t pg[4];
    for (unsigned i = 0; i < 4u; i++) { KBD_INDEX = i; pg[i] = KBD_KEYMAP; }
    #define KD(kc) ((pg[(kc) >> 5] >> ((kc) & 31u)) & 1u)
    return (KD(0x28) || KD(0x2C) || KD(0x58)) | KD(0x50) << 1 | KD(0x4F) << 2
         | KD(0x4B) << 3 | KD(0x4E) << 4;
    #undef KD
}

static unsigned g_prev;

/* 押された瞬間だけコマンドを返す */
static int input(void)
{
    unsigned k = keys(), e = k & ~g_prev;
    g_prev = k;
    if (e & 1u)  return HBV_IN_STOP;
    if (e & 2u)  return HBV_IN_BACK;
    if (e & 4u)  return HBV_IN_FWD;
    if (e & 8u)  return HBV_IN_BACK_LONG;
    if (e & 16u) return HBV_IN_FWD_LONG;
    return HBV_IN_NONE;
}

static void putu(unsigned v)
{
    char b[12];
    int i = 11;
    b[i] = 0;
    do { b[--i] = (char)('0' + v % 10u); v /= 10u; } while (v);
    iocs_puts(b + i);
}

static void line(unsigned y, const char *s) { iocs_locate(0, y); iocs_puts(s); }

static void progress(uint32_t done, uint32_t total)
{
    iocs_locate(0, 2);
    iocs_puts("BUFFERING ");
    putu(done >> 10); iocs_puts(" / "); putu(total >> 10); iocs_puts(" KB   ");
}

void main(void)
{
    GLYR(0) = WADDR(RING0);
    GLYR(1) = 320 / 8;                           /* STRIDE (8px 語) */
    GLYR(2) = 240;                               /* VHEIGHT */
    GLYR(3) = 0; GLYR(4) = 0; GLYR(5) = 0;
    GCOM(1) = 0;                                 /* BACKDROP 黒 */
    GCOM(0) = 1;                                 /* レイヤ 0 のみ */

    static HbvStats st;
    hbv_set_stats(&st);
    int loaded = 0;
    for (;;) {
        iocs_cls();
        line(0, "HBVPLAY " PATH);
        if (iocs_fs_stat(PATH) <= 0) { line(2, "NOT FOUND"); for (;;) { } }
        for (unsigned i = 0; i < sizeof st; i++) ((unsigned char *)&st)[i] = 0;
        g_prev = keys();

        int r = -2;
        iocs_fs_cache(g_fscache, 1);
        if (!loaded) {
            HbvStreamCfg c = { PATH, BUF, BUF_SIZE, PCM_RING, 0x40000u, RING0, RING1, RING2,
                               64u * 1024, 2000u, 0, progress, input };
            r = hbv_play_stream(&c);
        }
        if (r == -2) {                           /* 分散配置でない → 全部読み込む */
            if (!loaded) {
                line(2, "LOADING...");
                loaded = hbv_load(PATH, BUF, BUF_SIZE);
                if (loaded <= 0) { line(2, "LOAD ERROR"); for (;;) { } }
            }
            iocs_cls();
            r = hbv_play(BUF, (uint32_t)loaded, RING0, RING1, RING2, input, HBV_PLAY_ONCE);
        }
        iocs_fs_cache(0, 0);

        iocs_cls();
        line(0, "HBVPLAY " PATH);
        line(2, r == 0 ? (loaded ? "END (LOADED)" : "END (STREAMING)") : "ERROR ");
        if (r) putu((unsigned)-r);
        iocs_locate(0, 4); iocs_puts("DECODE AVG ");
        putu(st.frames ? st.dec_sum_us / st.frames : 0); iocs_puts(" US  LATE "); putu(st.late);
        iocs_locate(0, 5); iocs_puts("SEEK "); putu(st.seeks);
        iocs_puts("  STALL "); putu(st.stalls); iocs_puts("  REBUF "); putu(st.rebuffers);
        line(7, "ENTER: REPLAY");
        while (keys() & 1u) { }
        while (!(keys() & 1u)) { }
        while (keys() & 1u) { }
    }
}
