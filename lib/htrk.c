/* htrk.c -- htrk.h 参照。SPDX-License-Identifier: 0BSD
 *
 * 高さは 1/64 半音を単位にした直線の値 (0 = C-0)。チップの値 (OPLL の F-Number と
 * ブロック、PSG の周期) には出すときだけ直す。効果 (滑らせる・ビブラート) はチップによらず同じに効く。
 */
#include "htrk.h"

#ifdef HTRK_HOST
#define TMR_NOW_MS() 0u
#else
#include "hwmap.h"
#endif

/* ---- 高さ → チップの値 ---- */

/* C7..C8 の周波数 × 64 (A4 = 440Hz)。オクターブ 7 で引いて右へずらす。 */
static const uint32_t s_f7[13] = {
    133952, 141918, 150356, 159297, 168769, 178805, 189437,
    200702, 212636, 225280, 238676, 252868, 267905
};

/* 高さ (1/64 半音) → 周波数 × 64 */
static uint32_t pitch_f64(int32_t p)
{
    if (p < 0) p = 0;
    uint32_t semi = (uint32_t)p >> 6, frac = (uint32_t)p & 63u;
    uint32_t oct = semi / 12u, s = semi - oct * 12u;
    uint32_t f = s_f7[s] + (((s_f7[s + 1] - s_f7[s]) * frac) >> 6);
    if (oct <= 7) {
        for (uint32_t i = oct; i < 7; i++) f >>= 1;     /* 量が変数のシフトを避ける (-m2) */
    } else {
        for (uint32_t i = 7; i < oct && i < 9; i++) f <<= 1;
    }
    return f;
}

/* OPLL: fnum = f × 2^19 / 49716 / 2^block。f64 × 675 / 4096 = ブロック 0 の fnum (誤差 0.2 セント) */
static void pitch_opll(int32_t p, uint16_t *fnum, uint8_t *blk)
{
    uint32_t fn = (pitch_f64(p) * 675u) >> 12;
    uint8_t b = 0;
    while (fn > 511u && b < 7) { fn = (fn + 1u) >> 1; b++; }
    if (fn > 511u) fn = 511u;
    *fnum = (uint16_t)fn;
    *blk = b;
}

/* PSG: 周期 = 3579545 / 32 / f = 7159091 / f64 */
static uint16_t pitch_psg(int32_t p)
{
    uint32_t f = pitch_f64(p);
    if (f == 0) return 1023u;
    uint32_t per = (7159091u + f / 2u) / f;
    if (per < 1u) per = 1u;
    if (per > 1023u) per = 1023u;
    return (uint16_t)per;
}

/* ビブラートの形 (64 段の 1/4、0..127) */
static const uint8_t s_sin[17] = { 0, 12, 25, 37, 49, 60, 71, 81, 90, 98, 106, 112, 117, 122, 125, 126, 127 };
static int32_t vib_wave(uint8_t pos)
{
    pos &= 63u;
    uint8_t q = pos & 15u;
    switch (pos >> 4) {
    case 0:  return s_sin[q];
    case 1:  return s_sin[16 - q];
    case 2:  return -(int32_t)s_sin[q];
    default: return -(int32_t)s_sin[16 - q];
    }
}

/* ---- 状態 ---- */

typedef struct {
    uint8_t  kind, hw;
    uint8_t  ins;
    uint8_t  on;            /* 鍵を押している */
    uint8_t  retrig;        /* このティックで鳴らし直す */
    uint8_t  vol4;          /* 音量 × 4 (0-60) */
    int16_t  pitch, target;
    uint8_t  fx, fxp;
    uint8_t  m_slide, m_porta, m_vslide, vib_spd, vib_dep, vib_pos;
    uint8_t  cut_at, delay_at;
    uint8_t  sustain;
    uint8_t  noise;         /* NOI: bit4 白、bit1-0 速さ */
    uint8_t  kon;
    uint32_t smp_ofs;       /* PCM: 鳴らし始めの位置 (9xx / Pxx) */
    HtrkCell delayed;
    /* 書いた値 (変わったときだけ書く) */
    uint16_t o_tone;        /* FM: blk<<9|fnum、SQ: 周期 */
    uint8_t  o_r30, o_key, o_att, o_noise;
} Chan;

static const HtrkSong *g_s;
static int      g_ntrk;
static Chan     g_ch[HTRK_MAXTRK];
static uint16_t g_ord, g_row;
static uint8_t  g_tick, g_speed, g_bpm;
static int16_t  g_jump, g_break;
static uint32_t g_acc, g_loops;
static uint8_t  g_rhy_bits;          /* 0x0E の下 5 ビット */
static uint8_t  g_rhy_vol[3];        /* 0x36-0x38 に書いた値 */
static uint8_t  g_custom;            /* 0x00-0x07 に入っている楽器の番号 (0 = 不明) */
#ifndef HTRK_HOST
static uint32_t g_last_ms;
#endif
static volatile uint8_t g_active, g_lock;
static uint8_t  g_loop_pat;          /* HTRK_PLAY_PATTERN */

