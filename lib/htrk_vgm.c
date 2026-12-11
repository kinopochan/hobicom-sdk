/* htrk_vgm.c -- htrk_vgm.h 参照。SPDX-License-Identifier: 0BSD
 *
 * 並び: ヘッダ (0x80) / [PCM: 0x67 データブロック (型 0x00 = YM2612 PCM) / YM2612 と DAC ストリームの初期化] /
 *       コマンド ... / 0x66 / GD3
 * 曲は 2 回回す。1 回目は書かずに、ループの戻り先と長さを決める。2 回目に書く。
 */
#include "htrk_vgm.h"
#include "htrk_hcode.h"

#define HDR 0x80u                         /* VGM 1.51 / 1.60 のヘッダ */

static uint8_t *g_out;
static uint32_t g_cap, g_n, g_nopll, g_npsg;
static uint8_t  g_over;

static void b8(uint8_t v) { if (g_n < g_cap) g_out[g_n] = v; else g_over = 1; g_n++; }
static void b32(uint32_t v) { b8((uint8_t)v); b8((uint8_t)(v >> 8)); b8((uint8_t)(v >> 16)); b8((uint8_t)(v >> 24)); }
static void put32(uint32_t at, uint32_t v)
{
    if (at + 4 > g_cap) return;
    g_out[at] = (uint8_t)v; g_out[at + 1] = (uint8_t)(v >> 8);
    g_out[at + 2] = (uint8_t)(v >> 16); g_out[at + 3] = (uint8_t)(v >> 24);
}

/* 1 なら音源への書き込みを VGM に入れない。ループする曲の終わりで横取りを外すとき (htrk_capture(0, 0) が
 * 全部の音を消す: リズムモードを切る 0x0E = 0 など) に立てる。入れるとループの中に入り、
 * 2 周目からリズムが鳴らなくなる (リズムモードを入れる書き込みはループ点より前にある) */
static uint8_t g_mute;

static void cap_opll(uint8_t reg, uint8_t data) { if (g_mute) return; b8(0x51); b8(reg); b8(data); g_nopll++; }
static void cap_psg(uint8_t b1, uint8_t b2)
{
    if (g_mute) return;
    b8(0x50); b8(b1);                     /* 1 バイトの命令は同じ物が 2 回来る。VGM には 1 回 */
    if (b2 != b1) { b8(0x50); b8(b2); }
    g_npsg++;
}

static void wait(uint32_t n)
{
    while (n) {
        uint32_t w = n > 65535u ? 65535u : n;
        if (w == 735u) b8(0x62);
        else if (w == 882u) b8(0x63);
        else if (w <= 16u) b8((uint8_t)(0x70u + w - 1u));
        else { b8(0x61); b8((uint8_t)w); b8((uint8_t)(w >> 8)); }
        n -= w;
    }
}

static void gd3_str(const char *s)        /* UTF-16LE、NUL 終わり */
{
    if (s) for (; *s; s++) { b8((uint8_t)*s); b8(0); }
    b8(0); b8(0);
}

static void gd3_hc(const char *s, int n)  /* ほびこんコード (曲名) を UTF-16LE に、NUL 終わり */
{
    uint16_t u[64];
    int k = htrk_hc_to_utf16(s, n, u, 64);
    for (int i = 0; i < k; i++) { b8((uint8_t)u[i]); b8((uint8_t)(u[i] >> 8)); }
    b8(0); b8(0);
}

/* PCM: データブロックの中身を直に書く所 */
static uint32_t g_pcm_at, g_pcm_n, g_pcm_rate;
static uint8_t  g_pcm_on;

static void pcm_put(uint32_t n)           /* 混ぜて 8bit unsigned でデータブロックへ */
{
    int16_t b[64];
    while (n) {
        uint32_t m = n > 64u ? 64u : n;
        htrk_pcm_render(b, (int)m);
        for (uint32_t i = 0; i < m; i++) {
            int32_t v = (b[i] + 128) >> 8;
            if (v > 127) v = 127;
            uint32_t at = g_pcm_at + g_pcm_n + i;
            if (at < g_cap) g_out[at] = (uint8_t)(v + 128);
        }
        g_pcm_n += m;
        n -= m;
    }
}

