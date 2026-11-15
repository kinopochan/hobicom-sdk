/* font_test.c -- lib/font.c を PC で試す (docs/text-draw.md §6 の手順 3)。
 *
 *   tests/font_test.sh          (HFNT を作って、組んで、試験1 と 試験2 を回す)
 *
 * lib/font.c をそのまま PC 用に組み、FONT_MEM を差し替えて PC の配列に描かせる。
 * 同じ描き方を、この試験の中に別に書いた素直な見本 (1 点ずつ「点なら fg、
 * そうでなければ背景」を置くだけ) でもやり、メモリ全体を 1 点ずつ比べる。
 * UTF-8 の読み方・字の探し方・無い字の扱いも、見本は lib/font.c と別に書いてある。
 *
 *   試験1: 故障なし。乱数で多数回 → 不一致 0
 *   試験2: lib/font.c の結果に 1 点だけ化けを入れる → 不一致 1 件、位置と値が入れたものと一致
 *
 * はみ出し: グラフィックの面は、確保した配列より小さい面にして、周りに余白を残す。
 * 余白に書けば不一致として出る。どの配列にも入らない番地に書けば、その場で止める。 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- PC の配列 (lib/font.c が描く側 A と、見本が描く側 B) ---- */
#define TXT_BASE  0x0A000000u
#define TXT_WORDS 2400u                    /* 1 面 = 320 / 32 x 240 */
#define G16_BASE  0x20100000u
#define G16_STR   400u                     /* 200 画素ぶん。面の幅はこれより小さくする */
#define G16_ROWS  130u
#define G8_BASE   0x20200000u
#define G8_STR    224u
#define G8_ROWS   130u

typedef struct {
    uint32_t txt[4][TXT_WORDS];
    uint16_t g16[G16_ROWS * G16_STR / 2];
    uint8_t  g8 [G8_ROWS * G8_STR];
} Mem;

static Mem A, B;

void *test_mem(uint32_t a)
{
    uint32_t o;
    if (a >= TXT_BASE && a < TXT_BASE + 4 * 0x10000u) {
        uint32_t p = (a - TXT_BASE) >> 16;
        o = (a - TXT_BASE) & 0xFFFFu;
        if (o < TXT_WORDS * 4 && (o & 3) == 0) return &A.txt[p][o / 4];
    }
    if (a >= G16_BASE && (o = a - G16_BASE) < sizeof A.g16 && (o & 1) == 0) return (uint8_t *)A.g16 + o;
    if (a >= G8_BASE && (o = a - G8_BASE) < sizeof A.g8) return A.g8 + o;
    fprintf(stderr, "配列の外に書いた: %08X\n", a);
    exit(2);
}

#include "font.h"

/* ---- 見本 (lib/font.c とは別に書く) ---- */

static const uint8_t *F;                   /* HFNT の中身 */
static uint32_t FN; static int FH, FRB, FMAXW;
static const uint8_t *Fcode, *Fwid, *Fbits;

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static int ref_find(uint32_t cp)           /* 前から順に探す (二分探索は使わない) */
{
    uint32_t i;
    for (i = 0; i < FN; i++) if (rd32(Fcode + i * 4) == cp) return (int)i;
    return -1;
}

static int ref_glyph(uint32_t cp, int *w)
{
    int i = ref_find(cp);
    if (i < 0) i = ref_find(0xFFFD);
    *w = i < 0 ? FMAXW : Fwid[i];
    return i;
}

