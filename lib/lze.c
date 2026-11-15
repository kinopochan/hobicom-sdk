/* lze.c -- LZE 展開。88image (別リポジトリ) の lze.py decode() の逐語移植。
 * Original LZE: (C)1995,2008 GORRY. / C#・Z80 port: Kei Moroboshi(Python実装はZ80版をもとにClaudeが書いたもの)。
 * 「一切の制限なく使用・改造・配布等を行うことができます」(NOTICE.md参照)。 */
#include "lze.h"

#define LZE_N 16384
#define LZE_F 256

int lze_is_wrapped(const unsigned char *src, long src_len)
{
    return src_len >= 4 &&
           src[0] == 'L' && src[1] == 'Z' && src[2] == 'E' && src[3] == 0x1A;
}

typedef struct {
    const unsigned char *in;
    long ip, in_len;
    unsigned int flags;
    int flagscnt;
} Bits;

static int rb(Bits *b)
{
    return (b->ip < b->in_len) ? (int)b->in[b->ip++] : -1;
}

/* 1ビット取り出す（MSB先）。EOF で -1。 */
static int gb(Bits *b)
{
    if (--b->flagscnt < 0) {
        int fb = rb(b);
        if (fb < 0) return -1;
        b->flags = (unsigned int)fb;
        b->flagscnt = 7;
    }
    int bit = (b->flags >> 7) & 1;
    b->flags = (b->flags << 1) & 0xFF;
    return bit;
}

long lze_decode(const unsigned char *src, long src_len,
                unsigned char *dst, long dst_max)
{
    if (src_len < 4) return -1;

    static unsigned char text[LZE_N];    /* 16KB 辞書。スタックに積まない（.bss） */
    Bits b = { src, 4, src_len, 0, 0 };   /* 先頭4バイト = サイズヘッダ */
    long op = 0;
    int r = LZE_N - LZE_F;

    /* BZCOMPATIBLE: 先頭1バイトはそのまま */
    int c = rb(&b);
    if (c < 0) return op;
    if (op >= dst_max) return -1;
    dst[op++] = (unsigned char)c;
    text[r] = (unsigned char)c;
    r = (r + 1) & (LZE_N - 1);

    for (;;) {
        int bit = gb(&b);
        if (bit < 0) break;

        if (bit) {                              /* 1: リテラル */
            c = rb(&b);
            if (c < 0) break;
            if (op >= dst_max) return -1;
            dst[op++] = (unsigned char)c;
            text[r] = (unsigned char)c;
            r = (r + 1) & (LZE_N - 1);
            continue;
        }

        bit = gb(&b);
        if (bit < 0) break;

        int off, len;
        if (bit) {                              /* 01: 遠距離一致 */
            int i = rb(&b), j = rb(&b);
            if (i < 0 || j < 0) break;
            unsigned int u = ((unsigned int)i << 8) | (unsigned int)j;
            unsigned int jj = u & 7u;
            u >>= 3;
            if (jj == 0) {
                int k = rb(&b);
                if (k < 0) break;
                if (k == 0) break;              /* 終端マーカー */
                len = k + 1;
            } else {
                len = (int)jj + 2;
            }
            off = 8192 - (int)u;
        } else {                                /* 00 + 2bit: 近距離一致 */
            int b1 = gb(&b), b2 = gb(&b);
            if (b1 < 0 || b2 < 0) break;
            len = ((b1 << 1) | b2) + 2;
            int i = rb(&b);
            if (i < 0) break;
            off = 256 - i;
        }

        int ii = (r - off) & (LZE_N - 1);
        for (int k = 0; k < len; k++) {
            unsigned char cc = text[(ii + k) & (LZE_N - 1)];
            if (op >= dst_max) return -1;
            dst[op++] = cc;
            text[r] = cc;
            r = (r + 1) & (LZE_N - 1);
        }
    }

    return op;
}
