/* htrk_hcode.c -- htrk_hcode.h 参照。SPDX-License-Identifier: 0BSD */
#include "htrk_hcode.h"
#include "htrk_hcode_tab.h"

int htrk_hc_valid(uint8_t c) { return hc_dec[c] != 0; }

/* s[i] から 1 字読む。使ったバイト数を *used に */
static uint16_t dec1(const uint8_t *s, int i, int n, int *used)
{
    uint8_t c = s[i];
    *used = 1;
    if (i + 1 < n && (s[i + 1] == 0xDE || s[i + 1] == 0xDF)) {
        for (int k = 0; k < HC_NCOMB && hc_comb[k].base <= c; k++)
            if (hc_comb[k].base == c && hc_comb[k].mark == s[i + 1]) { *used = 2; return hc_comb[k].u; }
    }
    return hc_dec[c] ? hc_dec[c] : '?';
}

static int len_of(const char *s, int n)
{
    int l = 0;
    while ((n < 0 || l < n) && s[l]) l++;
    return l;
}

int htrk_hc_to_utf16(const char *s, int n, uint16_t *out, int cap)
{
    const uint8_t *p = (const uint8_t *)s;
    int len = len_of(s, n), w = 0;
    for (int i = 0, used; i < len && w < cap; i += used) out[w++] = dec1(p, i, len, &used);
    return w;
}

int htrk_hc_to_utf8(const char *s, int n, char *out, int cap)
{
    const uint8_t *p = (const uint8_t *)s;
    int len = len_of(s, n), w = 0;
    if (cap < 1) return 0;
    for (int i = 0, used; i < len; i += used) {
        uint16_t u = dec1(p, i, len, &used);
        int k = u < 0x80 ? 1 : u < 0x800 ? 2 : 3;
        if (w + k > cap - 1) break;
        if (k == 1) out[w++] = (char)u;
        else if (k == 2) { out[w++] = (char)(0xC0 | (u >> 6)); out[w++] = (char)(0x80 | (u & 0x3F)); }
        else {
            out[w++] = (char)(0xE0 | (u >> 12));
            out[w++] = (char)(0x80 | ((u >> 6) & 0x3F));
            out[w++] = (char)(0x80 | (u & 0x3F));
        }
    }
    out[w] = 0;
    return w;
}

/* UTF-8 を 1 字。壊れていれば 0xFFFD。進んだバイト数を *adv に */
static uint32_t utf8_1(const uint8_t *p, int *adv)
{
    uint32_t c = p[0];
    int k = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
    if (k < 0) { *adv = 1; return 0xFFFD; }
    if (k) c &= 0x3Fu >> k;
    for (int i = 1; i <= k; i++) {
        if ((p[i] & 0xC0) != 0x80) { *adv = i; return 0xFFFD; }
        c = (c << 6) | (p[i] & 0x3F);
    }
    *adv = k + 1;
    return c;
}

/* Unicode 1 字 → バイト列 (b に、数を返す。書けなければ 0) */
static int enc1(uint32_t u, uint8_t *b)
{
    if (u >= 0x20 && u < 0x7F) { b[0] = (uint8_t)u; return 1; }
    if ((u >= 0xFF10 && u <= 0xFF19) || (u >= 0xFF21 && u <= 0xFF3A) || (u >= 0xFF41 && u <= 0xFF5A)) {
        b[0] = (uint8_t)(u - 0xFEE0); return 1;                    /* 全角英数 */
    }
    if (u >= 0xFF61 && u <= 0xFF9F) { b[0] = (uint8_t)(0xA1 + (u - 0xFF61)); return 1; }   /* 半角カナ */
    int lo = 0, hi = HC_NENC - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (hc_enc[m].u == u) {
            int k = 0;
            while (k < 3 && hc_enc[m].b[k]) { b[k] = hc_enc[m].b[k]; k++; }
            return k;
        }
        if (hc_enc[m].u < u) lo = m + 1; else hi = m - 1;
    }
    return 0;
}

int htrk_hc_from_utf8(const char *u, char *out, int cap, int *lost)
{
    const uint8_t *p = (const uint8_t *)u;
    int w = 0, nlost = 0;
    if (cap < 1) { if (lost) *lost = 0; return 0; }
    while (*p) {
        int adv;
        uint32_t c = utf8_1(p, &adv);
        p += adv;
        uint8_t b[3];
        int k = enc1(c, b);
        if (!k) { b[0] = '?'; k = 1; nlost++; }
        if (w + k > cap - 1) break;
        for (int i = 0; i < k; i++) out[w++] = (char)b[i];
    }
    out[w] = 0;
    if (lost) *lost = nlost;
    return w;
}
