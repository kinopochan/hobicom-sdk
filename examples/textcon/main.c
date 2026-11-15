/* main.c -- textcon (仮想テキスト VRAM) の見本。設計: docs/text-draw.md §6 の手順 4
 *
 *   cd examples/textcon
 *   ../../build.sh textcon main.c textcon.c ../../lib/font.c       → TEXTCON.SYS
 *   → SD に TEXTCON.SYS を HOBICOM.SYS として、MISAKI.HFN / MPLUS10.HFN と一緒に置く
 *     (フォントの作り方は examples/fontdemo/fontdemo.c の頭と同じ)
 *
 * 画面:
 *   * 16bpp (レイヤ 0) に、M+ の升目 64 列 x 20 行 (ピッチ 11)。文を流し続ける。
 *     全角と半角の混在、右端での折り返し、スクロール、色。ときどき con_locate で戻って全角の半分に上書きする
 *   * テキストの面 (16 色) の一番下に、美咲で状態 (行数、con_flush にかかった時間)
 *   * キーを押すと止まり、升目の左上 (32 列 x 8 行) を con_draw でテキストの面の右に写す。
 *     同じ升目を 2 か所に写せることの見本。もう一度押すと消して続ける */

#include <stdint.h>
#include "iocs.h"
#include "hwmap.h"
#include "lib/font.h"
#include "textcon.h"

#define TCTRL  (*(volatile uint32_t *)SCR_CTRL)
#define TPAL   ((volatile uint32_t *)SCR_PAL)
#define GLYR   ((volatile uint32_t *)SCR_LAYER)
#define GCOM   ((volatile uint32_t *)(SCR_LAYER + 0x80u))

#define FONT_A   0x20400000u
#define FONT_B   0x20440000u
#define FB16     0x20600000u
#define WORD(a)  (((a) - 0x20000000u) >> 4)
#define RGB(r, g, b) (uint32_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3))

#define COLS 64
#define ROWS 20

static Font misaki, mplus;
static ConCell cells[COLS * ROWS];
static Con con;

static char *itoa(char *p, unsigned v)
{
    char t[12];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) *p++ = t[--n];
    *p = 0;
    return p;
}

static void text_clear(void)
{
    int p, i;
    for (p = 0; p < 4; p++) {
        volatile uint32_t *w = (volatile uint32_t *)TXT_PLANE(p);
        for (i = 0; i < 2400; i++) w[i] = 0;
    }
}

static int key_pressed(void)
{
    static int prev;
    unsigned char k[8];
    int i, n = 0, r;
    iocs_getkey(k);
    for (i = 2; i < 8; i++) n += k[i] != 0;
    r = n > prev;
    prev = n;
    return r;
}

static void wait_vblank(void)
{
    while (VBLANK_LEVEL & 1) { }
    while (!(VBLANK_LEVEL & 1)) { }
}

static const char *const msgs[] = {
    u8"ほびこんは SH-2 互換の CPU で動くホビーコンピュータ。",
    u8"The quick brown fox jumps over the lazy dog. ",
    u8"この行はとても長いので、右端まで来たら次の行へ折り返す。折り返しは升目の単位で、全角の字は半分に割れない。",
    u8"ｱｲｳｴｵ 半角カナと 全角かな が混ざっても升目はそろう。",
    u8"罫線の箱 (ピッチ 11 で縦の線がつながる):\n┌──┐\n│はこ│\n└──┘",   /* 1 行に並べると箱にならない */
    u8"jpgqy ← ピッチ 11 なので下に出る字も欠けない。",
};

static const uint32_t colors[] = {
    RGB(255, 255, 255), RGB(255, 200, 80), RGB(120, 255, 160), RGB(120, 200, 255), RGB(255, 140, 200), RGB(200, 200, 120) };

