/* inflate.c -- inflate.h 参照。 */
#include "inflate.h"
#include <stdint.h>

#define MAXBITS  15
#define MAXLCODE 286
#define MAXDCODE 30
#define FIXLCODE 288

typedef struct {
    const unsigned char *in;
    long inlen, inpos;
    unsigned char *out;
    long outmax, outpos;
    uint32_t bitbuf;
    int bitcnt;
} State;

typedef struct {
    uint16_t count[MAXBITS + 1];   /* 符号長ごとの個数 */
    uint16_t symbol[FIXLCODE];     /* 符号順に並べた記号 */
} Huff;

/* need ビット取る（LSB から）。入力切れは -1。 */
static int bits(State *s, int need)
{
    uint32_t v = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->inpos >= s->inlen) return -1;
        v |= (uint32_t)s->in[s->inpos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> need;
    s->bitcnt -= need;
    return (int)(v & ((1u << need) - 1u));
}

/* 符号長の列 length[0..n) から正規ハフマン表を作る。過剰（符号が溢れる）なら -1。 */
static int build(Huff *h, const uint8_t *length, int n)
{
    uint16_t offs[MAXBITS + 1];
    for (int len = 0; len <= MAXBITS; len++) h->count[len] = 0;
    for (int i = 0; i < n; i++) h->count[length[i]]++;
    if (h->count[0] == n) return 0;                 /* 符号なし（距離表が空など）*/
    int left = 1;
    for (int len = 1; len <= MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1;
    }
    offs[1] = 0;
    for (int len = 1; len < MAXBITS; len++) offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
    for (int i = 0; i < n; i++) if (length[i]) h->symbol[offs[length[i]]++] = (uint16_t)i;
    return left;                                    /* 0 = 完全、>0 = 不完全（許す）*/
}

