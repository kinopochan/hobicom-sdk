/* inflate.h -- gzip（deflate、RFC 1951 / 1952）の展開。VGZ（gzip 圧縮の VGM）、.HBT の gzip など。
 *
 * 出力は連続したバッファに一括で書く（履歴用のリングバッファは持たず、出力済みの領域を
 * そのまま参照する）。malloc も、書き換える大域変数も使わない（借りた CPU で同時に呼べる）。
 * CRC32 は検査しない（末尾の ISIZE と展開後のバイト数が合うかだけ見る）。
 *
 * 速さ優先の作り（zlib の inflate_fast と同じ考え方。ukagaka の src/nar/inflate.c から）:
 * ハフマン符号は先頭 9 ビットの表で一度に引き、それより長い符号だけ 1 ビットずつ比べる。
 * ビットは 32 ビットの入れ物に 1 バイトずつ貯める。PC で前の 1 ビットずつ辿る版の 2〜5 倍速い。
 *
 * スタック: ハフマン表（約 6KB）の置き場で 2 つの呼び方がある。
 *   gzip_decode      -- 表をスタックに置く。スタックを約 7KB 使う。CPU0（メインのスタック）向け
 *   gzip_decode_work -- 表を呼ぶ側の InflateWork に置く。スタックは 1KB 未満。
 *                       CPU1 以降（スタックは CPU 専用メモリの 4KB）から呼ぶときはこちら
 */
#ifndef INFLATE_H
#define INFLATE_H

#include <stdint.h>

/* ハフマン表の置き場（中身は inflate.c だけが知る）。大域変数や DDR 上に置いて渡す。
 * 同時に展開するなら 1 つずつ別の物を使うこと。 */
typedef struct { uint32_t w[1515]; } InflateWork;   /* 6060 バイト */

/* src の先頭が gzip（1F 8B 08）かどうか。 */
int  gzip_is(const unsigned char *src, long src_len);

/* gzip の src(長さ src_len) を dst(容量 dst_max) へ展開。展開バイト数 / -1(壊れている・容量不足)。
 * 容量の判定は末尾の ISIZE で展開前に行う。表はスタックに置く（スタック約 7KB）。 */
long gzip_decode(const unsigned char *src, long src_len,
                 unsigned char *dst, long dst_max);

/* gzip_decode と同じ。表は work に置く（スタックは 1KB 未満）。 */
long gzip_decode_work(const unsigned char *src, long src_len,
                      unsigned char *dst, long dst_max, InflateWork *work);

#endif /* INFLATE_H */
