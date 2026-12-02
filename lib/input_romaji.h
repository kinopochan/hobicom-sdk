/* input_romaji.h — ローマ字入力 → ほびこん仮名コード変換
 *
 * ローマ字モード ON 時に handle_key が rom_input を呼ぶ。 ステートマシンで
 * 1〜4 文字のローマ字を受けて、 確定したほびこんバイト (1〜2 byte) を返す。
 * 大文字 (Shift+ABC) は バッファリセット + 半角 passthrough、 句読点
 * (`,/./-`) は 「、 / 。 / ー」 に自動変換。
 *
 * 設計詳細は [[project_romaji_input_idea]] 参照。 */

/* SDK へは hobicom_basic/src から写した (2026-12-02、ほびこん Pascal 経由)。足したのは rom_pending だけ。
 * 単独でも使えるが、ふつうは lib/kbd.c (キー入力の共通部品) から使う */

#ifndef HOBICOM_INPUT_ROMAJI_H
#define HOBICOM_INPUT_ROMAJI_H

#include <stdint.h>

/* バッファをクリア (モード切替時や明示リセット時に呼ぶ)。 */
void rom_reset(void);

/* 1 ASCII 文字 c を取り、 確定したほびこん仮名 byte 列を out に書く。
 *   戻り値 = 確定 byte 数 (0=待機、 1=単純文字、 2=濁/拗音、 3=ヴ系 ヴァ/ヴィ/ヴェ/ヴォ)
 *   is_kata = 1 でカタカナ、 0 でひらがな出力
 *   out は最低 3 byte 確保すること。 */
int  rom_input(unsigned char c, int is_kata, unsigned char *out);

/* Backspace 処理。
 *   戻り値 1 = 未確定バッファから 1 文字消した (画面 echo は変えない)、
 *   戻り値 0 = バッファ空、 呼出側で確定済仮名 1 つ画面消去せよ */
int  rom_backspace(void);

/* 未確定のローマ字 (NUL 終端) */
const char *rom_pending(void);

#endif
