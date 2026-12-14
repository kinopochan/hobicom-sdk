/* tga_test.c -- lib/tga.c の書き出し (tga_header / tga_rle_row) を PC で試す。
 *
 *   tests/tga_test.sh
 *
 *   試験1: 乱数の行 (色の幅を変える・透明を混ぜる・長い繰り返し) を tga_rle_row で書き、
 *          BASIC の GSAVE の rle_encode16 (下に写した見本) と 1 バイトも違わないこと
 *          (BASIC・ukagaka が置き換えても、書くファイルが変わらない)、最大 TGA_RLE_ROW_MAX を越えないこと
 *   試験2: 2 色・3 色の行を長さ 1〜12 で全部作り、試験1 と同じことを確かめる (最大の見積もりの確認)
 *   試験3: tga_header + 行ごとの tga_rle_row で絵を作り、tga_decode で読み戻して元と同じこと。
 *          生 (type 2) で書いた物も同じに読めること */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tga.h"

/* hobicom_basic src/main_basic.c の rle_encode16 (2026-09-23) そのまま */
static int rle_encode16(const uint16_t *src, int n, uint8_t *dst)
{
    uint8_t *dp = dst;
    int i = 0;
    while (i < n) {
        int run = 1;
        while (i + run < n && run < 128 && src[i + run] == src[i]) run++;
        if (run >= 2) {
            *dp++ = (uint8_t)(0x80u | (run - 1));
            *dp++ = (uint8_t)(src[i] & 0xFFu);
            *dp++ = (uint8_t)((src[i] >> 8) & 0xFFu);
            i += run;
        } else {
            int j = i, cnt = 0;
            while (j < n && cnt < 128) {
                int r2 = 1;
                while (j + r2 < n && r2 < 128 && src[j + r2] == src[j]) r2++;
                if (r2 >= 2) break;
                cnt++; j++;
            }
            *dp++ = (uint8_t)(cnt - 1);
            for (int k = 0; k < cnt; k++) {
                *dp++ = (uint8_t)(src[i + k] & 0xFFu);
                *dp++ = (uint8_t)((src[i + k] >> 8) & 0xFFu);
            }
            i += cnt;
        }
    }
    return (int)(dp - dst);
}

static uint32_t rs = 1;
static uint32_t rnd(void) { rs = rs * 1103515245u + 12345u; return rs >> 8; }

static void gen_row(uint16_t *p, int n)
{
    int kind = rnd() % 4, ncol = 1 + rnd() % 6;
    uint16_t pal[6];
    for (int i = 0; i < 6; i++) pal[i] = (uint16_t)rnd();
    for (int i = 0; i < n; i++) {
        switch (kind) {
        case 0: p[i] = (uint16_t)rnd(); break;                                   /* ほぼ繰り返し無し */
        case 1: p[i] = pal[rnd() % ncol]; break;                                 /* 少ない色 */
        case 2: p[i] = (i && rnd() % 50) ? p[i - 1] : pal[rnd() % ncol]; break;  /* 長い繰り返し */
        default: p[i] = (rnd() % 3) ? 0 : (uint16_t)(0x8000u | rnd()); break;    /* 透明 (0) を混ぜる */
        }
    }
}

static int bad;
static void one(const uint16_t *row, int n)
{
    static uint8_t a[4096], b[4096];
    long la = tga_rle_row(row, n, a);
    int lb = rle_encode16(row, n, b);
    if (la != lb || memcmp(a, b, (size_t)lb)) { printf("NG: BASIC と違う (n=%d)\n", n); bad++; }
    if (la > TGA_RLE_ROW_MAX(n)) { printf("NG: 最大を越えた (n=%d %ld > %ld)\n", n, la, TGA_RLE_ROW_MAX(n)); bad++; }
}

static uint16_t to565(uint16_t p, uint16_t key)
{
    if (!(p & 0x8000u)) return key;
    return (uint16_t)((((p >> 10) & 0x1F) << 11) | ((((p >> 5) & 0x1F) << 1) << 5) | (p & 0x1F));
}

int main(void)
{
    static uint16_t row[2000];
    for (int it = 0; it < 20000; it++) { int n = 1 + rnd() % 1000; gen_row(row, n); one(row, n); }
    printf("試験1 終わり\n");

    for (int ncol = 2; ncol <= 3; ncol++)
        for (int n = 1; n <= 12; n++) {
            long total = 1;
            for (int i = 0; i < n; i++) total *= ncol;
            for (long c = 0; c < total; c++) {
                long v = c;
                for (int i = 0; i < n; i++) { row[i] = (uint16_t)(0x8000u + v % ncol); v /= ncol; }
                one(row, n);
            }
        }
    printf("試験2 終わり\n");

    for (int it = 0; it < 300; it++) {
        int w = 1 + rnd() % 300, h = 1 + rnd() % 100;
        uint16_t *img = malloc((size_t)w * h * 2), *out = malloc((size_t)w * h * 2);
        uint8_t *f = malloc(TGA_HEADER_SIZE + (size_t)h * TGA_RLE_ROW_MAX(w));
        for (int y = 0; y < h; y++) gen_row(img + (long)y * w, w);
        uint16_t key = (uint16_t)rnd();
        for (int rle = 0; rle <= 1; rle++) {
            uint8_t *o = f;
            tga_header(o, w, h, rle); o += TGA_HEADER_SIZE;
            for (int y = 0; y < h; y++) {
                const uint16_t *r = img + (long)y * w;
                if (rle) o += tga_rle_row(r, w, o);
                else for (int x = 0; x < w; x++) { *o++ = (uint8_t)r[x]; *o++ = (uint8_t)(r[x] >> 8); }
            }
            int iw, ih;
            if (!tga_info(f, o - f, &iw, &ih) || iw != w || ih != h) { printf("NG: tga_info (%dx%d rle=%d)\n", w, h, rle); bad++; }
            if (!tga_decode(f, o - f, out, w, key)) { printf("NG: tga_decode が失敗 (%dx%d rle=%d)\n", w, h, rle); bad++; continue; }
            for (long i = 0; i < (long)w * h; i++)
                if (out[i] != to565(img[i], key)) { printf("NG: 読み戻しが違う (%dx%d rle=%d)\n", w, h, rle); bad++; break; }
        }
        free(img); free(out); free(f);
    }
    printf("試験3 終わり\n");
    printf(bad ? "== 失敗 %d 件\n" : "== 全部 OK\n", bad);
    return bad != 0;
}
