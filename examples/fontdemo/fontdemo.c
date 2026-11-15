/* fontdemo.c -- lib/font.c (文字をソフトで描く) の見本。設計: docs/text-draw.md
 *
 *   cd examples/fontdemo
 *   ../../build.sh fontdemo fontdemo.c ../../lib/font.c     → FONTDEMO.SYS
 *   python3 ../../tools/bdf2hfnt.py ../../fonts/misaki_gothic.bdf MISAKI.HFN
 *   python3 ../../tools/bdf2hfnt.py ../../fonts/mplus_j10r.bdf ../../fonts/mplus_j10r-iso.bdf \
 *           ../../fonts/mplus_j10r-jisx0201.bdf MPLUS10.HFN
 *   → SD に FONTDEMO.SYS を HOBICOM.SYS として、MISAKI.HFN / MPLUS10.HFN と一緒に置く
 *
 * 文字列は u8"..." で書いている。build.sh の既定 (2026-11-02 から) ならふつうの "..." も UTF-8 だが、
 * HOBICOM_CHARSET=shift_jis で組むと "..." の日本語は SJIS に変わる。u8"..." はどちらでも UTF-8 のまま。
 *
 * キーを押すと次の画面へ (どのキーでも。押し始めで進む)。
 *   1. テキストの面・16 色 (FONT_TX16)。色 1-15、背景あり / なし、語をまたぐ位置 (x を 1 ずつずらす)
 *   2. テキストの面・1bpp (FONT_TX1)。overlay で面ごとに色。面 0 の本文に、面 1 の帯を重ねる
 *   3. 16bpp (FONT_G16)。M+ をピッチ 10 で 24 行。罫線と下に出る字 (g j y) で 1 ラインの重なりを見る。描く時間も出す
 *   4. 8bpp (FONT_G8) を 16bpp の上に重ねる (インデックス 0 が透過)。窓 (面の一部) に font_fit で折り返す
 *   5. 無い字と壊れた UTF-8 (背景を塗って、空白の幅を見えるようにする) */

#include <stdint.h>
#include "iocs.h"
#include "hwmap.h"
#include "lib/font.h"

#define TCTRL  (*(volatile uint32_t *)SCR_CTRL)           /* [0]overlay [1]ascii_en [3:2]ascii_plane */
#define TPAL   ((volatile uint32_t *)SCR_PAL)             /* テキストの 16 色 */
#define GLYR   ((volatile uint32_t *)SCR_LAYER)           /* レイヤ n は +n*8 語: BASE / STRIDE / VHEIGHT / SCRX / SCRY / KEYCOL */
#define GCOM   ((volatile uint32_t *)(SCR_LAYER + 0x80u)) /* [0] CTRL ([3:0]表示 [7:4]透過 [15:8]モード) [1] backdrop */
#define PAL8   ((volatile uint32_t *)0x0B010000u)         /* 8bpp パレット {レイヤ[1:0], 番号[7:0]} */

/* DDR3 の置き場所 (プログラムとスタックは 0x2000_0000 の近く) */
#define FONT_A   0x20400000u      /* 美咲 (93KB) */
#define FONT_B   0x20440000u      /* M+ (195KB) */
#define FB16     0x20600000u      /* 16bpp 320x240 = 153,600 B */
#define FB8      0x20680000u      /* 8bpp  320x240 =  76,800 B */
#define WORD(a)  (((a) - 0x20000000u) >> 4)   /* レイヤの BASE は 128bit 語の番号 */

#define RGB(r, g, b) (uint32_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3))

static Font misaki, mplus;

/* ---- 小さな道具 ---- */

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

static void fill16(uint32_t c)
{
    volatile uint32_t *w = (volatile uint32_t *)FB16;
    int i;
    for (i = 0; i < 320 * 240 / 2; i++) w[i] = c << 16 | c;
}

