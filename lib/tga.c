/* tga.c -- tga.h 参照。 */
#include "tga.h"

/* ヘッダ (18 バイト) の欄 */
#define TGA_IDLEN    0
#define TGA_CMTYPE   1
#define TGA_TYPE     2
#define TGA_CMLEN    5    /* 2 バイト LE */
#define TGA_CMBITS   7
#define TGA_W        12   /* 2 バイト LE */
#define TGA_H        14   /* 2 バイト LE */
#define TGA_BPP      16
#define TGA_DESC     17   /* [3:0] α のビット数、[5] 1 = 左上が原点 */

static int rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }

/* 画素データの始まり (ID 欄とカラーマップの後ろ)。 */
static long body_offset(const uint8_t *src)
{
    long off = 18 + src[TGA_IDLEN];
    if (src[TGA_CMTYPE] == 1)
        off += (long)rd16(src + TGA_CMLEN) * ((src[TGA_CMBITS] + 7) / 8);
    return off;
}

int tga_info(const uint8_t *src, long srclen, int *w, int *h)
{
    if (srclen < 18 || src[TGA_BPP] != 16) return 0;
    if (src[TGA_TYPE] != 2 && src[TGA_TYPE] != 10) return 0;
    if (src[TGA_CMTYPE] > 1 || body_offset(src) > srclen) return 0;
    *w = rd16(src + TGA_W);
    *h = rd16(src + TGA_H);
    return *w > 0 && *h > 0;
}

static uint16_t to565(uint16_t p, int use_alpha, uint16_t keycol)
{
    if (use_alpha && !(p & 0x8000u)) return keycol;
    int r = (p >> 10) & 0x1F, g5 = (p >> 5) & 0x1F, b = p & 0x1F;
    return (uint16_t)((r << 11) | ((uint16_t)(g5 << 1) << 5) | b);
}

int tga_decode(const uint8_t *src, long srclen, uint16_t *dst, int stride, uint16_t keycol)
{
    int w, h;
    if (!tga_info(src, srclen, &w, &h) || stride < w) return 0;

    const uint8_t *body = src + body_offset(src);
    long bodylen = srclen - body_offset(src);
    int use_alpha = (src[TGA_DESC] & 0x0F) != 0;
    int top = (src[TGA_DESC] & 0x20) != 0;

    /* ファイルの画素の順に x, y を進め、書き先の行は原点に合わせて選ぶ。
     * RLE のパケットはこの順のまま続けて流すので、行をまたいでもよい。 */
    int x = 0, y = 0;
    uint16_t *row = dst + (long)(top ? 0 : h - 1) * stride;
    long sp = 0;
    long left = (long)w * h;

#define PUT(v) do { row[x] = (v);                                   \
                    if (++x == w) { x = 0;                         \
                        if (++y < h) row += top ? stride : -stride; } } while (0)

    if (src[TGA_TYPE] == 2) {
        if (bodylen < left * 2) return 0;
        while (left-- > 0) {
            PUT(to565((uint16_t)rd16(body + sp), use_alpha, keycol));
            sp += 2;
        }
        return 1;
    }

    /* type 10 (RLE) */
    while (left > 0) {
        if (sp >= bodylen) return 0;
        uint8_t hdr = body[sp++];
        long cnt = (hdr & 0x7F) + 1;
        if (cnt > left) return 0;
        left -= cnt;
        if (hdr & 0x80u) {
            if (sp + 2 > bodylen) return 0;
            uint16_t v = to565((uint16_t)rd16(body + sp), use_alpha, keycol);
            sp += 2;
            while (cnt-- > 0) PUT(v);
        } else {
            if (sp + cnt * 2 > bodylen) return 0;
            while (cnt-- > 0) {
                PUT(to565((uint16_t)rd16(body + sp), use_alpha, keycol));
                sp += 2;
            }
        }
    }
#undef PUT
    return 1;
}

int tga_has_ext(const char *path)
{
    const char *e = path;
    while (*e) e++;
    if (e - path < 4) return 0;
    e -= 4;
    return e[0] == '.' &&
           (e[1] == 'T' || e[1] == 't') && (e[2] == 'G' || e[2] == 'g') && (e[3] == 'A' || e[3] == 'a');
}

/* ---- 書き出し ---- */

void tga_header(uint8_t *dst, int w, int h, int rle)
{
    for (int i = 0; i < TGA_HEADER_SIZE; i++) dst[i] = 0;
    dst[TGA_TYPE] = rle ? 10 : 2;
    dst[TGA_W] = (uint8_t)w; dst[TGA_W + 1] = (uint8_t)(w >> 8);
    dst[TGA_H] = (uint8_t)h; dst[TGA_H + 1] = (uint8_t)(h >> 8);
    dst[TGA_BPP] = 16;
    dst[TGA_DESC] = 0x21;                       /* 左上が原点、α 1 ビット */
}

long tga_rle_row(const uint16_t *src, int n, uint8_t *dst)
{
    uint8_t *o = dst;
    int i = 0;
    while (i < n) {
        int run = 1;
        while (i + run < n && run < 128 && src[i + run] == src[i]) run++;
        if (run >= 2) {                         /* 繰り返しパケット */
            *o++ = (uint8_t)(0x80u | (run - 1));
            *o++ = (uint8_t)src[i];
            *o++ = (uint8_t)(src[i] >> 8);
            i += run;
        } else {                                /* 生パケット: 次に 2 つ続く所の手前まで (128 画素まで) */
            int j = i + 1;
            while (j < n && j - i < 128 && !(j + 1 < n && src[j + 1] == src[j])) j++;
            *o++ = (uint8_t)(j - i - 1);
            for (; i < j; i++) { *o++ = (uint8_t)src[i]; *o++ = (uint8_t)(src[i] >> 8); }
        }
    }
    return (long)(o - dst);
}