/* PCM の声 (混ぜる 1 本)。htrk_tick (割り込み) が書き、htrk_pcm_mix (割り込み) が読む */
typedef struct {
    const HtrkSample *smp;
    uint32_t pos, frac;     /* 位置 (サンプル) と端数 (16 ビット) */
    uint32_t step;          /* 1 出力サンプルあたりの進み (16.16) */
    uint8_t  vol;           /* 0-15 */
    uint8_t  active;
} Voice;

static Voice    g_voice[8];
static uint32_t g_pcm_rate = 16000u;

/* 効果音の声 (htrk_sfx_play)。曲の声とは別で、silence_all (曲の差し替え・止める) では止めない。
 * 割り込み (htrk_pcm_mix) が読む。書くのは g_lock を立てた間だけ */
typedef struct {
    Voice      v;
    HtrkSample smp;         /* 渡されたデータ (c4rate = そのレート) */
    uint8_t    gen;         /* ハンドルの世代 (止めたあとの古いハンドルを見分ける) */
    uint32_t   seq;         /* 鳴らし始めた順 (空きがないとき古い物を止める) */
} Sfx;
static Sfx      g_sfx[HTRK_SFX_VOICES];
static uint32_t g_sfx_seq;

static const HtrkIns s_def_opll = { HTRK_INS_OPLL, 15, 1, 0, {0}, 0, {0} };
static const HtrkIns s_def_psg  = { HTRK_INS_PSG, 15, 0, 0, {0}, 0x10, {0} };

static const HtrkIns *ins_of(const Chan *c)
{
    if (c->ins && c->ins <= g_s->nins) return &g_s->ins[c->ins - 1];
    return (c->kind == HTRK_K_FM || c->kind == HTRK_K_RHY) ? &s_def_opll : &s_def_psg;
}

/* ---- 並び ---- */

int htrk_layout(const HtrkSong *s, uint8_t *kind, uint8_t *hw)
{
    int n = 0, i;
#define PUT(k, h) do { if (kind) kind[n] = (k); if (hw) hw[n] = (uint8_t)(h); n++; } while (0)
    int nfm = (s->flags & HTRK_F_RHYTHM) ? 6 : 9;
    for (i = 0; i < nfm; i++) PUT(HTRK_K_FM, i);
    if (s->flags & HTRK_F_RHYTHM) for (i = 0; i < 5; i++) PUT(HTRK_K_RHY, i);
    for (i = 0; i < 3; i++) PUT(HTRK_K_SQ, i);
    PUT(HTRK_K_NOI, 3);
    for (i = 0; i < s->npcm && i < 8; i++) PUT(HTRK_K_PCM, i);
#undef PUT
    return n;
}

const char *htrk_track_name(uint8_t kind, uint8_t hw)
{
    static const char fm[9][4] = { "FM1", "FM2", "FM3", "FM4", "FM5", "FM6", "FM7", "FM8", "FM9" };
    static const char rh[5][4] = { "BD", "SD", "TOM", "CYM", "HH" };
    static const char sq[3][4] = { "SQ1", "SQ2", "SQ3" };
    static const char pc[8][4] = { "PC1", "PC2", "PC3", "PC4", "PC5", "PC6", "PC7", "PC8" };
    switch (kind) {
    case HTRK_K_FM:  return hw < 9 ? fm[hw] : "?";
    case HTRK_K_RHY: return hw < 5 ? rh[hw] : "?";
    case HTRK_K_SQ:  return hw < 3 ? sq[hw] : "?";
    case HTRK_K_NOI: return "NOI";
    default:         return hw < 8 ? pc[hw] : "?";
    }
}

/* ---- 音源 ---- */

/* 書き込みの行き先: ふつうは音源 (htrk_out_*)、htrk_capture の間は呼び出し側の関数 */
static void (*volatile g_cap_opll)(uint8_t, uint8_t);
static void (*volatile g_cap_psg)(uint8_t, uint8_t);
static volatile uint8_t g_cap;

static void wr_opll(uint8_t reg, uint8_t data)
{
    if (g_cap) g_cap_opll(reg, data); else htrk_out_opll(reg, data);
}

static void wr_psg(uint8_t b1, uint8_t b2)
{
    if (g_cap) g_cap_psg(b1, b2); else htrk_out_psg(b1, b2);
}