static void fill8(uint8_t c)
{
    volatile uint32_t *w = (volatile uint32_t *)FB8;
    uint32_t v = c * 0x01010101u;
    int i;
    for (i = 0; i < 320 * 240 / 4; i++) w[i] = v;
}

static void layer(int n, uint32_t base, int stride_words)
{
    GLYR[n * 8 + 0] = WORD(base);
    GLYR[n * 8 + 1] = (uint32_t)stride_words;
    GLYR[n * 8 + 2] = 240;
    GLYR[n * 8 + 3] = 0;
    GLYR[n * 8 + 4] = 0;
}

/* 画面ごとの初めに: レイヤを降ろし、テキストを消し、テキストの色を決める */
static void page_start(uint32_t tctrl)
{
    static const uint32_t pal16[16] = {
        0, RGB(255,255,255), RGB(255,80,80), RGB(255,170,60), RGB(255,255,80), RGB(120,255,120),
        RGB(80,220,255), RGB(120,140,255), RGB(220,120,255), RGB(255,140,200), RGB(160,160,160),
        RGB(90,90,90), RGB(140,60,20), RGB(30,90,30), RGB(30,40,120), RGB(255,255,200) };
    int i;
    GCOM[0] = 0;
    GCOM[1] = RGB(16, 24, 48);
    TCTRL = tctrl;
    for (i = 0; i < 16; i++) TPAL[i] = pal16[i];
    text_clear();
}

/* ---- 1. テキストの面・16 色 ---- */
static void page_tx16(void)
{
    FontSurf s;
    char num[16];
    int i, x;
    page_start(0);                       /* overlay 0、文字の面なし (16 色で描くときの約束) */
    font_surf_tx16(&s);
    font_puts(&mplus, &s, 4, 2, u8"1. テキストの面・16 色 (FONT_TX16)", 1, FONT_NOBG);
    for (i = 1; i < 16; i++) {           /* 色 1-15。x を 1 ずつずらして語の境目をまたがせる */
        itoa(num, (unsigned)i);
        x = font_puts(&misaki, &s, 4 + i, 16 + i * 9, num, i, FONT_NOBG);
        x = font_puts(&misaki, &s, x + 4, 16 + i * 9, u8"美咲フォントで描く Hobicom ぎゅっと", i, FONT_NOBG);
        font_puts(&misaki, &s, 200 + i, 16 + i * 9, u8"背景つき", 0, i);
    }
    font_puts(&mplus, &s, 4, 162, u8"背景なし (FONT_NOBG) と、背景の色を塗るもの", 15, 14);
    font_puts(&mplus, &s, 4, 176, u8"左端からの位置を 1 ピクセルずつずらしている", 6, FONT_NOBG);
    font_puts(&misaki, &s, 4, 228, u8"キーで次へ", 10, FONT_NOBG);
}

/* ---- 2. テキストの面・1bpp ---- */
static void page_tx1(void)
{
    FontSurf p0, p1, p2;
    int y;
    page_start(1);                       /* overlay 1: 面 0 → パレット 1、面 1 → 2、面 2 → 4 (小さい番号の面が前) */
    TPAL[1] = RGB(255, 255, 255);
    TPAL[2] = RGB(200, 40, 40);
    TPAL[4] = RGB(40, 120, 220);
    font_surf_tx1(&p0, 0);
    font_surf_tx1(&p1, 1);
    font_surf_tx1(&p2, 2);
    font_puts(&mplus, &p0, 4, 2, u8"2. テキストの面・1bpp (FONT_TX1)", 1, FONT_NOBG);
    for (y = 30; y < 150; y += 12) {
        font_puts(&mplus, &p0, 8, y, u8"面 0 の本文。面 1 / 面 2 には触らない", 1, FONT_NOBG);
    }
    /* 面 1 に帯 (背景 1 で塗りつぶし、字は 0 で抜く)。面 0 の白い字が前に出る */
    font_puts(&mplus, &p1, 8, 54, u8"　　　　　　　　　　　　　　　　　　　　", 0, 1);
    /* 面 2 に別の帯を少し斜めにずらして */
    font_puts(&mplus, &p2, 40, 90, u8"面 2 の字は、面 0 の字と重なっても後ろ", 1, 0);
    font_puts(&misaki, &p0, 4, 180, u8"overlay 1 のまま。色はパレット 1 / 2 / 4", 1, FONT_NOBG);
    font_puts(&misaki, &p0, 4, 228, u8"キーで次へ", 1, FONT_NOBG);
}

