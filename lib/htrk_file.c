/* htrk_file.c -- htrk_file.h 参照。SPDX-License-Identifier: 0BSD */
#include "htrk_file.h"

#define HDR_SIZE   52u          /* 名前の終わりまで */
#define INS_SIZE   16u

/* ---- 書く ---- */

typedef struct { uint8_t *p; uint32_t n, cap; int over; } Wr;

static void w8(Wr *w, uint8_t v)
{
    if (w->p) { if (w->n < w->cap) w->p[w->n] = v; else w->over = 1; }
    w->n++;
}
static void w16(Wr *w, uint32_t v) { w8(w, (uint8_t)(v >> 8)); w8(w, (uint8_t)v); }
static void w32(Wr *w, uint32_t v) { w16(w, v >> 16); w16(w, v & 0xFFFFu); }

/* 1 パターンを詰めて書く (行ごとに「空でないトラックの印」+ 中身) */
static void put_pattern(Wr *w, const HtrkSong *s, int ntrk, int pat)
{
    for (int r = 0; r < s->rows; r++) {
        uint32_t mask = 0;
        for (int t = 0; t < ntrk; t++) {
            const HtrkCell *c = htrk_cell(s, ntrk, pat, r, t);
            if (c->note || c->ins || c->vol || c->fx || c->fxp) mask |= 1u << t;
        }
        w32(w, mask);
        for (int t = 0; t < ntrk; t++) {
            if (!(mask & (1u << t))) continue;
            const HtrkCell *c = htrk_cell(s, ntrk, pat, r, t);
            uint8_t what = (uint8_t)((c->note ? 1u : 0u) | (c->ins ? 2u : 0u) | (c->vol ? 4u : 0u) |
                                     ((c->fx || c->fxp) ? 8u : 0u));
            w8(w, what);
            if (what & 1u) w8(w, c->note);
            if (what & 2u) w8(w, c->ins);
            if (what & 4u) w8(w, c->vol);
            if (what & 8u) { w8(w, c->fx); w8(w, c->fxp); }
        }
    }
}

uint32_t htrk_save_mem(const HtrkSong *s, uint8_t *out, uint32_t cap)
{
    Wr w = { out, 0, cap, 0 };
    int ntrk = htrk_layout(s, 0, 0);

    w8(&w, 'H'); w8(&w, 'B'); w8(&w, 'T'); w8(&w, 0x1A);
    w16(&w, HTRK_FILE_VERSION);
    w16(&w, s->rows);
    w16(&w, s->norder);
    w16(&w, s->npat);
    w16(&w, s->nins);
    w8(&w, s->flags);
    w8(&w, s->npcm);
    w8(&w, s->speed);
    w8(&w, s->bpm);
    w16(&w, (uint32_t)ntrk);
    for (int i = 0; i < 32; i++) w8(&w, (uint8_t)s->name[i]);

    for (int i = 0; i < s->norder; i++) w8(&w, s->order[i]);

    for (int i = 0; i < s->nins; i++) {
        const HtrkIns *in = &s->ins[i];
        w8(&w, in->type); w8(&w, in->vol); w8(&w, in->patch); w8(&w, in->sustain);
        for (int k = 0; k < 8; k++) w8(&w, in->custom[k]);
        w8(&w, in->noise); w8(&w, 0); w8(&w, 0); w8(&w, 0);
    }

    for (int p = 0; p < s->npat; p++) {
        Wr cnt = { 0, 0, 0, 0 };
        put_pattern(&cnt, s, ntrk, p);
        w32(&w, cnt.n);                        /* 読む側が飛ばせるように、中身のバイト数を先に */
        put_pattern(&w, s, ntrk, p);
    }

    /* 版 2: サンプル */
    w16(&w, s->nsmp);
    for (int i = 0; i < s->nsmp; i++) {
        const HtrkSample *sm = &s->smp[i];
        for (int k = 0; k < 16; k++) w8(&w, (uint8_t)sm->name[k]);
        w32(&w, sm->len);
        w32(&w, sm->loop_start);
        w32(&w, sm->loop_len);
        w32(&w, sm->c4rate);
        for (uint32_t k = 0; k < sm->len; k++) w8(&w, (uint8_t)sm->data[k]);
    }
    return w.over ? 0 : w.n;
}

/* ---- 読む ---- */

typedef struct { const uint8_t *p; uint32_t n, len; int bad; } Rd;

static uint8_t r8(Rd *r)
{
    if (r->n >= r->len) { r->bad = 1; return 0; }
    return r->p[r->n++];
}
static uint32_t r16(Rd *r) { uint32_t a = r8(r); return (a << 8) | r8(r); }
static uint32_t r32(Rd *r) { uint32_t a = r16(r); return (a << 16) | r16(r); }

