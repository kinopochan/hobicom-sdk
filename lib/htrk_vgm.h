/* htrk_vgm.h -- 曲を VGM (YM2413 + SN76489、44.1kHz) にする。SPDX-License-Identifier: 0BSD
 *
 * 再生ルーチンを時間を進めずに回し (htrk_capture)、書いたレジスタを VGM のコマンドにする。
 * ハードに依存しない (PC でも同じソース)。
 *
 * PCM のトラック: HTRK_VGM_PCM を付けると、PC1-8 を 1 本に混ぜた波形 (8bit unsigned、曲の PCM のレート) を
 * YM2612 の DAC のデータとして入れ、DAC ストリーム制御 (0x90-0x93) で鳴らす (VGM 1.60)。
 * **大きい** (16kHz で 1 秒 16KB)。ゲームには勧めない。トラッカーの曲をそのまま鳴らすため。
 * 付けなければ OPLL + PSG だけ (PCM は落ちる)。形は docs/htrk.md「VGM にする」。
 *
 * 曲は 1 周 (順番の終わりで頭へ戻る・Bxx で前へ飛ぶ、のどちらか) まで書き、戻った先をループ点にする。
 * 書いている間、実機の音は止まる (呼ぶ前に鳴っていた曲も止まる)。
 */
#ifndef HTRK_VGM_H
#define HTRK_VGM_H

#include "htrk.h"

typedef struct {
    uint32_t bytes;          /* ファイルの大きさ */
    uint32_t samples;        /* 全体の長さ (44.1kHz のサンプル) */
    uint32_t loop_samples;   /* ループする部分の長さ (0 = ループしない: max_sec で打ち切った) */
    uint32_t opll_writes, psg_writes;
    uint32_t pcm_bytes;      /* PCM のデータの大きさ (0 = 入れていない) */
} HtrkVgmInfo;

#define HTRK_VGM_PCM 0x01u   /* PCM のトラックを YM2612 DAC のストリームで入れる (PC トラックがある曲のとき) */

/* s を out (cap バイト) へ。max_sec 秒で打ち切る (1 周しない曲のため)。
 * 戻りはバイト数、入りきらなければ 0。info は 0 でもよい。GD3 タグに曲名を入れる */
uint32_t htrk_vgm(const HtrkSong *s, uint8_t *out, uint32_t cap, uint32_t max_sec, unsigned flags, HtrkVgmInfo *info);

#endif