/* 1 記号読む。 */
static int decode(State *s, const Huff *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAXBITS; len++) {
        int b = bits(s, 1);
        if (b < 0) return -1;
        code |= b;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static const uint16_t LBASE[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const uint8_t LEXT[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t DBASE[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t DEXT[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

/* ハフマン符号化ブロックの本体（固定・動的で共通）。 */
static int codes(State *s, const Huff *lc, const Huff *dc)
{
    for (;;) {
        int sym = decode(s, lc);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (s->outpos >= s->outmax) return -1;
            s->out[s->outpos++] = (unsigned char)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            int e = bits(s, LEXT[sym]);
            if (e < 0) return -1;
            long len = LBASE[sym] + e;
            int ds = decode(s, dc);
            if (ds < 0 || ds >= 30) return -1;
            e = bits(s, DEXT[ds]);
            if (e < 0) return -1;
            long dist = DBASE[ds] + e;
            if (dist > s->outpos || s->outpos + len > s->outmax) return -1;
            unsigned char *p = s->out + s->outpos;
            for (long i = 0; i < len; i++) p[i] = p[i - dist];   /* 重なりあり（dist < len）*/
            s->outpos += len;
        }
    }
}

static int stored(State *s)
{
    s->bitbuf = 0; s->bitcnt = 0;                   /* バイト境界へ */
    if (s->inpos + 4 > s->inlen) return -1;
    unsigned len  = s->in[s->inpos] | (s->in[s->inpos + 1] << 8);
    unsigned nlen = s->in[s->inpos + 2] | (s->in[s->inpos + 3] << 8);
    s->inpos += 4;
    if (len != (~nlen & 0xFFFFu)) return -1;
    if (s->inpos + (long)len > s->inlen || s->outpos + (long)len > s->outmax) return -1;
    for (unsigned i = 0; i < len; i++) s->out[s->outpos++] = s->in[s->inpos++];
    return 0;
}

static int fixed(State *s)
{
    Huff lc, dc;
    uint8_t len[FIXLCODE];
    int i = 0;
    for (; i < 144; i++) len[i] = 8;
    for (; i < 256; i++) len[i] = 9;
    for (; i < 280; i++) len[i] = 7;
    for (; i < FIXLCODE; i++) len[i] = 8;
    build(&lc, len, FIXLCODE);
    for (i = 0; i < MAXDCODE; i++) len[i] = 5;
    build(&dc, len, MAXDCODE);
    return codes(s, &lc, &dc);
}

static int dynamic(State *s)
{
    static const uint8_t ORDER[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    Huff lc, dc;
    uint8_t len[MAXLCODE + MAXDCODE];
    int nlen = bits(s, 5), ndist = bits(s, 5), ncode = bits(s, 4);
    if (nlen < 0 || ndist < 0 || ncode < 0) return -1;
    nlen += 257; ndist += 1; ncode += 4;
    if (nlen > MAXLCODE || ndist > MAXDCODE) return -1;

    int i = 0;
    for (; i < ncode; i++) { int b = bits(s, 3); if (b < 0) return -1; len[ORDER[i]] = (uint8_t)b; }
    for (; i < 19; i++) len[ORDER[i]] = 0;
    if (build(&lc, len, 19) != 0) return -1;        /* 符号長の符号は完全であること */

    for (i = 0; i < nlen + ndist; ) {
        int sym = decode(s, &lc);
        if (sym < 0) return -1;
        if (sym < 16) { len[i++] = (uint8_t)sym; continue; }
        int rep, val = 0;
        if (sym == 16) {
            if (i == 0) return -1;
            val = len[i - 1];
            rep = bits(s, 2); if (rep < 0) return -1; rep += 3;
        } else if (sym == 17) {
            rep = bits(s, 3); if (rep < 0) return -1; rep += 3;
        } else {
            rep = bits(s, 7); if (rep < 0) return -1; rep += 11;
        }
        if (i + rep > nlen + ndist) return -1;
        while (rep--) len[i++] = (uint8_t)val;
    }
    if (len[256] == 0) return -1;                   /* 終端記号が無い */

    int err = build(&lc, len, nlen);
    if (err < 0 || (err > 0 && nlen - lc.count[0] != 1)) return -1;
    err = build(&dc, len + nlen, ndist);
    if (err < 0 || (err > 0 && ndist - dc.count[0] != 1)) return -1;
    return codes(s, &lc, &dc);
}

int gzip_is(const unsigned char *src, long src_len)
{
    return src_len >= 18 && src[0] == 0x1F && src[1] == 0x8B && src[2] == 8;
}

long gzip_decode(const unsigned char *src, long src_len,
                 unsigned char *dst, long dst_max)
{
    if (!gzip_is(src, src_len)) return -1;
    uint32_t isize = (uint32_t)src[src_len - 4] | ((uint32_t)src[src_len - 3] << 8)
                   | ((uint32_t)src[src_len - 2] << 16) | ((uint32_t)src[src_len - 1] << 24);
    if (isize > (uint32_t)dst_max) return -1;

    /* ヘッダ: ID1 ID2 CM FLG MTIME(4) XFL OS [EXTRA] [NAME] [COMMENT] [HCRC] */
    unsigned flg = src[3];
    long p = 10;
    if (flg & 4) {                                  /* FEXTRA */
        if (p + 2 > src_len) return -1;
        p += 2 + (src[p] | (src[p + 1] << 8));
    }
    if (flg & 8)  { while (p < src_len && src[p]) p++; p++; }   /* FNAME */
    if (flg & 16) { while (p < src_len && src[p]) p++; p++; }   /* FCOMMENT */
    if (flg & 2) p += 2;                            /* FHCRC */
    if (p >= src_len - 8) return -1;

    State s;
    s.in = src; s.inlen = src_len - 8; s.inpos = p;
    s.out = dst; s.outmax = dst_max; s.outpos = 0;
    s.bitbuf = 0; s.bitcnt = 0;

    int last;
    do {
        last = bits(&s, 1);
        int type = bits(&s, 2);
        if (last < 0 || type < 0) return -1;
        int r = (type == 0) ? stored(&s) : (type == 1) ? fixed(&s) : (type == 2) ? dynamic(&s) : -1;
        if (r != 0) return -1;
    } while (!last);

    return ((uint32_t)s.outpos == isize) ? s.outpos : -1;
}
