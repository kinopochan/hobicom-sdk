/* textcon.c -- 仮想テキスト VRAM (lib/font.c の上に組んだ見本)。使い方: textcon.h */

#include "textcon.h"

#define AT(c, x, y) ((c)->cell[(y) * (c)->cols + (x)])

/* UTF-8 を 1 字 (lib/font.c と同じ決まり: 壊れた並びは 1 バイトで、フォントに無い字) */
static int utf8(const char *s, uint32_t *cp)
{
    const uint8_t *p = (const uint8_t *)s;
    int len, i;
    uint32_t v;
    if (!p[0]) return 0;
    v = p[0];
    if (v < 0x80)                { *cp = v; return 1; }
    else if ((v & 0xE0) == 0xC0) { len = 2; v &= 0x1F; }
    else if ((v & 0xF0) == 0xE0) { len = 3; v &= 0x0F; }
    else if ((v & 0xF8) == 0xF0) { len = 4; v &= 0x07; }
    else                         { *cp = 0xFFFFFFFFu; return 1; }
    for (i = 1; i < len; i++) {
        if ((p[i] & 0xC0) != 0x80) { *cp = 0xFFFFFFFFu; return 1; }
        v = (v << 6) | (p[i] & 0x3F);
    }
    *cp = v;
    return len;
}

/* その字が升目をいくつ使うか (1 か 2) */
static int cells_of(const Con *c, uint32_t cp)
{
    char b[5];
    int w;
    /* font_width は UTF-8 を受けるので、1 字ぶんを組み立てて測る */
    if (cp < 0x80)         { b[0] = (char)cp; b[1] = 0; }
    else if (cp < 0x800)   { b[0] = (char)(0xC0 | cp >> 6); b[1] = (char)(0x80 | (cp & 0x3F)); b[2] = 0; }
    else if (cp < 0x10000) { b[0] = (char)(0xE0 | cp >> 12); b[1] = (char)(0x80 | (cp >> 6 & 0x3F));
                             b[2] = (char)(0x80 | (cp & 0x3F)); b[3] = 0; }
    else                   { b[0] = (char)(0xF0 | cp >> 18); b[1] = (char)(0x80 | (cp >> 12 & 0x3F));
                             b[2] = (char)(0x80 | (cp >> 6 & 0x3F)); b[3] = (char)(0x80 | (cp & 0x3F)); b[4] = 0; }
    w = font_width(c->font, b);
    return (w > c->cellw) ? 2 : 1;
}

void con_init(Con *c, const Font *f, ConCell *cells, int cols, int rows)
{
    c->font  = f;
    c->cell  = cells;
    c->cols  = cols;
    c->rows  = (rows > CON_MAXROWS) ? CON_MAXROWS : rows;
    c->cellw = (f->maxw + 1) / 2;
    c->fg = 1;
    c->bg = 0;
    c->vx = c->vy = 0;
    c->pitch = f->height;
    font_surf_tx16(&c->surf);
    con_clear(c);
}

void con_color(Con *c, uint32_t fg, uint32_t bg) { c->fg = fg; c->bg = bg; }

void con_locate(Con *c, int x, int y)
{
    c->cx = (x < 0) ? 0 : (x >= c->cols) ? c->cols - 1 : x;
    c->cy = (y < 0) ? 0 : (y >= c->rows) ? c->rows - 1 : y;
}

static void blank(Con *c, int x, int y)
{
    ConCell *e = &AT(c, x, y);
    e->cp = 0;
    e->fg = c->fg;
    e->bg = c->bg;
}

void con_clear(Con *c)
{
    int x, y;
    for (y = 0; y < c->rows; y++) {
        for (x = 0; x < c->cols; x++) blank(c, x, y);
        c->dirty[y] = 1;
    }
    c->cx = c->cy = 0;
}

static void scroll(Con *c)
{
    int x, y;
    for (y = 1; y < c->rows; y++) {
        for (x = 0; x < c->cols; x++) AT(c, x, y - 1) = AT(c, x, y);
        c->dirty[y - 1] = 1;
    }
    for (x = 0; x < c->cols; x++) blank(c, x, c->rows - 1);
    c->dirty[c->rows - 1] = 1;
}

