/* inflate.c -- inflate.h 参照。
 *
 * 中身は ukagaka の src/nar/inflate.c（nr_inflate、a08f83a / f0502a2）を元にした。変えた所:
 *   * 距離のおまけのビットを読む前に足す（元は 15 ビットの距離の符号 + 13 ビットのおまけで
 *     足りなくなり、正しいデータでも失敗することがあった）
 *   * ハフマン表を InflateWork で外から受け取れるようにした（CPU1 以降の 4KB のスタック用）
 *   * build で使わない欄も 0 にする（壊れたデータで初期化していない所を読まないように）
 *   * 失敗は -1 だけ（gzip_decode の決まりに合わせる）
 */
#include "inflate.h"
#include <string.h>

#define FAST 9
#define FAST_MASK ((1u << FAST) - 1)

typedef struct {
    uint16_t fast[1 << FAST];     /* (長さ << 9) | 記号。0 = 表に無い (長い符号) */
    uint16_t firstcode[16];
    uint32_t maxcode[17];
    uint16_t firstsym[16];
    uint8_t  size[288];
    uint16_t value[288];
} Huff;

typedef struct { Huff lit, dist, cl; } Work;

_Static_assert(sizeof(Work) <= sizeof(InflateWork), "InflateWork が小さい");

typedef struct {
    const uint8_t *p, *end;
    uint32_t bits;      /* 貯めたビット (下から使う) */
    int nbits;
    int over;           /* 終わりを越えて読んだバイト数 (0 を詰めている) */
    uint8_t *out, *out0, *oend;
} St;

static inline void fill(St *s)
{
    while (s->nbits <= 24) {
        uint32_t b;
        if (s->p < s->end) b = *s->p++;
        else { b = 0; s->over++; }
        s->bits |= b << s->nbits;
        s->nbits += 8;
    }
}

static inline uint32_t getbits(St *s, int n)
{
    uint32_t v;
    if (s->nbits < n) fill(s);
    v = s->bits & ((1u << n) - 1);
    s->bits >>= n;
    s->nbits -= n;
    return v;
}

static uint32_t rev16(uint32_t n)
{
    n = ((n & 0xAAAA) >> 1) | ((n & 0x5555) << 1);
    n = ((n & 0xCCCC) >> 2) | ((n & 0x3333) << 2);
    n = ((n & 0xF0F0) >> 4) | ((n & 0x0F0F) << 4);
    n = ((n & 0xFF00) >> 8) | ((n & 0x00FF) << 8);
    return n;
}

/* 符号長の列 len[0..num) から表を作る。符号が溢れるなら -1 (足りない = 不完全は許す) */
static int build(Huff *h, const uint8_t *len, int num)
{
    int i, k = 0;
    uint32_t code = 0, next[16];
    int count[17];
    memset(count, 0, sizeof count);
    memset(h->fast, 0, sizeof h->fast);
    memset(h->size, 0, sizeof h->size);
    memset(h->value, 0, sizeof h->value);
    for (i = 0; i < num; i++) count[len[i]]++;
    count[0] = 0;
    for (i = 1; i < 16; i++) {
        next[i] = code;
        h->firstcode[i] = (uint16_t)code;
        h->firstsym[i] = (uint16_t)k;
        code += count[i];
        if (count[i] && code - 1 >= (1u << i)) return -1;   /* 多すぎる */
        h->maxcode[i] = code << (16 - i);
        code <<= 1;
        k += count[i];
    }
    h->maxcode[16] = 0x10000;
    for (i = 0; i < num; i++) {
        int s = len[i];
        if (s) {
            int c = (int)(next[s] - h->firstcode[s] + h->firstsym[s]);
            h->size[c] = (uint8_t)s;
            h->value[c] = (uint16_t)i;
            if (s <= FAST) {
                uint32_t j = rev16(next[s]) >> (16 - s);
                while (j < (1u << FAST)) {
                    h->fast[j] = (uint16_t)((s << 9) | i);
                    j += 1u << s;
                }
            }
            next[s]++;
        }
    }
    return 0;
}

