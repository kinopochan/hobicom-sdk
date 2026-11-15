/* font.c -- 文字をソフトで描く。設計: docs/text-draw.md、使い方: font.h
 *
 * メモリには FONT_MEM(番地) を通して触る。実機では番地そのまま。
 * PC の試験 (tests/font_test.c) は FONT_MEM を差し替えて、PC の配列に描かせる。
 * 16bpp の点の書き込みは FONT_ST16 (Betty の PC 版が差し替える)。
 * フォントの番号の表はバイトで読む (ビッグエンディアン。PC でも同じ結果になるように)。 */

#include "font.h"
#include "iocs.h"

#ifndef FONT_MEM
#define FONT_MEM(a) ((void *)(uint32_t)(a))
#endif
/* 16bpp の 1 点の書き込み。メモリをビッグエンディアンで持つ PC のエミュレータ (Betty の PC 版) が差し替える。
 * テキストの面 (32bit 語) と 8bpp (バイト) は並びの問題が無いので差し替え口は無い */
#ifndef FONT_ST16
#define FONT_ST16(p, v) (*(p) = (uint16_t)(v))
#endif

#define TXT_BASE    0x0A000000u   /* テキストの面 0 (hwmap.h の TXT_PLANE_BASE) */
#define TXT_PSTEP   0x00010000u   /* 面ごとの間隔 */
#define TXT_W       320
#define TXT_H       240
#define TXT_STRIDE  40            /* 1 ライン 32bit x 10 語 */

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* ---- フォント ------------------------------------------------------- */

int font_open(Font *f, const void *mem, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)mem;
    uint32_t n, oc, ow, ob;
    if (len < 32 || p[0] != 'H' || p[1] != 'F' || p[2] != 'N' || p[3] != 'T') return -1;
    if (p[4] != 0 || p[5] != 1) return -1;                  /* 版 1 */
    if (p[6] == 0 || p[7] == 0 || p[7] > 4) return -1;      /* 1 行は 4 バイトまで */
    n  = be32(p + 8);
    oc = be32(p + 12);
    ow = be32(p + 16);
    ob = be32(p + 20);
    if (be32(p + 24) != len) return -1;
    if (oc + n * 4 > len || ow + n > len || ob + n * p[6] * p[7] > len) return -1;
    f->maxw = 0;
    {   /* 字の幅も 32 まで (テキストの面で背景を塗る範囲が語 2 つに収まるように) */
        uint32_t i;
        for (i = 0; i < n; i++) {
            if (p[ow + i] > 32) return -1;
            if (p[ow + i] > f->maxw) f->maxw = p[ow + i];
        }
    }
    f->height   = p[6];
    f->rowbytes = p[7];
    f->count    = n;
    f->code     = p + oc;
    f->wid      = p + ow;
    f->bits     = p + ob;
    return 0;
}

int font_load(Font *f, const char *path, uint32_t dst, uint32_t cap)
{
    int fsize = iocs_fs_stat(path);
    int total = 0;
    if (fsize <= 0 || (uint32_t)fsize > cap) return -1;
    while (total < fsize) {
        int got = iocs_fs_read(path, total, fsize - total, FONT_MEM(dst + (uint32_t)total));
        if (got <= 0) return -1;
        total += got;
    }
    if (font_open(f, FONT_MEM(dst), (uint32_t)total) < 0) return -1;
    return total;
}

/* 番号から字の番号 (0..count-1) を探す。無ければ -1 */
static int find(const Font *f, uint32_t cp)
{
    int lo = 0, hi = (int)f->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        uint32_t c = be32(f->code + mid * 4);
        if (c == cp) return mid;
        if (c < cp) lo = mid + 1;
        else        hi = mid - 1;
    }
    return -1;
}

/* 描く字を決める。無い字は U+FFFD、それも無ければ空白 (-1、幅は一番広い字の幅) */
static int glyph(const Font *f, uint32_t cp, int *w)
{
    int i = find(f, cp);
    if (i < 0) i = find(f, 0xFFFDu);
    *w = (i < 0) ? f->maxw : f->wid[i];
    return i;
}

/* UTF-8 を 1 字読む。読んだバイト数を返す (0 = 終わり)。
 * 壊れた並びは 1 バイトを 1 字とし、番号は 0xFFFFFFFF (フォントに無い字) にする。
 * n は読んでよい残りのバイト数 */
