/* tga.h -- TGA (16bpp ARGB1555、type 2 生 / type 10 RLE) の読み込み。ほびこんの標準の画像形式。
 *
 * 出力は RGB565 の uint16_t。SH2 ではビッグエンディアンのまま、DDR3 のフレームバッファや
 * .B16 / .SP と同じ並びになる。PC ではホストの並び。ハードに触らないので PC 版でも同じソースを使える。
 *
 * ほびこん同士のやり取り (BASIC の GSAVE / GLOAD、jintori の imgconv.html) は記述子 0x21
 * (左上が原点、α 1 ビット) を書く。世間のツールで作ったファイルのために、次も扱う:
 *   - ID 欄 (src[0] バイト) とカラーマップ (src[1] = 1 のとき) を飛ばす
 *   - 原点が左下 (記述子 bit5 = 0) なら上下を入れ替えて、左上から並べる
 *   - α のビット数が 0 (記述子 [3:0] = 0) なら最上位ビットを見ずに全部不透明
 *   - RLE のパケットが行をまたいでもよい
 *
 * 透過 (α = 0) の画素は呼び出し側が渡す keycol に置き換える。
 * ARGB1555 → RGB565 で緑は 5 ビットを 1 ビット左へ (最下位は 0)。
 * 8bpp (カラーマップ) / 24 / 32bpp は未対応 (使い手が出たら足す)。
 *
 * 元は jintori の src/tga.c (c0f7227) と betty の hal_hobicom.c の tga_decode_body。
 */
#ifndef HOBICOM_TGA_H
#define HOBICOM_TGA_H
#include <stdint.h>

/* ヘッダを検証して幅・高さを取り出す。16bpp・type 2 / 10 だけ受け付ける。成功で 1、それ以外は 0。 */
int tga_info(const uint8_t *src, long srclen, int *w, int *h);

/* src (TGA ファイル全体、ヘッダ込み) を dst へ RGB565 で書く。
 * dst の 1 行は stride 画素 (stride >= 幅。画像の幅ちょうどなら幅を渡す)、高さ分の行を書く。
 * 成功で 1、壊れている・短いときは 0 (途中まで書かれていることがある)。 */
int tga_decode(const uint8_t *src, long srclen, uint16_t *dst, int stride, uint16_t keycol);

/* path の拡張子が .TGA (大文字小文字を問わない) か。TGA には先頭の印が無いので、見分けは拡張子で。 */
int tga_has_ext(const char *path);

#endif