static void stream_start(uint32_t ofs)    /* ストリーム 0 をデータの ofs から終わりまで */
{
    b8(0x93); b8(0x00); b32(ofs); b8(0x03); b32(0);
}

/* 曲を回す。pass 0: 書かずに、戻り先が前に通った行になる最初の「戻り」を探す (*tgt と *nloop を決める)。
 * pass 1: 書く。tgt (順番 << 8 | 行) に初めて着いた所をループ点にし、nloop 回目の戻りで止める */
static uint8_t g_vis[65536 / 8];

static void run(const HtrkSong *s, uint64_t us_end, int pass, uint32_t *tgt, uint32_t *nloop,
                uint32_t *samples, uint32_t *loop_ofs, uint32_t *loop_smp, uint64_t *us_total)
{
    uint32_t smp = 0, nl = 0, lofs = 0, lsmp = 0;
    uint64_t us = 0;
    int found = 0, started = 0;
    for (uint32_t i = 0; i < sizeof g_vis; i++) g_vis[i] = 0;
    if (!htrk_play(s, 0, 0)) { *samples = 0; *us_total = 0; return; }
    while (us < us_end) {
        HtrkStatus st;
        htrk_status(&st);
        if (st.tick == 0) {
            uint32_t k = ((uint32_t)st.order << 8) | st.row;
            g_vis[k >> 3] |= (uint8_t)(1u << (k & 7u));
            if (pass && !lofs && k == *tgt) {
                lofs = g_n; lsmp = smp;
                if (g_pcm_on) { stream_start(g_pcm_n); started = 1; }   /* ループで戻ったらここから鳴らし直す */
            }
        }
        if (pass && g_pcm_on && !started) { stream_start(0); started = 1; }
        uint32_t loops = st.loops;
        uint32_t t = htrk_tick();
        uint64_t s0 = us * 441u / 10000u;
        uint64_t p0 = us * g_pcm_rate / 1000000u;
        us += t;
        uint32_t w = (uint32_t)(us * 441u / 10000u - s0);
        if (pass && g_pcm_on) pcm_put((uint32_t)(us * g_pcm_rate / 1000000u - p0));
        wait(w);
        smp += w;
        htrk_status(&st);
        if (st.loops != loops) {                     /* 戻った */
            nl++;
            uint32_t k = ((uint32_t)st.order << 8) | st.row;
            if (!pass && (g_vis[k >> 3] & (1u << (k & 7u)))) { *tgt = k; *nloop = nl; found = 1; break; }
            if (pass && nl == *nloop) { found = 1; break; }
        }
    }
    *samples = smp;
    *us_total = us;
    if (pass) {
        *loop_ofs = found ? lofs : 0;
        *loop_smp = found && lofs ? smp - lsmp : 0;
    } else if (!found) {
        *nloop = 0;
    }
}