static int utf8(const char *s, int n, uint32_t *cp)
{
    const uint8_t *p = (const uint8_t *)s;
    int len, i;
    uint32_t c;
    if (n <= 0 || p[0] == 0) return 0;
    c = p[0];
    if (c < 0x80)              { *cp = c; return 1; }
    else if ((c & 0xE0) == 0xC0) { len = 2; c &= 0x1F; }
    else if ((c & 0xF0) == 0xE0) { len = 3; c &= 0x0F; }
    else if ((c & 0xF8) == 0xF0) { len = 4; c &= 0x07; }
    else                         { *cp = 0xFFFFFFFFu; return 1; }
    if (len > n) { *cp = 0xFFFFFFFFu; return 1; }
    for (i = 1; i < len; i++) {
        if ((p[i] & 0xC0) != 0x80) { *cp = 0xFFFFFFFFu; return 1; }
        c = (c << 6) | (p[i] & 0x3F);
    }
    *cp = c;
    return len;
}

/* ---- 描く先 --------------------------------------------------------- */

static void surf_tx(FontSurf *s, int kind, int plane)
{
    s->kind   = (uint8_t)kind;
    s->plane  = (uint8_t)(plane & 3);
    s->w      = TXT_W;
    s->h      = TXT_H;
    s->base   = TXT_BASE;
    s->stride = TXT_STRIDE;
}

void font_surf_tx1 (FontSurf *s, int plane) { surf_tx(s, FONT_TX1, plane); }
void font_surf_tx16(FontSurf *s)            { surf_tx(s, FONT_TX16, 0); }

static void surf_g(FontSurf *s, int kind, uint32_t base, int stride, int w, int h)
{
    s->kind   = (uint8_t)kind;
    s->plane  = 0;
    s->w      = (uint16_t)w;
    s->h      = (uint16_t)h;
    s->base   = base;
    s->stride = (uint32_t)stride;
}

void font_surf_g16(FontSurf *s, uint32_t base, int stride, int w, int h) { surf_g(s, FONT_G16, base, stride, w, h); }
void font_surf_g8 (FontSurf *s, uint32_t base, int stride, int w, int h) { surf_g(s, FONT_G8,  base, stride, w, h); }

/* ---- 描く ----------------------------------------------------------- */

/* 1 行ぶんの点を語にまとめる (最上位ビットが左端)。
 * **ずらす量を変数にしない。** -m2 の SH-2 には量を変数で決めるシフト命令が無く、
 * libgcc の関数 (__ashrsi3 など) を呼ぶことになる。8 ずつの定数シフトを 4 回にする */
static uint32_t row_bits(const Font *f, int i, int r)
{
    const uint8_t *b;
    uint32_t g = 0;
    int k;
    if (i < 0) return 0;
    b = f->bits + ((uint32_t)i * f->height + r) * f->rowbytes;
    for (k = 0; k < 4; k++) g = (g << 8) | (k < f->rowbytes ? b[k] : 0u);
    return g;
}

/* テキストの面の 1 語に、1 面ぶんを書く。
 *   g = 字の点、m = 背景を塗る範囲 (どちらも語の中の位置に合わせてある)
 *   fgb / bgb = その面のビット (bgb < 0 は背景を塗らない) */
static void tx_word(uint32_t adr, uint32_t g, uint32_t m, int fgb, int bgb)
{
    volatile uint32_t *w = (volatile uint32_t *)FONT_MEM(adr);
    uint32_t ones = 0, zeros = 0, bgm = (bgb < 0) ? 0 : (m & ~g);
    if (fgb) ones  |= g; else zeros |= g;
    if (bgb == 1) ones |= bgm; else if (bgb == 0) zeros |= bgm;
    if (ones | zeros) *w = (*w & ~zeros) | ones;
}

/* テキストの面に 1 字。i < 0 は空白 (点なし) */
static void put_tx(const Font *f, const FontSurf *s, int x, int y, int i, int cw,
                   uint32_t fg, uint32_t bg)
{
    int r, p, p0, p1;
    int gw = f->rowbytes * 8;                     /* 字の点の幅 */
    int span = (cw > gw) ? cw : gw;               /* 触る幅 */
    uint32_t mfull = (cw >= 32) ? 0xFFFFFFFFu : ~(0xFFFFFFFFu >> cw);   /* 背景の範囲 (左詰め) */
    int nw = s->w >> 5;                           /* 1 ラインの語の数 */
    int wi0, off;
    if (s->kind == FONT_TX1) { p0 = p1 = s->plane; }
    else                     { p0 = 0; p1 = 3; }
    if (x + span <= 0 || x >= s->w) return;
    wi0 = x >> 5;                                 /* x < 0 でも算術シフトで左の語 */
    off = x & 31;
    for (r = 0; r < f->height; r++) {
        int yy = y + r, k;
        uint32_t g;
        if (yy < 0 || yy >= s->h) continue;
        g = row_bits(f, i, r);
        for (k = 0; k < 2; k++) {                 /* 字は語 2 つまでにまたがる */
            int wi = wi0 + k;
            uint32_t gk, mk;
            if (k == 0) { gk = g >> off; mk = mfull >> off; }
            else        { if (off == 0) break; gk = g << (32 - off); mk = mfull << (32 - off); }
            if (wi < 0 || wi >= nw || !(gk | mk)) continue;
            for (p = p0; p <= p1; p++) {
                int fgb, bgb;
                if (s->kind == FONT_TX1) { fgb = fg & 1; bgb = (bg == FONT_NOBG) ? -1 : (int)(bg & 1); }
                else { fgb = (fg >> p) & 1; bgb = (bg == FONT_NOBG) ? -1 : (int)((bg >> p) & 1); }
                tx_word(s->base + (uint32_t)p * TXT_PSTEP + (uint32_t)yy * s->stride + (uint32_t)wi * 4,
                        gk, (bg == FONT_NOBG) ? 0 : mk, fgb, bgb);
            }
        }
    }
}

