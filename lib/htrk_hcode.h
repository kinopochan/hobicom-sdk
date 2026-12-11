/* htrk_hcode.h -- 曲名などのほびこんコード ⇄ Unicode (UTF-8 / UTF-16)。SPDX-License-Identifier: 0BSD
 *
 * .HBT の曲名・サンプル名はほびこんコード (1 字 1 バイト: ASCII・ひらがな・半角カナ、濁点は後ろに付ける 1 字)。
 * 決まりは docs/htrk.md「文字」。表は tools/mkhcode.py が hobiconv.py から作る (htrk_hcode_tab.h)。
 * ハードに依存しない (実機の VGM の GD3、PC の道具、ブラウザ版で同じ物を使う)。
 */
#ifndef HTRK_HCODE_H
#define HTRK_HCODE_H

#include <stdint.h>

/* そのバイトが字か (0x20-0x7E と、ほびこんコードで決まっている 0x80-0xFD のうち字のある所) */
int htrk_hc_valid(uint8_t c);

/* ほびこんコード (n バイトか NUL まで) → UTF-16 / UTF-8。濁点・半濁点は前の字とまとめる (か゛ → が)。
 * まとまらない ゛ ゜ はそのまま (U+309B / U+309C)。未定義のバイトは '?'。
 * 戻りは書いた数 (UTF-16 は字、UTF-8 はバイト)。cap に収まる所まで書き、UTF-8 は NUL で終える (cap >= 1 のとき) */
int htrk_hc_to_utf16(const char *s, int n, uint16_t *out, int cap);
int htrk_hc_to_utf8(const char *s, int n, char *out, int cap);

/* UTF-8 (NUL まで) → ほびこんコード。濁点付きの字は分ける (が → か゛)。全角英数・全角記号・半角カナも読む。
 * 書けない字は '?' にして *lost を数える (lost は NULL でよい)。cap - 1 バイトまで書いて NUL で終える。
 * 字の途中で切らない (濁点付きが入りきらなければ書かない)。戻りは書いたバイト数 */
int htrk_hc_from_utf8(const char *u, char *out, int cap, int *lost);

#endif