/* 全体を読む。dry なら書かずに検査だけ */
static int parse(HtrkSong *s, const uint8_t *buf, uint32_t len, const HtrkLoadBuf *b, int dry)
{
    Rd r = { buf, 0, len, 0 };
    HtrkSong t;
    uint8_t *tb = (uint8_t *)&t;
    for (unsigned i = 0; i < sizeof t; i++) tb[i] = 0;

    if (len < HDR_SIZE) return HTRK_E_MAGIC;
    if (r8(&r) != 'H' || r8(&r) != 'B' || r8(&r) != 'T' || r8(&r) != 0x1A) return HTRK_E_MAGIC;
    uint32_t ver = r16(&r);
    if (ver == 0) return HTRK_E_FORMAT;
    if (ver > HTRK_FILE_VERSION) return HTRK_E_VERSION;
    t.rows = (uint16_t)r16(&r);
    t.norder = (uint16_t)r16(&r);
    t.npat = (uint16_t)r16(&r);
    t.nins = (uint16_t)r16(&r);
    t.flags = r8(&r);
    t.npcm = r8(&r);
    t.speed = r8(&r);
    t.bpm = r8(&r);
    uint32_t ntrk = r16(&r);
    for (int i = 0; i < 32; i++) t.name[i] = (char)r8(&r);
    t.name[31] = 0;

    if (t.rows < 1 || t.rows > 256 || t.norder < 1 || t.norder > 256 || t.npat < 1 || t.npat > 256 ||
        t.nins > HTRK_MAXINS || t.npcm > 8 || t.speed < 1 || t.bpm < 32)
        return HTRK_E_FORMAT;
    if ((int)ntrk != htrk_layout(&t, 0, 0)) return HTRK_E_FORMAT;
    if ((uint32_t)t.npat * t.rows * ntrk > b->pat_cells || t.nins > b->ins_max) return HTRK_E_SPACE;

    for (int i = 0; i < t.norder; i++) {
        uint8_t o = r8(&r);
        if (o >= t.npat) return HTRK_E_FORMAT;
        if (!dry) b->order[i] = o;
    }

    for (int i = 0; i < t.nins; i++) {
        HtrkIns in;
        in.type = r8(&r); in.vol = r8(&r); in.patch = r8(&r); in.sustain = r8(&r);
        for (int k = 0; k < 8; k++) in.custom[k] = r8(&r);
        in.noise = r8(&r);
        (void)r8(&r); (void)r8(&r); (void)r8(&r);
        in.pad[0] = in.pad[1] = in.pad[2] = 0;
        if (!dry) b->ins[i] = in;
    }

    for (uint32_t p = 0; p < t.npat; p++) {
        uint32_t size = r32(&r), start = r.n;
        if (r.bad || size > len - r.n) return HTRK_E_FORMAT;
        for (uint32_t row = 0; row < t.rows; row++) {
            uint32_t mask = r32(&r);
            if (ntrk < 32 && (mask >> ntrk)) return HTRK_E_FORMAT;
            for (uint32_t k = 0; k < ntrk; k++) {
                HtrkCell c = { 0, 0, 0, 0, 0 };
                if (mask & (1u << k)) {
                    uint8_t what = r8(&r);
                    if (what & 1u) c.note = r8(&r);
                    if (what & 2u) c.ins = r8(&r);
                    if (what & 4u) c.vol = r8(&r);
                    if (what & 8u) { c.fx = r8(&r); c.fxp = r8(&r); }
                }
                if (!dry) b->pat[(p * t.rows + row) * ntrk + k] = c;
            }
            if (r.bad) return HTRK_E_FORMAT;
        }
        if (r.n - start != size) return HTRK_E_FORMAT;
    }

    if (ver >= 2) {
        uint32_t nsmp = r16(&r), used = 0;
        if (nsmp > HTRK_MAXSMP) return HTRK_E_FORMAT;
        if (nsmp > b->smp_max) return HTRK_E_SPACE;
        for (uint32_t i = 0; i < nsmp; i++) {
            HtrkSample sm;
            for (int k = 0; k < 16; k++) sm.name[k] = (char)r8(&r);
            sm.name[15] = 0;
            sm.len = r32(&r);
            sm.loop_start = r32(&r);
            sm.loop_len = r32(&r);
            sm.c4rate = r32(&r);
            if (r.bad || sm.len > len - r.n) return HTRK_E_FORMAT;
            if (sm.loop_start > sm.len || sm.loop_len > sm.len - sm.loop_start) return HTRK_E_FORMAT;
            if (sm.c4rate > 1000000u) return HTRK_E_FORMAT;
            if (sm.len > b->smpdata_cap - used) return HTRK_E_SPACE;
            sm.data = b->smpdata ? b->smpdata + used : 0;
            if (!dry) {
                for (uint32_t k = 0; k < sm.len; k++) b->smpdata[used + k] = (int8_t)r.p[r.n + k];
                b->smp[i] = sm;
            }
            r.n += sm.len;
            used += sm.len;
        }
        t.nsmp = (uint16_t)nsmp;
    }
    if (r.bad) return HTRK_E_FORMAT;

    if (!dry) {
        t.order = b->order;
        t.pat = b->pat;
        t.ins = b->ins;
        t.smp = b->smp;
        *s = t;
    }
    return 0;
}

int htrk_load_mem(HtrkSong *s, const uint8_t *buf, uint32_t len, const HtrkLoadBuf *b)
{
    int e = parse(s, buf, len, b, 1);
    if (e) return e;
    return parse(s, buf, len, b, 0);
}