/* UTF-8 を 1 字。壊れた並びは 1 バイトで番号 0xFFFFFFFF */
static int ref_utf8(const uint8_t *p, int n, uint32_t *cp)
{
    int len, i;
    if (n <= 0 || !p[0]) return 0;
    if (p[0] < 0x80) { *cp = p[0]; return 1; }
    len = p[0] >= 0xF0 && p[0] < 0xF8 ? 4 : p[0] >= 0xE0 && p[0] < 0xF0 ? 3 : p[0] >= 0xC0 && p[0] < 0xE0 ? 2 : 0;
    if (!len || len > n) { *cp = 0xFFFFFFFFu; return 1; }
    for (i = 1; i < len; i++) if ((p[i] & 0xC0) != 0x80) { *cp = 0xFFFFFFFFu; return 1; }
    *cp = len == 2 ? (p[0] & 0x1Fu) << 6 | (p[1] & 0x3F)
        : len == 3 ? (p[0] & 0x0Fu) << 12 | (p[1] & 0x3Fu) << 6 | (p[2] & 0x3F)
        : (p[0] & 0x07u) << 18 | (p[1] & 0x3Fu) << 12 | (p[2] & 0x3Fu) << 6 | (p[3] & 0x3F);
    return len;
}

/* 1 点置く (B 側)。v は面の種類ごとの値 */
static void ref_pixel(const FontSurf *s, int x, int y, uint32_t v)
{
    int p;
    if (x < 0 || y < 0 || x >= s->w || y >= s->h) return;
    switch (s->kind) {
    case FONT_TX1:
    case FONT_TX16:
        for (p = 0; p < 4; p++) {
            int bit;
            uint32_t *w = &B.txt[p][y * 10 + x / 32], m = 0x80000000u >> (x % 32);
            if (s->kind == FONT_TX1) { if (p != s->plane) continue; bit = v & 1; }
            else bit = (v >> p) & 1;
            *w = bit ? (*w | m) : (*w & ~m);
        }
        break;
    case FONT_G16: B.g16[((s->base - G16_BASE) + y * s->stride + x * 2) / 2] = (uint16_t)v; break;
    case FONT_G8:  B.g8 [ (s->base - G8_BASE)  + y * s->stride + x] = (uint8_t)v; break;
    }
}

static int ref_putsn(const FontSurf *s, int x, int y, const char *str, int n, uint32_t fg, uint32_t bg)
{
    uint32_t cp;
    int k;
    while ((k = ref_utf8((const uint8_t *)str, n, &cp)) > 0) {
        int cw, i = ref_glyph(cp, &cw), r, c;
        for (r = 0; r < FH; r++)
            for (c = 0; c < (cw > FRB * 8 ? cw : FRB * 8); c++) {
                int on = i >= 0 && c < FRB * 8 && (Fbits[(i * FH + r) * FRB + c / 8] >> (7 - c % 8) & 1);
                if (on) ref_pixel(s, x + c, y + r, fg);
                else if (bg != FONT_NOBG && c < cw) ref_pixel(s, x + c, y + r, bg);
            }
        x += cw;
        str += k;
        n -= k;
    }
    return x;
}

static int ref_width(const char *s, int maxw, int *bytes)   /* maxw に収まるまで */
{
    uint32_t cp;
    int k, w = 0, used = 0, cw;
    while ((k = ref_utf8((const uint8_t *)s + used, 1 << 30, &cp)) > 0) {
        ref_glyph(cp, &cw);
        if (w + cw > maxw) break;
        w += cw;
        used += k;
    }
    *bytes = used;
    return w;
}

/* ---- 比べる ---- */

static long report;

static long compare(const char *what)
{
    long d = 0;
    uint32_t p, i;
    for (p = 0; p < 4; p++)
        for (i = 0; i < TXT_WORDS; i++)
            if (A.txt[p][i] != B.txt[p][i]) {
                uint32_t x = A.txt[p][i] ^ B.txt[p][i];
                if (report++ < 5)
                    printf("  %s: テキスト面 %u 語 %u (y %u x %u..) lib=%08X 見本=%08X 違うビット=%08X\n",
                           what, p, i, i / 10, i % 10 * 32, A.txt[p][i], B.txt[p][i], x);
                d++;
            }
    for (i = 0; i < sizeof A.g16 / 2; i++)
        if (A.g16[i] != B.g16[i]) {
            if (report++ < 5) printf("  %s: 16bpp y %u x %u lib=%04X 見本=%04X\n", what,
                                     i * 2 / G16_STR, i * 2 % G16_STR / 2, A.g16[i], B.g16[i]);
            d++;
        }
    for (i = 0; i < sizeof A.g8; i++)
        if (A.g8[i] != B.g8[i]) {
            if (report++ < 5) printf("  %s: 8bpp y %u x %u lib=%02X 見本=%02X\n", what,
                                     i / G8_STR, i % G8_STR, A.g8[i], B.g8[i]);
            d++;
        }
    return d;
}