static void psg1(uint8_t b) { wr_psg(b, b); }

static void silence_all(void)
{
    for (int i = 0; i < 8; i++) g_voice[i].active = 0;
    for (uint8_t a = 0x20; a <= 0x28; a++) wr_opll(a, 0x00);
    wr_opll(0x0E, 0x00);
    for (uint8_t ch = 0; ch < 4; ch++) psg1((uint8_t)(0x9Fu | (ch << 5)));
}

static void load_custom(uint8_t insno)
{
    if (!insno || insno > g_s->nins) return;
    const HtrkIns *in = &g_s->ins[insno - 1];
    for (uint8_t i = 0; i < 8; i++) wr_opll(i, in->custom[i]);
    g_custom = insno;
}

static uint8_t level_of(const Chan *c) { return (uint8_t)(c->vol4 >> 2); }

static int32_t out_pitch(const Chan *c)
{
    int32_t p = c->pitch;
    if (c->fx == '0' && c->fxp) {
        uint8_t k = (uint8_t)(g_tick % 3u);
        if (k == 1) p += (int32_t)(c->fxp >> 4) * 64;
        else if (k == 2) p += (int32_t)(c->fxp & 15u) * 64;
    }
    if (c->fx == '4')
        p += (vib_wave(c->vib_pos) * (int32_t)c->vib_dep * 8) >> 7;
    return p;
}

static void out_fm(Chan *c)
{
    const HtrkIns *in = ins_of(c);
    uint8_t ch = c->hw, patch = in->patch & 15u;
    uint16_t fn; uint8_t blk;
    pitch_opll(out_pitch(c), &fn, &blk);
    uint16_t tone = (uint16_t)((blk << 9) | fn);
    uint8_t r30 = (uint8_t)((patch << 4) | (15u - level_of(c)));
    uint8_t hi = (uint8_t)((c->sustain ? 0x20u : 0u) | (blk << 1) | (fn >> 8));

    if (c->retrig) {
        if (patch == 0 && g_custom != c->ins) load_custom(c->ins);
        wr_opll((uint8_t)(0x30 + ch), r30);
        wr_opll((uint8_t)(0x10 + ch), (uint8_t)fn);
        wr_opll((uint8_t)(0x20 + ch), hi);                  /* いったん離してから */
        wr_opll((uint8_t)(0x20 + ch), (uint8_t)(hi | 0x10u));
        c->o_r30 = r30; c->o_tone = tone; c->o_key = (uint8_t)(hi | 0x10u);
        c->retrig = 0;
        return;
    }
    if (r30 != c->o_r30) { wr_opll((uint8_t)(0x30 + ch), r30); c->o_r30 = r30; }
    uint8_t key = (uint8_t)(hi | (c->on ? 0x10u : 0u));
    if (tone != c->o_tone) {
        wr_opll((uint8_t)(0x10 + ch), (uint8_t)fn);
        c->o_tone = tone;
        c->o_key = 0xFFu;           /* 上位も書き直す */
    }
    if (key != c->o_key) { wr_opll((uint8_t)(0x20 + ch), key); c->o_key = key; }
}

static void out_rhy(Chan *c)
{
    uint8_t bit = (uint8_t)(0x10u >> c->hw);     /* BD 0x10 SD 0x08 TOM 0x04 CYM 0x02 HH 0x01 */
    if (c->retrig) {
        g_rhy_bits &= (uint8_t)~bit;
        wr_opll(0x0E, (uint8_t)(0x20u | g_rhy_bits));    /* 離してから叩く */
        g_rhy_bits |= bit;
        wr_opll(0x0E, (uint8_t)(0x20u | g_rhy_bits));
        c->retrig = 0;
    } else if (!c->on && (g_rhy_bits & bit)) {
        g_rhy_bits &= (uint8_t)~bit;
        wr_opll(0x0E, (uint8_t)(0x20u | g_rhy_bits));
    }
}

/* リズムの音量 (0x36-0x38) はまとめて書く */
static void out_rhy_vol(void)
{
    uint8_t att[5] = { 15, 15, 15, 15, 15 };
    for (int i = 0; i < g_ntrk; i++)
        if (g_ch[i].kind == HTRK_K_RHY) att[g_ch[i].hw] = (uint8_t)(15u - level_of(&g_ch[i]));
    uint8_t v[3];
    v[0] = att[0];                                   /* 0x36 下: BD */
    v[1] = (uint8_t)((att[4] << 4) | att[1]);        /* 0x37 上: HH 下: SD */
    v[2] = (uint8_t)((att[2] << 4) | att[3]);        /* 0x38 上: TOM 下: CYM */
    for (int i = 0; i < 3; i++)
        if (v[i] != g_rhy_vol[i]) { wr_opll((uint8_t)(0x36 + i), v[i]); g_rhy_vol[i] = v[i]; }
}