static void newline(Con *c)
{
    c->cx = 0;
    if (++c->cy >= c->rows) {
        c->cy = c->rows - 1;
        scroll(c);
    }
}

void con_putc(Con *c, uint32_t cp)
{
    int n, k;
    if (cp == '\n') { newline(c); return; }
    if (cp == '\r') { c->cx = 0; return; }
    n = cells_of(c, cp);
    if (c->cx + n > c->cols) newline(c);           /* 右端で折り返す (全角が半分はみ出すときも) */
    /* 全角の片側だけを上書きするなら、残る片側を空白にする */
    if (AT(c, c->cx, c->cy).cp == CON_CONT) blank(c, c->cx - 1, c->cy);
    if (c->cx + n < c->cols && AT(c, c->cx + n, c->cy).cp == CON_CONT) blank(c, c->cx + n, c->cy);
    for (k = 0; k < n; k++) {
        ConCell *e = &AT(c, c->cx + k, c->cy);
        e->cp = (k == 0) ? cp : CON_CONT;
        e->fg = c->fg;
        e->bg = c->bg;
    }
    c->dirty[c->cy] = 1;
    c->cx += n;
}

void con_puts(Con *c, const char *s)
{
    uint32_t cp;
    int k;
    while ((k = utf8(s, &cp)) > 0) {
        con_putc(c, cp);
        s += k;
    }
}

/* 1 行を、その行の帯 (高さ pitch) の中だけに描く。
 * 帯は面の base を行の頭へずらし、高さを pitch にした FontSurf で作る (はみ出しは font_* が切る) */
static void draw_row(const Con *c, const FontSurf *s, int x, int y, int pitch, int sc, int sr, int ncols)
{
    FontSurf band = *s;
    int k, top = y, h = pitch;
    if (top < 0) { h += top; top = 0; }             /* 面の上下にかかる帯は、面の中だけ */
    if (top + h > s->h) h = s->h - top;
    if (h <= 0) return;
    band.base = s->base + (uint32_t)top * s->stride;
    band.h    = (uint16_t)h;
    for (k = 0; k < ncols; k++) {
        const ConCell *e = &AT(c, sc + k, sr);
        int px = x + k * c->cellw;
        if (e->cp == CON_CONT) {
            if (k == 0) font_putc(c->font, &band, px, y - top, ' ', e->fg, e->bg);  /* 全角の右半分から写すとき */
            continue;
        }
        if (e->cp == 0) font_putc(c->font, &band, px, y - top, ' ', e->fg, e->bg);
        else            font_putc(c->font, &band, px, y - top, e->cp, e->fg, e->bg);
    }
}

void con_draw(const Con *c, const FontSurf *s, int x, int y, int pitch, int sc, int sr, int ncols, int nrows)
{
    int r;
    if (sc < 0) { ncols += sc; x -= sc * c->cellw; sc = 0; }
    if (sr < 0) { nrows += sr; y -= sr * pitch; sr = 0; }
    if (sc + ncols > c->cols) ncols = c->cols - sc;
    if (sr + nrows > c->rows) nrows = c->rows - sr;
    for (r = 0; r < nrows; r++) draw_row(c, s, x, y + r * pitch, pitch, sc, sr + r, ncols);
}

void con_bind(Con *c, const FontSurf *s, int x, int y, int pitch)
{
    int r;
    c->surf  = *s;
    c->vx    = x;
    c->vy    = y;
    c->pitch = pitch;
    for (r = 0; r < c->rows; r++) c->dirty[r] = 1;
}

void con_flush(Con *c)
{
    int r;
    for (r = 0; r < c->rows; r++)
        if (c->dirty[r]) {
            draw_row(c, &c->surf, c->vx, c->vy + r * c->pitch, c->pitch, 0, r, c->cols);
            c->dirty[r] = 0;
        }
}
