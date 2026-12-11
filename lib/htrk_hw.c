/* htrk_hw.c -- htrk.h の音源への書き込みを、ほびこんの実機 (直叩き) に。SPDX-License-Identifier: 0BSD
 *
 * OPLL / PSG はそれぞれ 8 段の FIFO 越し。満杯なら書き込みが待たされる (SDK の programming-reference §11)。
 *
 * PCM: ハードの PCM プレイヤを 1 本、DDR3 の輪のバッファ (16bit、ループ) で回し、1ms ごとに
 * 再生位置 (PCM_POS) の lead ms 先まで htrk_pcm_mix() で混ぜて書く。
 * htrk_hw_pcm_init() を呼ばなければ PCM は使わない (PCM プレイヤに触らない)。
 */
#include "htrk.h"
#include "htrk_hw.h"
#include "hwmap.h"

void htrk_out_opll(uint8_t reg, uint8_t data) { AUD_OPLL = ((uint32_t)reg << 8) | data; }
void htrk_out_psg(uint8_t b1, uint8_t b2)     { AUD_PSG = ((uint32_t)b1 << 8) | b2; }

static volatile uint32_t *g_ring;      /* 0 = PCM を使わない */
static uint32_t g_words;               /* 輪の語数 (1 語 = 2 サンプル) */
static uint32_t g_wpos;                /* 次に書く語 */
static uint32_t g_lead_ms = HTRK_HW_LEAD_MS;
static uint32_t g_lead;                /* 先へ書いておく語数 */
static volatile uint32_t g_rate;       /* 0 = 張っていない (割り込みは書かない) */
static uint8_t  g_released;            /* htrk_hw_pcm_release のあと: 張り直さない */
static uint8_t  g_wanted;              /* 輪を張った (か release の間に張ろうとした)。0 なら reclaim は張らない */
static uint32_t g_under;               /* 書くのが遅れて追いつかれた回数 */

void htrk_hw_pcm_init(uint32_t addr, uint32_t words)
{
    g_ring = (volatile uint32_t *)addr;
    g_words = words;
    g_rate = 0;
}

void htrk_hw_pcm_lead(uint32_t ms)
{
    g_lead_ms = ms;
    if (g_rate) g_lead = g_rate * g_lead_ms / 2000u;
}

uint32_t htrk_hw_pcm_underruns(void) { return g_under; }

/* 輪を張る。割り込みに書かれないよう g_rate = 0 にしてから、終わりで立てる */
static void ring_setup(uint32_t rate)
{
    g_rate = 0;
    AUD_PCTL = 0;                                         /* 止めてから張り直す */
    for (uint32_t i = 0; i < g_words; i++) g_ring[i] = 0;
    uint32_t start = ((uint32_t)g_ring - 0x20000000u) >> 2;
    AUD_PSTA = start;
    AUD_PEND = start + g_words;
    g_lead = rate * g_lead_ms / 2000u;
    if (g_lead < 4u) g_lead = 4u;
    if (g_lead > g_words / 2u) g_lead = g_words / 2u;
    g_wpos = g_lead;
    AUD_PCTL = 0x1u | 0x2u | (rate >= 16000u ? 0x4u : 0u) | 0x8u;   /* 再生・ループ・レート・16bit */
    g_rate = rate;
}

void htrk_out_pcm_rate(uint32_t rate)
{
    if (!g_ring) return;
    g_wanted = 1;
    if (g_released || rate == g_rate) return;
    ring_setup(rate);
}

void htrk_hw_pcm_release(void)
{
    g_released = 1;
    g_rate = 0;                                           /* 以後書かない。PCM プレイヤ (AUD_PCTL) には触らない */
}

void htrk_hw_pcm_reclaim(void)
{
    if (!g_ring) return;
    g_released = 0;
    if (!g_wanted) return;                                /* 一度も張っていない (VGM だけ使うなど): PCM プレイヤに触らない */
    ring_setup(htrk_pcm_rate());                          /* 輪を 0 で埋めて張り直す。鳴っている声はそのまま続く */
}

void htrk_out_pcm_ms(void)
{
    int16_t buf[64];
    if (!g_ring || !g_rate) return;
    uint32_t play = AUD_PPOS & 0x07FFFFFFu;
    if (play >= g_words) play = 0;
    uint32_t ahead = (g_wpos + g_words - play) % g_words;
    if (ahead > g_words / 2u) {                           /* 追い越された: 再生位置の少し先からやり直す */
        g_under++;
        g_wpos = (play + 2u) % g_words;
        ahead = 2u;
    }
    if (ahead >= g_lead) return;
    uint32_t need = g_lead - ahead;                       /* 語 */
    while (need) {
        uint32_t w = need > 32u ? 32u : need;
        htrk_pcm_mix(buf, (int)(w * 2u));
        for (uint32_t i = 0; i < w; i++) {
            g_ring[g_wpos] = ((uint32_t)(uint16_t)buf[i * 2] << 16) | (uint16_t)buf[i * 2 + 1];
            if (++g_wpos >= g_words) g_wpos = 0;
        }
        need -= w;
    }
}