static void out_sq(Chan *c)
{
    uint8_t ch = c->hw;
    uint16_t per = pitch_psg(out_pitch(c));
    if (per != c->o_tone || c->retrig) {
        wr_psg((uint8_t)(0x80u | (ch << 5) | (per & 15u)), (uint8_t)((per >> 4) & 0x3Fu));
        c->o_tone = per;
    }
    uint8_t att = c->on ? (uint8_t)(15u - level_of(c)) : 15u;
    if (att != c->o_att) { psg1((uint8_t)(0x90u | (ch << 5) | att)); c->o_att = att; }
    c->retrig = 0;
}

static void out_noi(Chan *c)
{
    uint8_t nz = (uint8_t)(0xE0u | ((c->noise & 0x10u) ? 4u : 0u) | (c->noise & 3u));
    if (c->retrig || nz != c->o_noise) { psg1(nz); c->o_noise = nz; }   /* 書くとシフトレジスタが戻る */
    uint8_t att = c->on ? (uint8_t)(15u - level_of(c)) : 15u;
    if (att != c->o_att) { psg1((uint8_t)(0xF0u | att)); c->o_att = att; }
    c->retrig = 0;
}

static const HtrkSample *sample_of(const HtrkIns *in)
{
    if (in->type != HTRK_INS_PCM || !in->patch || in->patch > g_s->nsmp || !g_s->smp) return 0;
    const HtrkSample *sm = &g_s->smp[in->patch - 1];
    return (sm->data && sm->len && sm->c4rate) ? sm : 0;
}

/* 高さ → 進み (16.16)。C-4 (高さ 48*64) で c4rate になる */
static uint32_t pcm_step(const HtrkSample *sm, int32_t p)
{
    uint64_t num = ((uint64_t)sm->c4rate * pitch_f64(p)) << 16;
    uint64_t den = (uint64_t)pitch_f64(48 * 64) * g_pcm_rate;
    uint64_t st = num / den;
    return st > 0x00FFFFFFu ? 0x00FFFFFFu : (uint32_t)st;
}

static void out_pcm(Chan *c)
{
    Voice *v = &g_voice[c->hw & 7u];
    if (c->retrig) {
        const HtrkSample *sm = sample_of(ins_of(c));
        if (sm && c->smp_ofs < sm->len) {
            v->smp = sm;
            v->pos = c->smp_ofs;
            v->frac = 0;
            v->active = 1;
        } else {
            v->active = 0;
        }
        c->retrig = 0;
    }
    if (!c->on) v->active = 0;
    v->vol = level_of(c);
    if (v->active) v->step = pcm_step(v->smp, out_pitch(c));
}

/* 混ぜる強さ。1 本の最大 = 127 × 15 × 強さ (既定 4 で 7620 = 16bit の約 1/4)。
 * 実機で FM / PSG と並べて聞くと 8 (約 1/2) では PCM が目立ったので 4 に (2026-12-07) */
static volatile uint8_t g_pcm_gain = HTRK_PCM_GAIN_DEFAULT;

void htrk_pcm_set_gain(unsigned g) { g_pcm_gain = (uint8_t)(g > 16u ? 16u : g); }

/* 効果音の声の強さ。HTRK_SFX_GAIN_PCM = 曲の PC トラックと同じ (g_pcm_gain) */
static volatile uint8_t g_sfx_gain = HTRK_SFX_GAIN_PCM;

void htrk_sfx_set_gain(unsigned g) { g_sfx_gain = (uint8_t)(g == HTRK_SFX_GAIN_PCM ? g : g > 16u ? 16u : g); }

static void pcm_mix(int16_t *out, int n, int sfx);

void htrk_pcm_mix(int16_t *out, int n)
{
    if (g_cap) { for (int i = 0; i < n; i++) out[i] = 0; return; }   /* 横取りの間、割り込み側は無音 */
    pcm_mix(out, n, 1);
}

void htrk_pcm_render(int16_t *out, int n)
{
    if (g_cap) pcm_mix(out, n, 0); else for (int i = 0; i < n; i++) out[i] = 0;
}

