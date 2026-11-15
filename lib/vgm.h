/* vgm.h -- 協調ポンプ型 VGM プレイヤー（OPLL/YM2413 + PSG/SN76489）。実機用、直叩き。
 *
 * **メモリ上の生の VGM だけを扱う。** ファイルを読む・LZE / gzip を展開するのは外
 * (vgm_load()、または lze.h / inflate.h を自分で)。
 *
 * 使い方: vgm_start_mem() で始め、1ms 割り込みのハンドラか待ちループから vgm_pump() を回す。
 * 終端ではループ点へ戻り続ける (ループ点が無ければ頭へ)。
 *
 * 元は betty の src/vgm.c (hobicom-os の vgmplay.c のポンプ型への作り替え、実機で鳴っている)。
 * コマンドの解釈・時間の進め方・シャドウは betty 版と同じ。ファイル読み・展開・HAL を外した。
 */
#ifndef HOBICOM_VGM_H
#define HOBICOM_VGM_H

#include <stdint.h>

/* メモリ上の生の VGM (buf、len バイト) を先頭から再生開始。成功 1 / 失敗 0
 * (VGM でない・YM2413 も SN76489 も使っていない等)。**buf はコピーしない。** 再生中は
 * 書き換えず、置いたままにすること。 */
int  vgm_start_mem(const uint8_t *buf, uint32_t len);

/* 経過時間ぶんコマンドを進める。再生中でなければ即 return。待ちループから頻繁に呼ぶ。 */
void vgm_pump(void);

/* タイミング基準を「いま」に張り直す。長いブロッキング処理（大きい画像の SD 読み等、
 * その間 vgm_pump を呼べない）の直後に呼ぶ。曲は少し飛ぶが早送りにはならない。 */
void vgm_resync(void);

/* 停止＋全チャンネル消音。 */
void vgm_stop(void);

/* --- 表示用（FMDSP 風ビジュアライザ等）---
 * 音源レジスタは書き込み専用なので、vgm.c が書いた値をシャドウとして残す。
 * 1ms 割込み側（vgm_pump）が更新するので、読む側は 1 フレームぶんの食い違いを許すこと。 */
typedef struct {
    uint8_t  opll[0x40];      /* OPLL レジスタ像（書いた値そのまま）*/
    uint8_t  opll_kon[9];     /* 0x20+ch の KEY 0→1 回数（折り返しあり）。短いノートの取りこぼし防止 */
    uint8_t  rhy_kon[5];      /* 0x0E のリズム KEY 0→1 回数: [0]BD [1]SD [2]TOM [3]CYM [4]HH */
    uint16_t psg_tone[3];     /* PSG トーン周期（10bit）*/
    uint8_t  psg_noise;       /* PSG ノイズ制御（3bit）*/
    uint8_t  psg_att[4];      /* PSG 減衰（0=最大音量、15=無音）*/
} VgmShadow;

typedef struct {
    uint32_t total_samples;   /* ヘッダの総サンプル数（44.1kHz）*/
    uint32_t loop_samples;    /* ループ部のサンプル数（0 = ループ点なし）*/
    uint32_t played_samples;  /* 曲頭からの位置（ループで loop 開始位置へ戻る）*/
    uint32_t loops;           /* 終端に達した回数 */
    int      active;
} VgmStatus;

const volatile VgmShadow *vgm_shadow(void);
void vgm_status(VgmStatus *out);
/* 再生中の VGM 本体（GD3 タグを読む用）。再生中でなければ NULL。 */
const uint8_t *vgm_data(uint32_t *len);

/* --- おまけ: ファイルを読んで、必要なら展開して、生の VGM を返す (vgm_file.c) ---
 * path を work (workcap バイト) へ読み、先頭の印で "LZE\x1a" (.VGL) か gzip (.VGZ) なら dst
 * (dstcap バイト) へ展開する。戻りは生の VGM の先頭 (生なら work、展開したなら dst)、*len にバイト数。
 * 読めない・壊れている・入りきらないときは NULL。iocs_fs_read / lib/lze.c / lib/inflate.c を使う。 */
const uint8_t *vgm_load(const char *path, uint8_t *work, long workcap,
                        uint8_t *dst, long dstcap, uint32_t *len);

#endif /* HOBICOM_VGM_H */