/* ---- 3. 16bpp: M+ を 24 行 ---- */
static void page_g16(void)
{
    static const char *const lines[6] = {
        u8"┌──────────────┐ 罫線はピッチ 10 でもつながる",
        u8"│ ほびこん SH-2 互換 8 CPU   │ jpgqy の下 (升目 11)",   /* 半角 (5) が混ざるので空白を 2 つ足して 160 にそろえる */
        u8"└──────────────┘ 全角 10 / 半角 5",
        u8"いろはにほへと ちりぬるを わかよたれそ つねならむ",
        u8"The quick brown fox jumps over the lazy dog. 0123",
        u8"ｱｲｳｴｵ ﾊﾝｶｸｶﾅ ｷﾞｭｳ ¥100 「かぎ」『二重』【隅付き】" };
    FontSurf s, t;
    char msg[48], *p;
    uint32_t t0, us;
    int i;
    page_start(0);
    fill16(RGB(8, 12, 28));
    layer(0, FB16, 40);
    GCOM[0] = 0x01;                      /* レイヤ 0 を 16bpp で */
    font_surf_g16(&s, FB16, 640, 320, 240);
    t0 = TMR_US;
    for (i = 0; i < 24; i++) {
        uint32_t c = RGB(140 + i * 4, 255 - i * 6, 120 + i * 5);
        font_puts(&mplus, &s, 0, i * 10, lines[i % 6], c, FONT_NOBG);
    }
    us = TMR_US - t0;
    font_surf_tx16(&t);
    p = itoa(msg, us);
    p[0] = ' '; p[1] = 'u'; p[2] = 's'; p[3] = 0;
    font_puts(&misaki, &t, 232, 232, u8"24 行で ", 4, 0);
    font_puts(&misaki, &t, 264, 232, msg, 4, 0);
}