/* 声 1 本を acc[0..m) に足す。鳴り終われば active を落とす */
static void mix_voice(Voice *v, int32_t *acc, int m, int32_t gain)
{
    const HtrkSample *sm = v->smp;
    const int8_t *d = sm->data;
    uint32_t pos = v->pos, frac = v->frac, si = v->step >> 16, sf = v->step & 0xFFFFu;
    uint32_t ll = sm->loop_len, end = ll ? sm->loop_start + ll : sm->len;
    if (end > sm->len) end = sm->len;
    int32_t vol = v->vol * gain;               /* 1 本の最大 127 × 15 × 16 = 30480。12 本足しても int32 に収まる */
    for (int i = 0; i < m; i++) {
        acc[i] += (int32_t)d[pos] * vol;
        frac += sf;
        pos += si + (frac >> 16);
        frac &= 0xFFFFu;
        if (pos >= end) {
            if (ll && ll <= end) { do pos -= ll; while (pos >= end); }
            else { v->active = 0; break; }
        }
    }
    v->pos = pos;
    v->frac = frac;
}

/* sfx: 効果音も混ぜる (割り込み側)。VGM の書き出し (htrk_pcm_render) は曲の声だけ */
static void pcm_mix(int16_t *out, int n, int sfx)
{
    int32_t acc[64];
    int32_t gain = g_pcm_gain, sgain = g_sfx_gain == HTRK_SFX_GAIN_PCM ? gain : g_sfx_gain;
    while (n > 0) {
        int m = n > 64 ? 64 : n;
        int any = 0;
        for (int i = 0; i < m; i++) acc[i] = 0;
        for (int k = 0; k < 8; k++) {
            Voice *v = &g_voice[k];
            if (!v->active || !v->vol) continue;
            any = 1;
            mix_voice(v, acc, m, gain);
        }
        for (int k = 0; sfx && k < HTRK_SFX_VOICES; k++) {
            Voice *v = &g_sfx[k].v;
            if (!v->active || !v->vol) continue;
            any = 1;
            mix_voice(v, acc, m, sgain);
        }
        for (int i = 0; i < m; i++) {
            int32_t x = any ? acc[i] : 0;
            out[i] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
        }
        out += m;
        n -= m;
    }
}

uint32_t htrk_pcm_rate(void) { return g_pcm_rate; }

/* ---- 効果音 ---- */

static uint32_t sfx_step(uint32_t rate)
{
    uint64_t st = ((uint64_t)rate << 16) / g_pcm_rate;
    return st > 0x00FFFFFFu ? 0x00FFFFFFu : st ? (uint32_t)st : 1u;
}

static int sfx_handle(int k) { return (int)g_sfx[k].gen * HTRK_SFX_VOICES + k; }

/* ハンドル → 声の番号 (古い・おかしいハンドルは -1) */
static int sfx_index(int h)
{
    if (h < 0) return -1;
    int k = h % HTRK_SFX_VOICES;
    return g_sfx[k].gen == (uint8_t)(h / HTRK_SFX_VOICES) ? k : -1;
}

int htrk_sfx_play(const int8_t *data, uint32_t len, uint32_t rate, uint8_t vol, int loop)
{
    if (!data || !len || !rate || rate > 1000000u) return -1;
    int k, best = -1;
    for (k = 0; k < HTRK_SFX_VOICES; k++) if (!g_sfx[k].v.active) break;
    if (k == HTRK_SFX_VOICES) {                    /* 空きがない: ループしない物のうち一番古い物を止める */
        for (int i = 0; i < HTRK_SFX_VOICES; i++)
            if (!g_sfx[i].smp.loop_len && (best < 0 || g_sfx[i].seq - g_sfx[best].seq > 0x80000000u)) best = i;
        if (best < 0) return -1;
        k = best;
    }
    g_lock = 1;
    Sfx *x = &g_sfx[k];
    x->v.active = 0;
    x->smp.data = data;
    x->smp.len = len;
    x->smp.loop_start = 0;
    x->smp.loop_len = loop ? len : 0;
    x->smp.c4rate = rate;
    x->gen = (uint8_t)((x->gen + 1u) & 0x7Fu);     /* ハンドルを正の int に収める */
    x->seq = ++g_sfx_seq;
    x->v.smp = &x->smp;
    x->v.pos = 0;
    x->v.frac = 0;
    x->v.step = sfx_step(rate);
    x->v.vol = (uint8_t)(vol > 15u ? 15u : vol);
    x->v.active = 1;
    if (!g_cap) htrk_out_pcm_rate(g_pcm_rate);     /* 曲をつないでいなくても輪を張る (張ってあれば何もしない) */
    g_lock = 0;
    return sfx_handle(k);
}

void htrk_sfx_stop(int h)
{
    g_lock = 1;
    if (h < 0) { for (int k = 0; k < HTRK_SFX_VOICES; k++) g_sfx[k].v.active = 0; }
    else { int k = sfx_index(h); if (k >= 0) g_sfx[k].v.active = 0; }
    g_lock = 0;
}