void main(void)
{
    FontSurf g16, tx;
    uint32_t n = 0, t0, us = 0;
    int paused = 0, i;
    char buf[64], *p;

    iocs_cls();
    if (font_load(&misaki, "MISAKI.HFN", FONT_A, FONT_B - FONT_A) < 0) { iocs_puts("MISAKI.HFN NG"); for (;;) { } }
    if (font_load(&mplus, "MPLUS10.HFN", FONT_B, FB16 - FONT_B) < 0)   { iocs_puts("MPLUS10.HFN NG"); for (;;) { } }

    /* 画面: レイヤ 0 = 16bpp、テキストの面は 16 色 (overlay 0、文字の面なし) */
    TCTRL = 0;
    TPAL[1] = RGB(255, 255, 255); TPAL[2] = RGB(255, 220, 80); TPAL[3] = RGB(30, 40, 90);
    text_clear();
    {
        volatile uint32_t *w = (volatile uint32_t *)FB16;
        for (i = 0; i < 320 * 240 / 2; i++) w[i] = 0;
    }
    GLYR[0] = WORD(FB16); GLYR[1] = 40; GLYR[2] = 240; GLYR[3] = 0; GLYR[4] = 0;
    GCOM[1] = 0;
    GCOM[0] = 0x01;

    font_surf_g16(&g16, FB16, 640, 320, 240);
    font_surf_tx16(&tx);
    con_init(&con, &mplus, cells, COLS, ROWS);
    con_color(&con, RGB(255, 255, 255), RGB(0, 0, 0));
    con_bind(&con, &g16, 0, 0, 11);

    for (;;) {
        if (key_pressed()) {
            paused = !paused;
            if (paused) {   /* 同じ升目の左上を、テキストの面の右に写す (背景は色 3) */
                font_puts(&misaki, &tx, 160, 4, u8"con_draw で写した左上:", 2, 3);
                {
                    /* 写す先の升目の色はテキストの 16 色の番号で描きたいので、写す前に一時的に色を置き換える。
                     * (升目の色は描く面の種類の値なので、16bpp 用の色のままでは 16 色の番号にならない) */
                    static ConCell save[32 * 8];
                    int x, y;
                    for (y = 0; y < 8; y++)
                        for (x = 0; x < 32; x++) {
                            save[y * 32 + x] = cells[y * COLS + x];
                            cells[y * COLS + x].fg = 1;
                            cells[y * COLS + x].bg = 3;
                        }
                    con_draw(&con, &tx, 160, 16, 11, 0, 0, 32, 8);
                    for (y = 0; y < 8; y++)
                        for (x = 0; x < 32; x++) cells[y * COLS + x] = save[y * 32 + x];
                }
            } else {
                text_clear();
            }
        }
        if (paused) continue;

        /* 1 フレームに 1 文 */
        con_color(&con, colors[n % 6], (n % 7 == 3) ? RGB(60, 30, 90) : RGB(0, 0, 0));
        con_puts(&con, msgs[n % 6]);
        con_putc(&con, '\n');
        if (n % 9 == 8) {           /* 1 行前に戻って、全角の字の右半分に半角を上書きする */
            con_locate(&con, 1, con.cy - 1);
            con_color(&con, RGB(255, 60, 60), RGB(0, 0, 0));
            con_puts(&con, "*");
            con_locate(&con, 0, con.cy + 1);
        }
        n++;

        wait_vblank();
        t0 = TMR_US;
        con_flush(&con);
        us = TMR_US - t0;

        /* 状態 (テキストの面の一番下) */
        p = itoa(buf, n);
        p[0] = ' '; p[1] = 0;
        font_puts(&misaki, &tx, 0, 228, u8"行 ", 2, 3);
        i = font_puts(&misaki, &tx, 12, 228, buf, 2, 3);
        p = itoa(buf, us);
        p[0] = ' '; p[1] = 'u'; p[2] = 's'; p[3] = ' '; p[4] = ' '; p[5] = 0;
        i = font_puts(&misaki, &tx, i + 4, 228, u8"flush", 2, 3);
        font_puts(&misaki, &tx, i + 4, 228, buf, 2, 3);
        font_puts(&misaki, &tx, 200, 228, u8"キーで止める / 写す", 1, 3);
    }
}
