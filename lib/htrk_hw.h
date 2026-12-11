/* htrk_hw.h -- 実機の PCM の設定 (htrk_hw.c)。SPDX-License-Identifier: 0BSD */
#ifndef HTRK_HW_H
#define HTRK_HW_H

#include <stdint.h>

#define HTRK_HW_LEAD_MS 16     /* 既定: 再生位置の 16ms 先まで書いておく (PCM は OPLL / PSG よりこれだけ遅れる) */

/* PCM の輪のバッファ。addr は DDR3 (16 バイト境界)、words 語 (= 2 × words サンプル)。
 * 例: 1024 語 = 2048 サンプル = 16kHz で 128ms。htrk_play / htrk_attach より前に呼ぶ */
void     htrk_hw_pcm_init(uint32_t addr, uint32_t words);
void     htrk_hw_pcm_lead(uint32_t ms);
/* PCM プレイヤを手放す / 取り戻す。ほかの物 (lib/vgm.c の PCM 入りの VGM、自分の効果音など) に PCM プレイヤを
 * 使わせる前に release、使い終わったら reclaim。release の間も PC トラックは進む (聞こえないだけ)。
 * release を呼ばずに使われた (AUD_PCTL / PSTA を書かれた) ときも、reclaim で張り直せば戻る。
 * まだ輪を張っていなければ (曲も効果音も鳴らしていない。release の間に張ろうとしたのは張ったうちに数える)
 * reclaim は PCM プレイヤに触らない */
void     htrk_hw_pcm_release(void);
void     htrk_hw_pcm_reclaim(void);
uint32_t htrk_hw_pcm_underruns(void);

#endif