int htrk_sfx_busy(int h)
{
    int k = sfx_index(h);
    return k >= 0 && g_sfx[k].v.active;
}

void htrk_sfx_volume(int h, uint8_t vol)
{
    int k = sfx_index(h);
    if (k >= 0) g_sfx[k].v.vol = (uint8_t)(vol > 15u ? 15u : vol);
}

/* ---- 行とティック ---- */

static void cell_apply(Chan *c, const HtrkCell *e)
{
    if (e->ins) {
        c->ins = e->ins;
        const HtrkIns *in = ins_of(c);
        c->vol4 = (uint8_t)((in->vol & 15u) * 4u);
        c->sustain = in->sustain;
        if (c->kind == HTRK_K_NOI) c->noise = in->noise;
    }
    if (e->note >= 1 && e->note <= 96) {
        int16_t p = (int16_t)((e->note - 1) * 64);
        if (e->fx == '3' && c->on) {
            c->target = p;
        } else {
            c->pitch = c->target = p;
            c->on = 1;
            c->retrig = 1;
            c->smp_ofs = 0;
            c->kon++;
            c->vib_pos = 0;
        }
    } else if (e->note == HTRK_OFF) {
        c->on = 0;
    } else if (e->note == HTRK_CUT) {
        c->on = 0;
        c->vol4 = 0;
    }
    if (HTRK_HASVOL(e->vol)) c->vol4 = (uint8_t)((e->vol & 15u) * 4u);

    uint8_t x = (uint8_t)(e->fxp >> 4), y = (uint8_t)(e->fxp & 15u);
    switch (e->fx) {
    case '1': case '2': if (e->fxp) c->m_slide = e->fxp; break;
    case '3': if (e->fxp) c->m_porta = e->fxp; break;
    case '4': if (x) c->vib_spd = x; if (y) c->vib_dep = y; break;
    case 'A': if (e->fxp) c->m_vslide = e->fxp; break;
    case 'B': g_jump = e->fxp; break;
    case 'C': c->vol4 = (uint8_t)((e->fxp > 15 ? 15 : e->fxp) * 4u); break;
    case 'D': g_break = (int16_t)(x * 10 + y); break;
    case 'E':
        if (x == 0xC) { if (y == 0) { c->on = 0; c->vol4 = 0; } else c->cut_at = y; }
        break;
    case 'F':
        if (e->fxp == 0) break;
        if (e->fxp < 0x20) g_speed = e->fxp; else g_bpm = e->fxp;
        break;
    case 'I': if (e->fxp) load_custom(e->fxp); break;
    case 'N': c->noise = (uint8_t)((x ? 0x10u : 0u) | (y & 3u)); break;
    case 'S': c->sustain = e->fxp ? 1u : 0u; break;
    case '9': case 'P': c->smp_ofs = (uint32_t)e->fxp << 8; break;   /* PCM の始まりの位置 (× 256) */
    default: break;
    }
}

static void row_start(void)
{
    uint8_t pat = g_s->order[g_ord];
    for (int t = 0; t < g_ntrk; t++) {
        Chan *c = &g_ch[t];
        const HtrkCell *e = htrk_cell(g_s, g_ntrk, pat, g_row, t);
        c->fx = e->fx;
        c->fxp = e->fxp;
        c->cut_at = 0xFF;
        c->delay_at = 0;
        if (e->fx == 'E' && (e->fxp >> 4) == 0xD && (e->fxp & 15u)) {
            c->delay_at = (uint8_t)(e->fxp & 15u);
            c->delayed = *e;
            continue;
        }
        cell_apply(c, e);
    }
}

static void tick_fx(void)
{
    for (int t = 0; t < g_ntrk; t++) {
        Chan *c = &g_ch[t];
        switch (c->fx) {
        case '1': c->pitch = (int16_t)(c->pitch + c->m_slide); if (c->pitch > 96 * 64) c->pitch = 96 * 64; break;
        case '2': c->pitch = (int16_t)(c->pitch - c->m_slide); if (c->pitch < 0) c->pitch = 0; break;
        case '3':
            if (c->pitch < c->target) {
                c->pitch = (int16_t)(c->pitch + c->m_porta);
                if (c->pitch > c->target) c->pitch = c->target;
            } else if (c->pitch > c->target) {
                c->pitch = (int16_t)(c->pitch - c->m_porta);
                if (c->pitch < c->target) c->pitch = c->target;
            }
            break;
        case '4': c->vib_pos = (uint8_t)(c->vib_pos + c->vib_spd); break;
        case 'A': {
            int v = c->vol4, up = c->m_vslide >> 4, dn = c->m_vslide & 15;
            v = up ? v + up : v - dn;
            c->vol4 = (uint8_t)(v < 0 ? 0 : v > 60 ? 60 : v);
            break;
        }
        case 'E':
            if (g_tick == c->cut_at) { c->on = 0; c->vol4 = 0; }
            if (c->delay_at && g_tick == c->delay_at) cell_apply(c, &c->delayed);
            break;
        default: break;
        }
    }
}