/* ---- 4. 8bpp を 16bpp に重ねる、窓に折り返し ---- */
static void page_g8(void)
{
    static const char *para =
        u8"窓 (面の一部) を 1 つの FontSurf にして、font_fit で 1 行ぶんずつ切り出し、"
        u8"font_putsn で描いて折り返している。窓の外にははみ出さない。"
        u8"8bpp のレイヤはインデックス 0 が透過なので、後ろの 16bpp のグラデーションが見える。";
    FontSurf s, win;
    const char *q = para;
    int i, x, y, n, wx = 160, wy = 60, ww = 150, wh = 120;
    page_start(0);
    {   /* 後ろ: 16bpp の縦のグラデーション */
        volatile uint16_t *w = (volatile uint16_t *)FB16;
        for (y = 0; y < 240; y++)
            for (x = 0; x < 320; x++) w[y * 320 + x] = (uint16_t)RGB(y, 60, 255 - y);
    }
    fill8(0);
    for (i = 1; i < 256; i++)            /* 8bpp パレット (レイヤ 1): 虹 */
        PAL8[(1 << 8) | i] = (i < 86) ? RGB(255, i * 3, 0) : (i < 171) ? RGB(255 - (i - 85) * 3, 255, (i - 85) * 3)
                                      : RGB(0, 255 - (i - 170) * 3, 255);
    PAL8[(1 << 8) | 255] = RGB(0, 0, 0);
    layer(0, FB16, 40);
    layer(1, FB8, 20);
    GCOM[0] = 0x03 | (0x2 << 4) | (0x1 << 10);   /* レイヤ 0 / 1 を表示、レイヤ 1 は透過あり・8bpp */
    font_surf_g8(&s, FB8, 320, 320, 240);
    font_puts(&mplus, &s, 4, 4, u8"4. 8bpp (FONT_G8) を 16bpp の上に", 200, FONT_NOBG);
    for (i = 0; i < 12; i++)
        font_puts(&misaki, &s, 4 + i * 3, 24 + i * 12, u8"色の番号 ぐるぐる", (uint32_t)(i * 20 + 10), FONT_NOBG);
    font_puts(&mplus, &s, 4, 180, u8"背景を塗った字", 255, 120);
    /* 窓: 枠を描いてから、窓の中だけを指す FontSurf を作る */
    for (x = wx - 2; x < wx + ww + 2; x++) { ((volatile uint8_t *)FB8)[(wy - 2) * 320 + x] = 255;
                                              ((volatile uint8_t *)FB8)[(wy + wh + 1) * 320 + x] = 255; }
    for (y = wy - 2; y < wy + wh + 2; y++) { ((volatile uint8_t *)FB8)[y * 320 + wx - 2] = 255;
                                              ((volatile uint8_t *)FB8)[y * 320 + wx + ww + 1] = 255; }
    font_surf_g8(&win, FB8 + (uint32_t)wy * 320 + (uint32_t)wx, 320, ww, wh);
    for (y = 0; *q; y += 10) {
        n = font_fit(&misaki, q, ww);
        if (n == 0) break;
        font_putsn(&misaki, &win, 0, y, q, n, 255, 60);   /* 窓の高さを超えた行は切られる */
        q += n;
    }
}

/* ---- 5. 無い字と壊れた UTF-8 ---- */
static void page_missing(void)
{
    FontSurf s;
    page_start(0);
    font_surf_tx16(&s);
    font_puts(&mplus, &s, 4, 2, u8"5. 無い字と壊れた UTF-8", 1, FONT_NOBG);
    font_puts(&mplus, &s, 4, 30, u8"美咲に無い字: [€][☃][😀] ← 全角の幅の空白", 1, FONT_NOBG);
    font_puts(&misaki, &s, 4, 50, u8"[€][☃][😀]", 15, 2);
    font_puts(&mplus, &s, 4, 70, u8"M+ に無い字:", 1, FONT_NOBG);
    font_puts(&mplus, &s, 80, 70, u8"[€][☃][😀]", 15, 2);
    font_puts(&mplus, &s, 4, 100, u8"壊れた UTF-8 (1 バイトを 1 字、無い字として):", 1, FONT_NOBG);
    font_puts(&mplus, &s, 4, 116, "[\xE3\x81][\x80][\xF0\x9F]", 15, 2);
    font_puts(&misaki, &s, 4, 228, u8"キーで最初へ", 10, FONT_NOBG);
}

static int key_pressed(void)            /* 何かのキーの押し始め */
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

void main(void)
{
    static void (*const pages[])(void) = { page_tx16, page_tx1, page_g16, page_g8, page_missing };
    int pg = 0;
    iocs_cls();
    if (font_load(&misaki, "MISAKI.HFN", FONT_A, FONT_B - FONT_A) < 0) { iocs_puts("MISAKI.HFN NG"); for (;;) { } }
    if (font_load(&mplus, "MPLUS10.HFN", FONT_B, FB16 - FONT_B) < 0)   { iocs_puts("MPLUS10.HFN NG"); for (;;) { } }
    TCTRL = 0;                           /* IOCS の文字の面を降ろす (ここからは font_* だけで描く) */
    pages[0]();
    for (;;) {
        if (key_pressed()) {
            pg = (pg + 1) % (int)(sizeof pages / sizeof pages[0]);
            pages[pg]();
        }
    }
}
