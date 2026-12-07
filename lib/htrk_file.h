/* htrk_file.h -- 曲ファイル .HBT の読み書き (メモリ上で。ファイルの読み書きは呼び出し側)。
 * SPDX-License-Identifier: 0BSD
 *
 * 形式は docs/htrk.md「ファイル .HBT」。ハードに依存しない (PC でも同じソース)。
 */
#ifndef HTRK_FILE_H
#define HTRK_FILE_H

#include "htrk.h"

#define HTRK_FILE_VERSION 2      /* 2: サンプルが付いた (1 も読める) */

#define HTRK_E_MAGIC   -1     /* .HBT でない */
#define HTRK_E_VERSION -2     /* 新しすぎる版 */
#define HTRK_E_FORMAT  -3     /* 壊れている・途中で切れている */
#define HTRK_E_SPACE   -4     /* 受け取る場所が足りない */

/* 曲をバイト列にする。out = NULL なら大きさだけ数える。戻りはバイト数、cap が足りなければ 0。 */
uint32_t htrk_save_mem(const HtrkSong *s, uint8_t *out, uint32_t cap);

/* 読んだ曲を置く場所 (呼び出し側が用意する) */
typedef struct {
    HtrkCell *pat;          /* パターン。pat_cells マス分 */
    uint32_t  pat_cells;
    HtrkIns  *ins;          /* 楽器。ins_max 個分 */
    uint16_t  ins_max;
    uint8_t  *order;        /* 順番。256 バイト */
    HtrkSample *smp;        /* サンプル。smp_max 個分 (0 ならサンプルを受け取らない) */
    uint16_t  smp_max;
    int8_t   *smpdata;      /* サンプルの中身を詰めて置く場所。smpdata_cap バイト */
    uint32_t  smpdata_cap;
} HtrkLoadBuf;

/* バイト列から曲を作る。先に全体を検査してから書くので、失敗したら s と置き場は元のまま。
 * 成功 0 / HTRK_E_*。s->pat / s->ins / s->order / s->smp は置き場を指す (サンプルの data は smpdata の中)。 */
int htrk_load_mem(HtrkSong *s, const uint8_t *buf, uint32_t len, const HtrkLoadBuf *b);

#endif