/* ---- 乱数の文字列 ---- */

static uint32_t rng = 12345;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static int put_utf8(char *o, uint32_t c)
{
    if (c < 0x80)    { o[0] = (char)c; return 1; }
    if (c < 0x800)   { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 0x3F)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 0x3F));
                       o[2] = (char)(0x80 | (c & 0x3F)); return 3; }
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 0x3F));
    o[2] = (char)(0x80 | (c >> 6 & 0x3F)); o[3] = (char)(0x80 | (c & 0x3F)); return 4;
}

static void rand_str(char *o, int maxchars)
{
    int n = 1 + rnd() % maxchars, k = 0;
    while (n--) {
        switch (rnd() % 8) {
        case 0: case 1: k += put_utf8(o + k, rd32(Fcode + (rnd() % FN) * 4)); break;  /* フォントにある字 */
        case 2: k += put_utf8(o + k, 0x20 + rnd() % 0x5F); break;                    /* ASCII */
        case 3: k += put_utf8(o + k, 0x3041 + rnd() % 0x53); break;                  /* ひらがな */
        case 4: k += put_utf8(o + k, 0xFF61 + rnd() % 0x3F); break;                  /* 半角カナ */
        case 5: k += put_utf8(o + k, (rnd() & 1) ? 0x20AC : 0x1F600 + rnd() % 16); break; /* 無いはずの字 */
        case 6: o[k++] = (char)(0x80 + rnd() % 0x40); break;                         /* 壊れた UTF-8 (続きだけ) */
        case 7: o[k++] = (char)0xE3; if (rnd() & 1) o[k++] = (char)0x81; break;      /* 壊れた UTF-8 (途中で切れる) */
        }
    }
    o[k] = 0;
}

static void rand_fill(void)
{
    uint8_t *p = (uint8_t *)&A;
    size_t i;
    for (i = 0; i < sizeof A; i++) p[i] = (uint8_t)rnd();
    memcpy(&B, &A, sizeof A);
}