/* グラフィックに 1 字。1 点ずつ。
 * 点はまとめた語の最上位ビットを見て、1 つ進むごとに 1 ビット左へ (定数シフト)。
 * はみ出しは列の範囲 c0..c1 を先に決めて、点ごとには比べない */
static void put_g(const Font *f, const FontSurf *s, int x, int y, int i, int cw,
                  uint32_t fg, uint32_t bg)
{
    int r, c, c0, c1;
    int gw = f->rowbytes * 8;
    int span = (cw > gw) ? cw : gw;
    c0 = (x < 0) ? -x : 0;
    c1 = (x + span > s->w) ? s->w - x : span;
    if (c0 >= c1) return;
    for (r = 0; r < f->height; r++) {
        int yy = y + r;
        uint32_t g, row;
        if (yy < 0 || yy >= s->h) continue;
        g = row_bits(f, i, r);
        for (c = 0; c < c0; c++) g <<= 1;
        row = s->base + (uint32_t)yy * s->stride;
        if (s->kind == FONT_G16) {
            volatile uint16_t *p = (volatile uint16_t *)FONT_MEM(row + (uint32_t)(x + c0) * 2);
            for (c = c0; c < c1; c++, p++, g <<= 1) {
                if (g & 0x80000000u)                 FONT_ST16(p, fg);
                else if (bg != FONT_NOBG && c < cw)  FONT_ST16(p, bg);
            }
        } else {
            volatile uint8_t *p = (volatile uint8_t *)FONT_MEM(row + (uint32_t)(x + c0));
            for (c = c0; c < c1; c++, p++, g <<= 1) {
                if (g & 0x80000000u)                 *p = (uint8_t)fg;
                else if (bg != FONT_NOBG && c < cw)  *p = (uint8_t)bg;
            }
        }
    }
}

int font_putc(const Font *f, const FontSurf *s, int x, int y, uint32_t cp, uint32_t fg, uint32_t bg)
{
    int cw, i = glyph(f, cp, &cw);
    if (s->kind == FONT_TX1 || s->kind == FONT_TX16) put_tx(f, s, x, y, i, cw, fg, bg);
    else                                             put_g (f, s, x, y, i, cw, fg, bg);
    return x + cw;
}

int font_putsn(const Font *f, const FontSurf *s, int x, int y, const char *utf8s, int n,
               uint32_t fg, uint32_t bg)
{
    uint32_t cp;
    int k;
    while ((k = utf8(utf8s, n, &cp)) > 0) {
        x = font_putc(f, s, x, y, cp, fg, bg);
        utf8s += k;
        n -= k;
    }
    return x;
}

int font_puts(const Font *f, const FontSurf *s, int x, int y, const char *utf8s, uint32_t fg, uint32_t bg)
{
    return font_putsn(f, s, x, y, utf8s, 0x7FFFFFFF, fg, bg);
}

/* ---- 測る ----------------------------------------------------------- */

int font_width(const Font *f, const char *utf8s)
{
    uint32_t cp;
    int k, w = 0, cw;
    while ((k = utf8(utf8s, 0x7FFFFFFF, &cp)) > 0) {
        glyph(f, cp, &cw);
        w += cw;
        utf8s += k;
    }
    return w;
}

int font_fit(const Font *f, const char *utf8s, int maxw)
{
    uint32_t cp;
    int k, w = 0, cw, used = 0;
    while ((k = utf8(utf8s + used, 0x7FFFFFFF, &cp)) > 0) {
        glyph(f, cp, &cw);
        if (w + cw > maxw) break;
        w += cw;
        used += k;
    }
    return used;
}