static void output(void)
{
    int rhy = 0;
    for (int t = 0; t < g_ntrk; t++) {
        Chan *c = &g_ch[t];
        switch (c->kind) {
        case HTRK_K_FM:  out_fm(c); break;
        case HTRK_K_RHY: out_rhy(c); rhy = 1; break;
        case HTRK_K_SQ:  out_sq(c); break;
        case HTRK_K_NOI: out_noi(c); break;
        default: out_pcm(c); break;
        }
    }
    if (rhy) out_rhy_vol();
}

static void next_row(void)
{
    if (g_loop_pat) {                    /* パターンだけを繰り返す: 順番は動かさない */
        if (g_jump >= 0 || g_break >= 0) {
            g_row = (g_break >= 0) ? (uint16_t)g_break : 0;
            g_jump = g_break = -1;
            g_loops++;
        } else if (++g_row >= g_s->rows) {
            g_row = 0;
            g_loops++;
        }
    } else if (g_jump >= 0 || g_break >= 0) {
        uint16_t ord = (g_jump >= 0) ? (uint16_t)g_jump : (uint16_t)(g_ord + 1);
        if (g_jump >= 0 && ord <= g_ord) g_loops++;
        g_ord = ord;
        g_row = (g_break >= 0) ? (uint16_t)g_break : 0;
        g_jump = g_break = -1;
    } else if (++g_row >= g_s->rows) {
        g_row = 0;
        g_ord++;
    }
    if (g_ord >= g_s->norder) { g_ord = 0; g_loops++; }
    if (g_row >= g_s->rows) g_row = 0;
}

static void tick_ms_song(void);

uint32_t htrk_tick(void)
{
    if (!g_active) return 20000u;
    if (g_tick == 0) row_start(); else tick_fx();
    output();
    if (++g_tick >= g_speed) { g_tick = 0; next_row(); }
    return 2500000u / g_bpm;
}

void htrk_tick_ms(void)
{
    if (g_lock) return;
    if (g_cap) { htrk_out_pcm_ms(); return; }   /* 横取りの間: 曲は呼び出し側が htrk_tick で進める。PCM は無音 */
    if (g_active) tick_ms_song();
    htrk_out_pcm_ms();                   /* 止まっていても試し弾きの PCM は混ぜる */
}

static void tick_ms_song(void)
{
#ifndef HTRK_HOST
    uint32_t now = TMR_MS;               /* 割り込みが詰まっても遅れを取り戻す */
    uint32_t n = now - g_last_ms;
    g_last_ms = now;
    if (n > 50u) n = 50u;
#else
    uint32_t n = 1;
#endif
    while (n--) {
        g_acc += g_bpm;
        if (g_acc >= 2500u) { g_acc -= 2500u; htrk_tick(); }
    }
}

/* ---- 入口 ---- */

void htrk_init(void)
{
    g_lock = 1;
    g_active = 0;
    silence_all();
    g_lock = 0;
}

void htrk_stop(void)
{
    g_lock = 1;
    g_active = 0;
    silence_all();
    g_lock = 0;
}

/* 曲をつないで、チャンネルを初めの状態に (g_lock を立ててから呼ぶ) */
static void setup(const HtrkSong *s)
{
    uint8_t kind[HTRK_MAXTRK], hw[HTRK_MAXTRK];
    silence_all();
    g_s = s;
    g_ntrk = htrk_layout(s, kind, hw);
    for (int t = 0; t < HTRK_MAXTRK; t++) {
        Chan *c = &g_ch[t];
        uint8_t *b = (uint8_t *)c;
        for (unsigned i = 0; i < sizeof *c; i++) b[i] = 0;
        if (t < g_ntrk) { c->kind = kind[t]; c->hw = hw[t]; }
        c->o_tone = 0xFFFFu; c->o_r30 = 0xFFu; c->o_key = 0xFFu; c->o_att = 0xFFu; c->o_noise = 0xFFu;
        c->vol4 = 60;
        c->noise = 0x10u;
        c->cut_at = 0xFF;
    }
    g_custom = 0;
    g_rhy_bits = 0;
    g_rhy_vol[0] = g_rhy_vol[1] = g_rhy_vol[2] = 0xFFu;
    if (s->flags & HTRK_F_RHYTHM) {
        wr_opll(0x16, 0x20); wr_opll(0x26, 0x05);   /* リズムの高さ (YM2413 の資料の推奨値) */
        wr_opll(0x17, 0x50); wr_opll(0x27, 0x05);
        wr_opll(0x18, 0xC0); wr_opll(0x28, 0x01);
        wr_opll(0x0E, 0x20);
    }
    g_speed = s->speed ? s->speed : 6;
    g_bpm = s->bpm >= 32 ? s->bpm : 125;
    g_pcm_rate = (s->flags & HTRK_F_PCM8K) ? 8000u : 16000u;
    for (int k = 0; k < HTRK_SFX_VOICES; k++)      /* レートが変わっても効果音の高さはそのまま */
        if (g_sfx[k].v.active) g_sfx[k].v.step = sfx_step(g_sfx[k].smp.c4rate);
    if (!g_cap) htrk_out_pcm_rate(g_pcm_rate);
}