/* 長い符号 (FAST ビットより長い) を 1 ビットずつ比べて解く。*len に長さ。bb の下 16 ビット以上が入っていること */
static int slow_sym(const Huff *h, uint32_t bb, int *len)
{
    int b, n;
    uint32_t k = rev16(bb & 0xFFFF);
    for (n = FAST + 1; ; n++)
        if (k < h->maxcode[n]) break;
    if (n >= 16) return -1;
    b = (int)(k >> (16 - n)) - h->firstcode[n] + h->firstsym[n];
    if (b < 0 || b >= 288 || h->size[b] != n) return -1;
    *len = n;
    return h->value[b];
}

static inline int decode(St *s, const Huff *h)
{
    uint32_t f;
    int n, z;
    if (s->nbits < 16) fill(s);
    f = h->fast[s->bits & FAST_MASK];
    if (f) { n = (int)(f >> 9); z = (int)(f & 511); }
    else if ((z = slow_sym(h, s->bits, &n)) < 0) return -1;
    s->bits >>= n;
    s->nbits -= n;
    return z;
}

static const uint16_t len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const uint8_t len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

/* 本体。速さのため、ビットの入れ物・読む位置・書く位置はローカル変数に持つ
 * (St に置いたままだと、出力の 1 バイトを書くたびにコンパイラがメモリから読み直す)。
 * REFILL の後は 25 ビット以上ある: 符号 (15 ビットまで) + 長さのおまけ (5 ビットまで) はそのまま読める。
 * 距離は符号の前に足し、おまけ (13 ビットまで) の前に足りなければもう一度足す */
#define REFILL() do { \
        while (nb <= 24) { \
            if (p < end) bb |= (uint32_t)*p++ << nb; \
            else over++; \
            nb += 8; \
        } \
    } while (0)

static int codes(St *s, const Huff *lit, const Huff *dist)
{
    const uint8_t *p = s->p, *const end = s->end;
    uint8_t *o = s->out, *const o0 = s->out0, *const oend = s->oend;
    uint32_t bb = s->bits;
    int nb = s->nbits, over = s->over, r = 0;
    for (;;) {
        uint32_t f;
        int z, n;
        REFILL();
        if (over > 4) { r = -1; break; }
        f = lit->fast[bb & FAST_MASK];
        if (f) { n = (int)(f >> 9); z = (int)(f & 511); }
        else if ((z = slow_sym(lit, bb, &n)) < 0) { r = -1; break; }
        bb >>= n; nb -= n;
        if (z < 256) {
            if (o >= oend) { r = -1; break; }
            *o++ = (uint8_t)z;
            /* もう 1 つ: 足さずに読めるだけあれば、続けて文字を解く */
            if (nb >= 15) {
                f = lit->fast[bb & FAST_MASK];
                if (f && (f & 511) < 256) {
                    n = (int)(f >> 9);
                    bb >>= n; nb -= n;
                    if (o >= oend) { r = -1; break; }
                    *o++ = (uint8_t)f;
                }
            }
            continue;
        }
        if (z == 256) break;
        {
            uint32_t len, d, e;
            const uint8_t *from;
            z -= 257;
            if (z >= 29) { r = -1; break; }
            len = len_base[z];
            e = len_extra[z];
            if (e) { len += bb & ((1u << e) - 1); bb >>= e; nb -= (int)e; }
            REFILL();
            f = dist->fast[bb & FAST_MASK];
            if (f) { n = (int)(f >> 9); z = (int)(f & 511); }
            else if ((z = slow_sym(dist, bb, &n)) < 0) { r = -1; break; }
            bb >>= n; nb -= n;
            if (z >= 30) { r = -1; break; }
            d = dist_base[z];
            e = dist_extra[z];
            if (nb < (int)e) REFILL();          /* 符号 15 + おまけ 13 = 28 ビットは 25 ビットに収まらない */
            if (e) { d += bb & ((1u << e) - 1); bb >>= e; nb -= (int)e; }
            if ((uint32_t)(o - o0) < d) { r = -1; break; }
            if ((uint32_t)(oend - o) < len) { r = -1; break; }
            from = o - d;
            if (d == 1) {
                memset(o, *from, len);
                o += len;
            } else {
                do { *o++ = *from++; } while (--len);
            }
        }
    }
    s->p = p; s->bits = bb; s->nbits = nb; s->over = over; s->out = o;
    return r;
}