int main(int argc, char **argv)
{
    static uint8_t buf[1 << 20];
    FILE *fp;
    long len, runs = argc > 2 ? atol(argv[2]) : 20000, t, diffs = 0, fit_bad = 0, ret_bad = 0;
    int inject = argc > 3 ? atoi(argv[3]) : -1;    /* 試験2: この回の結果に 1 点化けを入れる */
    Font f;
    long inj_seen = -1;

    if (argc < 2 || !(fp = fopen(argv[1], "rb"))) { fprintf(stderr, "使い方: font_test FONT.HFN [回数] [化けを入れる回]\n"); return 2; }
    len = (long)fread(buf, 1, sizeof buf, fp);
    fclose(fp);
    if (font_open(&f, buf, (uint32_t)len) < 0) { printf("font_open に失敗\n"); return 1; }
    F = buf; FN = rd32(F + 8); FH = F[6]; FRB = F[7];
    Fcode = F + rd32(F + 12); Fwid = F + rd32(F + 16); Fbits = F + rd32(F + 20);
    { uint32_t i; FMAXW = 0; for (i = 0; i < FN; i++) if (Fwid[i] > FMAXW) FMAXW = Fwid[i]; }
    printf("%s: %u 字、高さ %d、1 行 %d バイト、一番広い字 %d、U+FFFD %s\n", argv[1], FN, FH, FRB, FMAXW,
           ref_find(0xFFFD) < 0 ? "無し (無い字は空白)" : "あり");

    /* font_open が壊れたファイルを断るか */
    {
        static uint8_t bad[1 << 20];
        int ng = 0;
        memcpy(bad, buf, (size_t)len); bad[0] = 'X';         ng += font_open(&f, bad, (uint32_t)len) >= 0;
        memcpy(bad, buf, (size_t)len); bad[7] = 5;           ng += font_open(&f, bad, (uint32_t)len) >= 0;
        memcpy(bad, buf, (size_t)len);                       ng += font_open(&f, bad, (uint32_t)len - 4) >= 0;
        if (ng) { printf("font_open が壊れたファイルを %d 個受け付けた\n", ng); return 1; }
        font_open(&f, buf, (uint32_t)len);
    }

    for (t = 0; t < runs; t++) {
        FontSurf s;
        char str[256];
        int x, y, kind = (int)(rnd() % 4), n, ra, rb;
        uint32_t fg, bg;
        rand_fill();
        switch (kind) {
        case FONT_TX1:  font_surf_tx1(&s, (int)(rnd() % 4)); fg = rnd() & 1; bg = rnd() & 1; break;
        case FONT_TX16: font_surf_tx16(&s);                 fg = rnd() & 15; bg = rnd() & 15; break;
        case FONT_G16:  font_surf_g16(&s, G16_BASE + G16_STR * (rnd() % 8) + 2 * (rnd() % 16), G16_STR,
                                      100 + rnd() % 80, 60 + rnd() % 60);
                        fg = rnd() & 0xFFFF; bg = rnd() & 0xFFFF; break;
        default:        font_surf_g8(&s, G8_BASE + G8_STR * (rnd() % 8) + rnd() % 16, G8_STR,
                                     100 + rnd() % 100, 60 + rnd() % 60);
                        fg = rnd() & 0xFF; bg = rnd() & 0xFF; break;
        }
        if (rnd() % 3 == 0) bg = FONT_NOBG;
        x = (int)(rnd() % (s.w + 60)) - 40;
        y = (int)(rnd() % (s.h + 40)) - 25;
        rand_str(str, 12);
        n = (rnd() % 4 == 0) ? (int)(rnd() % (strlen(str) + 1)) : 1 << 30;
        ra = n == 1 << 30 ? font_puts(&f, &s, x, y, str, fg, bg) : font_putsn(&f, &s, x, y, str, n, fg, bg);
        rb = ref_putsn(&s, x, y, str, n, fg, bg);
        if (ra != rb) { if (ret_bad++ < 5) printf("  回 %ld: 戻り値 lib=%d 見本=%d\n", t, ra, rb); }

        if (t == inject) {                                   /* 試験2: A 側に 1 点化け */
            switch (kind) {
            case FONT_TX1: case FONT_TX16: A.txt[2][1234] ^= 0x00010000u;
                printf("  化けを入れた: テキスト面 2 語 1234 (y 123 x 128..) ビット 00010000\n"); break;
            case FONT_G16: A.g16[50 * G16_STR / 2 + 77] ^= 0x0400;
                printf("  化けを入れた: 16bpp y 50 x 77 ビット 0400\n"); break;
            default: A.g8[50 * G8_STR + 77] ^= 0x10;
                printf("  化けを入れた: 8bpp y 50 x 77 ビット 10\n"); break;
            }
            inj_seen = t;
        }
        {
            char what[32];
            long d;
            snprintf(what, sizeof what, "回 %ld", t);
            d = compare(what);
            diffs += d;
        }
        /* 測る関数 */
        {
            int maxw = (int)(rnd() % 120), bytes, wref = ref_width(str, 1 << 30, &bytes);
            if (font_width(&f, str) != wref) { if (fit_bad++ < 5) printf("  回 %ld: font_width lib=%d 見本=%d\n", t, font_width(&f, str), wref); }
            ref_width(str, maxw, &bytes);
            if (font_fit(&f, str, maxw) != bytes) { if (fit_bad++ < 5) printf("  回 %ld: font_fit(%d) lib=%d 見本=%d\n", t, maxw, font_fit(&f, str, maxw), bytes); }
        }
    }
    printf("%ld 回: 点の不一致 %ld、戻り値の不一致 %ld、幅 / fit の不一致 %ld%s\n",
           runs, diffs, ret_bad, fit_bad, inj_seen >= 0 ? " (試験2)" : "");
    return (diffs || ret_bad || fit_bad) ? 1 : 0;
}
