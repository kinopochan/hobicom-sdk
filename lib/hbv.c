/* hbv.c -- hbv.h 参照 (ヘッダの解析とソフト版のフレーム展開)。jintori の src/hbv.c から
 * PC 専用の hbv_read_still_file() (stdio) を除いたもの。 */
#include "hbv.h"

static uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

int hbv_parse_header(const uint8_t *p, size_t n, HbvHeader *h) {
    if (n < 64) return 0;
    if (p[0] != 'H' || p[1] != 'B' || p[2] != 'V' || p[3] != 0) return 0;
    if (rd16(p + 8) != HBV_W || rd16(p + 10) != HBV_H) return 0;
    h->flags = rd16(p + 6);
    h->max_method = rd16(p + 14);
    if (h->max_method > 2) return 0;
    h->interval_us = rd32(p + 16);
    h->nframes = rd32(p + 20);
    h->pcm_off = rd32(p + 24);
    h->pcm_len = rd32(p + 28);
    h->pcm_rate = rd32(p + 32);
    h->pcm_bits = p[36];
    h->pcm_ch = p[37];
    h->idx_off = rd32(p + 40);
    h->fs_off = rd32(p + 44);
    h->comp_total = rd32(p + 52);
    /* rev7: PCM 分散配置 (予約欄だったので、旧ファイルでは 0) */
    h->chunk_bytes = (h->flags & HBV_FLAG_PCM_CHUNKED) ? rd16(p + 38) : 0;
    h->ctbl_off    = (h->flags & HBV_FLAG_PCM_CHUNKED) ? rd32(p + 56) : 0;
    h->nchunks     = (h->flags & HBV_FLAG_PCM_CHUNKED) ? rd32(p + 60) : 0;
    return h->nframes > 0 && h->interval_us > 0;
}

int hbv_decode_frame(const uint8_t *fp, size_t avail, const uint16_t *prev, uint16_t *out) {
    if (avail < 2) return -1;
    uint16_t method = rd16(fp);
    const uint8_t *p = fp + 2, *end = fp + avail;
    if (method == 0) {                              /* 無圧縮 */
        if ((size_t)(end - p) < (size_t)HBV_PIXELS * 2) return -1;
        for (uint32_t i = 0; i < HBV_PIXELS; i++) out[i] = rd16(p + i * 2);
        return 0;
    }
    uint32_t di = 0;                                /* 出力内のワード位置 */
    for (;;) {
        if (end - p < 2) return -1;
        uint16_t c = rd16(p);
        p += 2;
        uint32_t t = c >> 14, n = c & 0x3FFFu;
        if (t == 3) break;                          /* END */
        if (di + n > HBV_PIXELS) return -1;
        if (t == 0) {                               /* SKIP: prevのdiからnワード */
            for (uint32_t i = 0; i < n; i++) out[di + i] = prev ? prev[di + i] : 0;
        } else if (t == 1) {                        /* COPY: 直後のnワード */
            if ((size_t)(end - p) < (size_t)n * 2) return -1;
            for (uint32_t i = 0; i < n; i++) out[di + i] = rd16(p + i * 2);
            p += (size_t)n * 2;
        } else {                                    /* FILL: 直後の1ワード×n */
            if (end - p < 2) return -1;
            uint16_t v = rd16(p);
            p += 2;
            for (uint32_t i = 0; i < n; i++) out[di + i] = v;
        }
        di += n;
    }
    return di == HBV_PIXELS ? 0 : -1;
}
