/* inflate_test.c -- lib/inflate.c を PC で試す。
 *
 *   tests/inflate_test.sh       (組んで回す。zlib が要る: libz-dev / zlib1g-dev)
 *
 *   試験1: 乱数のデータ (5 種) を zlib で gzip にし、gzip_decode / gzip_decode_work で戻して比べる。
 *          圧縮の強さ・方式 (固定・ハフマンだけ・RLE など)・memLevel も乱数で変える。容量 1 バイト不足は -1 になること
 *   試験2: 遠い距離 (24577 以上) に 15 ビットの距離の符号が付いた Deflate を手で作って戻す。
 *          符号 15 + おまけ 13 = 28 ビットを読むので、ビットの足し方を間違えると失敗する
 *          (ukagaka の元の版はビットの並びによって失敗していた)。並びを 8 通りずらして全部
 *   試験3: zlib の gzip を壊して (数ビット反転) 食わせる。落ちないこと、成功したら長さが ISIZE と合うこと。
 *          -fsanitize=address,undefined で組んで回す */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "inflate.h"

static uint32_t rs = 1;
static uint32_t rnd(void) { rs = rs * 1103515245u + 12345u; return rs >> 8; }

static long gz(const uint8_t *in, long n, uint8_t *out, long cap, int level, int strat, int mem)
{
    z_stream z;
    memset(&z, 0, sizeof z);
    deflateInit2(&z, level, Z_DEFLATED, 15 + 16, mem, strat);
    z.next_in = (uint8_t *)in; z.avail_in = (uInt)n;
    z.next_out = out; z.avail_out = (uInt)cap;
    deflate(&z, Z_FINISH);
    long r = (long)z.total_out;
    deflateEnd(&z);
    return r;
}

static void gen(uint8_t *b, long n, int kind)
{
    long i;
    switch (kind) {
    case 0: for (i = 0; i < n; i++) b[i] = (uint8_t)rnd(); break;                     /* 縮まない */
    case 1: for (i = 0; i < n; i++) b[i] = (uint8_t)"abcde fghij\n"[rnd() % 12]; break; /* 文字 */
    case 2: for (i = 0; i < n; i++) b[i] = (uint8_t)(i / 64); break;                   /* 長い繰り返し */
    case 3:                                   /* 近い一致がたくさん、遠い一致 (16K 以上) がたまに */
        for (i = 0; i < n && i < 33000; i++) b[i] = (uint8_t)rnd();
        while (i < n) {
            if (rnd() % 400 == 0) { long d = 16385 + rnd() % 16000; for (int k = 0; k < 5 && i < n; k++, i++) b[i] = b[i - d]; }
            else { long d = 1 + rnd() % 3; for (int k = 0; k < 4 && i < n; k++, i++) b[i] = b[i - d]; if (i < n) b[i++] = (uint8_t)rnd(); }
        }
        break;
    default: for (i = 0; i < n; i++) b[i] = (rnd() % 7 == 0) ? (uint8_t)rnd() : (i ? b[i - 1] : 0);
    }
}