static int song_ok(const HtrkSong *s)
{
    return s && s->norder && s->rows && s->order && s->pat;
}

int htrk_attach(const HtrkSong *s)
{
    if (!song_ok(s)) return 0;
    g_lock = 1;
    g_active = 0;
    setup(s);
    g_lock = 0;
    return 1;
}

int htrk_play_ex(const HtrkSong *s, int order, int row, unsigned flags)
{
    if (!song_ok(s)) return 0;
    g_lock = 1;
    g_active = 0;
    setup(s);
    g_ord = (uint16_t)((order >= 0 && order < s->norder) ? order : 0);
    g_row = (uint16_t)((row >= 0 && row < s->rows) ? row : 0);
    g_tick = 0;
    g_jump = g_break = -1;
    g_loop_pat = (flags & HTRK_PLAY_PATTERN) ? 1u : 0u;
    g_acc = 2500u;                       /* 最初の 1ms で 1 ティック目 */
    g_loops = 0;
#ifndef HTRK_HOST
    g_last_ms = TMR_MS;
#endif
    g_active = 1;
    g_lock = 0;
    return 1;
}

int htrk_play(const HtrkSong *s, int order, int row) { return htrk_play_ex(s, order, row, 0); }

void htrk_capture(void (*opll)(uint8_t, uint8_t), void (*psg)(uint8_t, uint8_t))
{
    g_lock = 1;
    g_active = 0;
    silence_all();                       /* 今の行き先を黙らせてから切り替える */
    g_cap_opll = opll;
    g_cap_psg = psg;
    g_cap = (opll && psg) ? 1u : 0u;
    g_lock = 0;
}

/* 試し弾き: 1 つのチャンネルに音符を 1 つ。再生中でも止まっていてもよい */
static void out_one(Chan *c)
{
    switch (c->kind) {
    case HTRK_K_FM:  out_fm(c); break;
    case HTRK_K_RHY: out_rhy(c); out_rhy_vol(); break;
    case HTRK_K_SQ:  out_sq(c); break;
    case HTRK_K_NOI: out_noi(c); break;
    default: out_pcm(c); break;
    }
}

void htrk_note_on(int trk, uint8_t note, uint8_t ins, uint8_t vol)
{
    if (!g_s || trk < 0 || trk >= g_ntrk) return;
    HtrkCell e = { note, ins, vol, 0, 0 };
    g_lock = 1;
    Chan *c = &g_ch[trk];
    c->fx = 0; c->fxp = 0; c->cut_at = 0xFF; c->delay_at = 0;
    cell_apply(c, &e);
    out_one(c);
    g_lock = 0;
}

void htrk_reload_custom(uint8_t insno)
{
    if (!g_s) return;
    g_lock = 1;
    load_custom(insno);
    g_lock = 0;
}

void htrk_forget_custom(void)
{
    g_lock = 1;
    g_custom = 0;                        /* 次に自作音色の楽器を鳴らすとき書き直す */
    g_lock = 0;
}

void htrk_note_off(int trk)
{
    if (!g_s || trk < 0 || trk >= g_ntrk) return;
    g_lock = 1;
    g_ch[trk].on = 0;
    out_one(&g_ch[trk]);
    g_lock = 0;
}

void htrk_status(HtrkStatus *o)
{
    o->playing = g_active;
    o->order = g_ord; o->row = g_row; o->tick = g_tick;
    o->speed = g_speed; o->bpm = g_bpm; o->loops = g_loops;
    for (int t = 0; t < HTRK_MAXTRK; t++) {
        const Chan *c = &g_ch[t];
        o->level[t] = (t < g_ntrk && c->on) ? level_of(c) : 0;
        if (t < g_ntrk && c->kind == HTRK_K_PCM && !g_voice[c->hw & 7u].active) o->level[t] = 0;
        o->kon[t] = c->kon;
    }
}
