/* lze.h -- LZE 展開（88image (別リポジトリ) の lze.py decode() の C 移植）
 *
 * Original LZE: Copyright (C)1995,2008 GORRY. https://gorry.haun.org/pw/?lze
 * C#/Z80 port: Kei Moroboshi (@kmoroboshi). https://kmoroboshi.web.fc2.com/software/LZE/index.html
 * (Python実装 88image の lze.py は、そのZ80版をもとにAI(Claude)が書いた補助ツール。ここはその decode() のC移植)
 * どちらのページにも「一切の制限なく使用・改造・配布等を行うことができます」とある(2026-09-21確認)。
 * 出どころとライセンスの記録はリポジトリの NOTICE.md。
 *
 * 入力 src は「4バイトの元サイズ(BE) ＋ LZE ビットストリーム」。
 * 辞書は 16KB のリングバッファ（スタックに置く）。動的確保なし。
 */
#ifndef LZE_H
#define LZE_H

/* src(長さ src_len) を dst(容量 dst_max) へ展開。展開バイト数 / -1(エラー・容量不足)。 */
long lze_decode(const unsigned char *src, long src_len,
                unsigned char *dst, long dst_max);

/* src の先頭が LZE ラッパ magic "LZE\x1a" かどうか（Betty のアセット判定用）。 */
int  lze_is_wrapped(const unsigned char *src, long src_len);

#define LZE_MAGIC_LEN 4   /* "LZE\x1a" */

#endif /* LZE_H */