/* ---- 試験2: Deflate を手で書く ---- */
typedef struct { uint8_t *o; long n; uint32_t b; int nb; } Bw;
static void put(Bw *w, uint32_t v, int n)
{
    w->b |= v << w->nb; w->nb += n;
    while (w->nb >= 8) { w->o[w->n++] = (uint8_t)w->b; w->b >>= 8; w->nb -= 8; }
}
static void huff(Bw *w, uint32_t code, int n) { for (int i = n - 1; i >= 0; i--) put(w, (code >> i) & 1, 1); }
static void canon(const uint8_t *len, int num, uint32_t *code)
{
    uint32_t cnt[16] = {0}, next[16], c = 0;
    for (int i = 0; i < num; i++) cnt[len[i]]++;
    cnt[0] = 0;
    for (int b = 1; b < 16; b++) { c = (c + cnt[b - 1]) << 1; next[b] = c; }
    for (int i = 0; i < num; i++) if (len[i]) code[i] = next[len[i]]++;
}
/* 'A' を na 個、長さ 3・距離 24577 + ex の一致、終わり。gzip で包んで out へ。長さを返す */
static long far_stream(int na, int ex, uint8_t *out)
{
    static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    uint8_t lit[258] = {0}, dist[30] = {0}, cl[19] = {0};
    uint32_t lc[258], dc[30], cc[19];
    lit['A'] = 1; lit[256] = 2; lit[257] = 2;
    for (int i = 0; i < 14; i++) dist[i] = (uint8_t)(i + 1);  /* 1..14 ビット */
    dist[28] = 15; dist[29] = 15;                             /* 距離 29 (おまけ 13 ビット) が 15 ビット */
    for (int i = 0; i < 16; i++) cl[i] = 4;
    canon(lit, 258, lc); canon(dist, 30, dc); canon(cl, 19, cc);
    static const uint8_t head[10] = { 0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 3 };
    memcpy(out, head, 10);
    Bw w = { out + 10, 0, 0, 0 };
    put(&w, 1, 1); put(&w, 2, 2);                             /* 最後のブロック、動的 */
    put(&w, 258 - 257, 5); put(&w, 30 - 1, 5); put(&w, 19 - 4, 4);
    for (int i = 0; i < 19; i++) put(&w, cl[order[i]], 3);
    for (int i = 0; i < 258; i++) huff(&w, cc[lit[i]], cl[lit[i]]);
    for (int i = 0; i < 30; i++) huff(&w, cc[dist[i]], cl[dist[i]]);
    for (int i = 0; i < na; i++) huff(&w, lc['A'], 1);
    huff(&w, lc[257], 2);
    huff(&w, dc[29], 15); put(&w, (uint32_t)ex, 13);
    huff(&w, lc[256], 2);
    if (w.nb) w.o[w.n++] = (uint8_t)w.b;
    long n = 10 + w.n;
    uint32_t isize = (uint32_t)na + 3;
    memset(out + n, 0, 4);                                    /* CRC32 は見ないので 0 */
    for (int i = 0; i < 4; i++) out[n + 4 + i] = (uint8_t)(isize >> (8 * i));
    return n + 8;
}

int main(void)
{
    const long N = 1 << 20;
    uint8_t *in = malloc(N), *c = malloc(2 * N + 1024), *o = malloc(N);
    static InflateWork work;
    static const int strats[] = { Z_DEFAULT_STRATEGY, Z_FILTERED, Z_HUFFMAN_ONLY, Z_RLE, Z_FIXED };
    int bad = 0;

    for (int it = 0; it < 400; it++) {
        long n = 1 + rnd() % (it < 200 ? 4000 : N);
        int kind = rnd() % 5;
        gen(in, n, kind);
        long cn = gz(in, n, c, 2 * N + 1024, rnd() % 10, strats[rnd() % 5], 1 + rnd() % 9);
        long a = gzip_decode(c, cn, o, N);
        if (a != n || memcmp(o, in, n)) { printf("試験1 NG (gzip_decode) %d 種類 %d: %ld / %ld\n", it, kind, a, n); bad++; }
        memset(o, 0, n);
        long b = gzip_decode_work(c, cn, o, N, &work);
        if (b != n || memcmp(o, in, n)) { printf("試験1 NG (gzip_decode_work) %d 種類 %d: %ld / %ld\n", it, kind, b, n); bad++; }
        if (gzip_decode(c, cn, o, n - 1) != -1) { printf("試験1 NG (容量不足を通した) %d\n", it); bad++; }
    }
    printf("試験1 終わり\n");

    for (int k = 0; k < 8; k++) {
        int na = 32800 + k;
        long cn = far_stream(na, 8191 - k, c);
        long a = gzip_decode(c, cn, o, N);
        int ok = a == na + 3;
        for (long i = 0; ok && i < a; i++) if (o[i] != 'A') ok = 0;
        if (!ok) { printf("試験2 NG ずらし %d: %ld\n", k, a); bad++; }
    }
    printf("試験2 終わり\n");

    long decoded = 0;
    for (int it = 0; it < 20000; it++) {
        long n = 1 + rnd() % 3000;
        gen(in, n, rnd() % 5);
        long cn = gz(in, n, c, 2 * N, 6, strats[rnd() % 5], 8);
        for (int k = 0; k < 1 + (int)(rnd() % 4); k++) c[10 + rnd() % (cn - 18)] ^= (uint8_t)(1 << (rnd() % 8));
        long a = gzip_decode(c, cn, o, N);
        if (a >= 0) { decoded++; if (a != n) { printf("試験3 NG 長さ %ld / %ld\n", a, n); bad++; } }
    }
    printf("試験3 終わり (壊した 20000 個のうち %ld 個は展開できた: 壊れた所が結果だけに出る物)\n", decoded);

    printf(bad ? "== 失敗 %d 件\n" : "== 全部 OK\n", bad);
    return bad != 0;
}
