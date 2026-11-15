/* sdboot.c -- SD カードから HOBICOM.SYS を読んで DDR3 へ展開し、jmp する。
 *
 * **2026-09-07: FatFs 直叩きから IOCS の FS コール経由に変えた。**
 * SD/FatFs は同じブート ROM の iocs.c が持つ (docs/iocs-fatfs.md)。ここは
 * TRAPA #32 で iocs_fs_* を呼ぶだけ。DDR3 側のプログラムと同じ経路を
 * ブートローダ自身も通ることになる (ドッグフーディング)。
 * これ以前: 2026-09-06 に手書き FAT16 直読み → FatFs f_mount/f_open/f_read。
 *
 * **前提: CPU コアのリセットは calib_complete まで保留される**
 * (rtl/hobicom_top.v の RST_CPU、2026-09-06)。このプログラムの
 * 最初の命令が実行される時点で DDR3 は既に使えるので、calib_complete
 * 待ちは要らない。.data/.bss/スタックも最初から DDR3 (firmware/sh2.ld)。
 *
 * 転送先は DDR3 の先頭 0x20000000。フレームバッファと同じ場所だが、
 * リセット時は rtl2/vid_regs.v の r_en が 0 でレイヤを読んでいない。
 */
#include "sdio.h"
#include "iocs.h"

#define LOAD_ADDR 0x20000000u
#define CHUNK     4096      /* 1回の read で転送するバイト数 */

/* 読み込みを O(n) にする 1 スロットのキャッシュ。IOCS_FS_READ を同じ
 * ファイルに対して offset を進めながら繰り返すので、これが無いと毎回
 * open + クラスタチェーン走査になる。128 バイトだけ。 */
static unsigned char fs_cache[IOCS_FS_SLOT_BYTES];

static void msg(const char *s)
{
    iocs_cls();
    iocs_puts(s);
}

static void puthex(unsigned int v, int n) __attribute__((noinline));
static void puthex(unsigned int v, int n)
{
    /* 文字は表引きにしない。mov.b @(r0,rn) が R0 を要り、trapa の前で R0 に
     * 機能番号を置く iocs_putc とぶつかって sh-elf-gcc が落ちる */
    while (n-- > 0) {
        unsigned int d = (v >> (n * 4)) & 0xFu;
        iocs_putc(d < 10 ? '0' + d : 'A' - 10 + d);
    }
}

/* MOUNT NG のとき、何で落ちたかも出す (2026-10-24)。IOCS_SD_INFO:
 *   [7:0] 確定した転送分周 [8] CCS [9] マウント済み。分周が 0 なのに落ちたら
 *   最速で化けている、FLOOR (6) なら探索が全滅。
 * **main から分ける (noinline)。** main に直に書くと sh-elf-gcc が
 * "unable to find a register to spill in class R0_REGS" で落ちた。 */
static void halt_mount(void) __attribute__((noreturn, noinline));
static void halt_mount(void)
{
    unsigned int i;
    iocs_cls();
    iocs_puts("MOUNT NG SD=");
    puthex(iocs_sd_info(), 4);
    /* SD の診断 (sdio.h の SD_DIAG、CPU0 の IRAM) を 16 進で出す (2026-10-30)
     *   2 行目: 応答待ちで読んだ数 + 読んだバイト 16 個
     *   3 行目: SPI_CTRL の分周の読み戻し + コマンドの数
     *   4-5 行目: {コマンド番号, R1} を 6 個ずつ */
    iocs_locate(0, 1);
    for (i = 0; i <= 0x10; i++) puthex(SD_DIAG[i], 2);
    iocs_locate(0, 2);
    puthex(SD_DIAG[0x11], 2); iocs_putc(' '); puthex(SD_DIAG[0x12], 2);
    for (i = 0; i < 24; i++) {
        if ((i % 12) == 0) iocs_locate(0, 3 + i / 12);
        puthex(SD_DIAG[0x13 + i], 2);
        if (i & 1) iocs_putc(' ');
    }
    cs(0);
    for (;;) { }
}

static void halt_msg(const char *s) __attribute__((noreturn));
static void halt_msg(const char *s)
{
    msg(s);
    cs(0);
    for (;;) { }
}

int main(void)
{
    unsigned char *dst = (unsigned char *)LOAD_ADDR;
    int off = 0;
    int n;

    /* ---- 画面初期化 (zero の screen_init() 相当) ---- */
    TPAL[1] = 0x000003E0;   /* ASCII 前景 (緑) */
    TPAL[2] = 0x000003E0;   /* 漢字 前景 (同色。混在行で色が変わらないように) */
    *TCTRL  = TCTRL_DEFAULT;   /* ASCII=面0, overlay=1 */
    iocs_cls();

    /* ---- IOCS 疎通確認: BEEP を TRAPA #32 経由で鳴らす ---- */
    iocs_call(IOCS_BEEP);

    if (iocs_fs_mount(0) < 0) halt_mount();
    iocs_fs_cache(fs_cache, 1);

    if (iocs_fs_stat("HOBICOM.SYS") < 0) halt_msg("HOBICOM.SYS NOT FOUND");

    msg("LOAD");
    for (;;) {
        n = iocs_fs_read("HOBICOM.SYS", off, CHUNK, dst);
        if (n < 0) halt_msg("READ NG");
        if (n == 0) break;                 /* EOF */
        dst += n;
        off += n;
        beat();                            /* 画面と独立した生存確認 (LED) */
        if (n < CHUNK) break;              /* 最後の半端ぶんを読み終えた */
    }

    iocs_fs_cache(0, 0);   /* 後始末。ジャンプ後は別プログラムの領土 */

    /* ---- ジャンプ ---- */
    msg("JUMP");
    ((void (*)(void))LOAD_ADDR)();

    halt_msg("RETURNED");      /* 戻ってきたら異常 */
}