static int dynamic(St *s, Work *w)
{
    static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    uint8_t lens[286 + 32], cll[19];
    int hlit = (int)getbits(s, 5) + 257;
    int hdist = (int)getbits(s, 5) + 1;
    int hclen = (int)getbits(s, 4) + 4;
    int i, n = 0;
    if (hlit > 286 || hdist > 30) return -1;
    memset(cll, 0, sizeof cll);
    for (i = 0; i < hclen; i++) cll[order[i]] = (uint8_t)getbits(s, 3);
    if (build(&w->cl, cll, 19) < 0) return -1;
    while (n < hlit + hdist) {
        int c = decode(s, &w->cl), rep;
        uint8_t fillv = 0;
        if (c < 0 || c >= 19) return -1;
        if (c < 16) { lens[n++] = (uint8_t)c; continue; }
        if (c == 16) {
            if (n == 0) return -1;
            rep = 3 + (int)getbits(s, 2);
            fillv = lens[n - 1];
        } else if (c == 17) rep = 3 + (int)getbits(s, 3);
        else rep = 11 + (int)getbits(s, 7);
        if (n + rep > hlit + hdist) return -1;
        memset(lens + n, fillv, rep);
        n += rep;
    }
    if (s->over > 4) return -1;
    if (lens[256] == 0) return -1;                  /* 終端記号が無い */
    if (build(&w->lit, lens, hlit) < 0) return -1;
    return build(&w->dist, lens + hlit, hdist);
}

static int stored(St *s)
{
    uint32_t len, nlen;
    if (s->nbits & 7) getbits(s, s->nbits & 7);     /* バイト境界へ */
    len = getbits(s, 16);
    nlen = getbits(s, 16);
    if ((len ^ 0xFFFF) != nlen) return -1;
    if ((uint32_t)(s->oend - s->out) < len) return -1;
    while (s->over && s->nbits >= 8) {              /* 終わりの後ろに詰めた 0 は貯めた物の上の方にある: 返す */
        s->nbits -= 8;
        s->over--;
    }
    if (s->over) return -1;
    while (len && s->nbits > 0) {                   /* 貯めてあるバイトから先に */
        *s->out++ = (uint8_t)s->bits;
        s->bits >>= 8;
        s->nbits -= 8;
        len--;
    }
    if ((uint32_t)(s->end - s->p) < len) return -1;
    memcpy(s->out, s->p, len);
    s->out += len;
    s->p += len;
    return 0;
}

/* 固定ハフマン符号の表。CPU の間で表を分け合うとキャッシュがずれるので、使うたびに作る */
static void make_fixed(Work *w)
{
    uint8_t l[288];
    int i;
    for (i = 0; i < 144; i++) l[i] = 8;
    for (; i < 256; i++) l[i] = 9;
    for (; i < 280; i++) l[i] = 7;
    for (; i < 288; i++) l[i] = 8;
    build(&w->lit, l, 288);
    for (i = 0; i < 30; i++) l[i] = 5;
    build(&w->dist, l, 30);
}

/* 生の Deflate を解く。書いたバイト数 / -1 */
static long inflate_raw(const uint8_t *src, long srclen, uint8_t *dst, long dstcap, Work *w)
{
    St s;
    int last, r;
    s.p = src;
    s.end = src + srclen;
    s.bits = 0;
    s.nbits = 0;
    s.over = 0;
    s.out = s.out0 = dst;
    s.oend = dst + dstcap;
    do {
        int type;
        last = (int)getbits(&s, 1);
        type = (int)getbits(&s, 2);
        if (type == 0) r = stored(&s);
        else if (type == 1) {
            make_fixed(w);
            r = codes(&s, &w->lit, &w->dist);
        } else if (type == 2) {
            r = dynamic(&s, w);
            if (r == 0) r = codes(&s, &w->lit, &w->dist);
        } else r = -1;
        if (r < 0) return -1;
    } while (!last);
    return (long)(s.out - dst);
}

int gzip_is(const unsigned char *src, long src_len)
{
    return src_len >= 18 && src[0] == 0x1F && src[1] == 0x8B && src[2] == 8;
}

long gzip_decode_work(const unsigned char *src, long src_len,
                      unsigned char *dst, long dst_max, InflateWork *work)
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

    long n = inflate_raw(src + p, src_len - 8 - p, dst, (long)isize, (Work *)work);
    return (n >= 0 && (uint32_t)n == isize) ? n : -1;
}

long gzip_decode(const unsigned char *src, long src_len,
                 unsigned char *dst, long dst_max)
{
    InflateWork work;
    return gzip_decode_work(src, src_len, dst, dst_max, &work);
}