uint32_t htrk_vgm(const HtrkSong *s, uint8_t *out, uint32_t cap, uint32_t max_sec, unsigned flags, HtrkVgmInfo *info)
{
    uint64_t us_end = (uint64_t)max_sec * 1000000u, us_total = 0;
    uint32_t tgt = 0xFFFFFFFFu, nloop = 0, samples = 0, loop_ofs = 0, loop_smp = 0;

    g_pcm_on = 0;
    htrk_capture(cap_opll, cap_psg);
    g_out = out; g_cap = 0; g_n = 0;                   /* 1 回目: 書かない (g_cap = 0 で数えるだけ) */
    run(s, us_end, 0, &tgt, &nloop, &samples, &loop_ofs, &loop_smp, &us_total);
    if (!nloop) tgt = 0xFFFFFFFFu;

    g_out = out; g_cap = cap; g_n = 0; g_nopll = g_npsg = 0; g_over = 0;
    for (uint32_t i = 0; i < HDR; i++) b8(0);
    g_pcm_n = 0;
    if ((flags & HTRK_VGM_PCM) && s->npcm) {
        g_pcm_on = 1;
        g_pcm_rate = htrk_pcm_rate();                  /* htrk_play (1 回目) が曲のレートにしてある */
        uint32_t len = (uint32_t)(us_total * g_pcm_rate / 1000000u);   /* 2 回目も同じ長さになる */
        b8(0x67); b8(0x66); b8(0x00); b32(len);
        g_pcm_at = g_n;
        g_n += len;                                    /* 中身は回しながら pcm_put が書く */
        if (g_n > g_cap) g_over = 1;
        b8(0x52); b8(0x2B); b8(0x80);                  /* YM2612: DAC を使う */
        b8(0x53); b8(0xB6); b8(0xC0);                  /* 6ch (DAC) を左右に */
        b8(0x52); b8(0x2A); b8(0x80);                  /* 無音 */
        b8(0x90); b8(0x00); b8(0x02); b8(0x00); b8(0x2A);   /* ストリーム 0 = YM2612 の 0x2A */
        b8(0x91); b8(0x00); b8(0x00); b8(0x01); b8(0x00);   /* データは型 0x00、1 バイトずつ */
        b8(0x92); b8(0x00); b32(g_pcm_rate);
    }
    if (nloop) run(s, ~(uint64_t)0, 1, &tgt, &nloop, &samples, &loop_ofs, &loop_smp, &us_total);
    else       run(s, us_end, 1, &tgt, &nloop, &samples, &loop_ofs, &loop_smp, &us_total);
    g_mute = loop_ofs != 0;                            /* ループするなら、終わりで音を消すのは入れない */
    htrk_capture(0, 0);
    g_mute = 0;
    if (g_pcm_on) { b8(0x94); b8(0x00); }              /* 止める (データの終わりと同じ時) */
    b8(0x66);
    uint32_t pcm_bytes = g_pcm_on ? g_pcm_n : 0;
    int pcm_dropped = s->npcm && !g_pcm_on;
    g_pcm_on = 0;

    uint32_t gd3 = g_n;
    b8('G'); b8('d'); b8('3'); b8(' ');
    b8(0x00); b8(0x01); b8(0); b8(0);               /* 版 1.00 */
    uint32_t gd3_len_at = g_n;
    b32(0);
    uint32_t gd3_body = g_n;
    int jp = 0;                                               /* 曲名にかな・カナがあれば日本語の欄にも */
    for (int i = 0; i < 32 && s->name[i]; i++) if ((uint8_t)s->name[i] >= 0x80) jp = 1;
    if (s->name[0]) gd3_hc(s->name, 32); else gd3_str("untitled");   /* 曲名 (英 / 日) */
    if (jp) gd3_hc(s->name, 32); else gd3_str(0);
    gd3_str(0); gd3_str(0);                                   /* ゲーム */
    gd3_str("hobicom"); gd3_str(0);                           /* 機種 */
    gd3_str(0); gd3_str(0);                                   /* 作者 */
    gd3_str(0);                                               /* 日付 */
    gd3_str("hobicom tracker");                               /* 変換した物 */
    gd3_str(pcm_dropped ? "PCM tracks are not included" :
            pcm_bytes ? "PCM tracks: YM2612 DAC stream (premixed)" : 0);   /* 注記 */
    if (g_over) return 0;
    put32(gd3_len_at, g_n - gd3_body);

    out[0] = 'V'; out[1] = 'g'; out[2] = 'm'; out[3] = ' ';
    put32(0x04, g_n - 4);
    put32(0x08, pcm_bytes ? 0x160 : 0x151);   /* DAC ストリーム制御は 1.60 から */
    put32(0x0C, 3579545);                 /* SN76489 */
    put32(0x10, 3579545);                 /* YM2413 */
    put32(0x14, gd3 - 0x14);
    put32(0x18, samples);
    put32(0x1C, loop_ofs ? loop_ofs - 0x1C : 0);
    put32(0x20, loop_ofs ? loop_smp : 0);
    if (pcm_bytes) put32(0x2C, 7670453);  /* YM2612 (DAC だけ使う) */
    put32(0x34, HDR - 0x34);
    out[0x28] = 0x09; out[0x2A] = 16;     /* SN76489 の帰還 0x0009、シフト 16 (SEGA 型、既定) */

    if (info) {
        info->bytes = g_n;
        info->samples = samples;
        info->loop_samples = loop_ofs ? loop_smp : 0;
        info->opll_writes = g_nopll;
        info->psg_writes = g_npsg;
        info->pcm_bytes = pcm_bytes;
    }
    return g_n;
}
