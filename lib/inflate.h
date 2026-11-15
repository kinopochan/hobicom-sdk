/* inflate.h -- gzip（deflate、RFC 1951 / 1952）の展開。VGZ（gzip 圧縮の VGM）用。
 *
 * 出力は連続したバッファに一括で書く（履歴用のリングバッファは持たず、出力済みの領域を
 * そのまま参照する）。動的確保なし。ハフマン表はスタックに置く（約 1.5KB）。
 * 速さより小ささ優先の素直な実装（1 ビットずつ符号を辿る、zlib の puff.c と同じ方式）。
 * CRC32 は検査しない（末尾の ISIZE と展開後のバイト数が合うかだけ見る）。
 */
#ifndef INFLATE_H
#define INFLATE_H

/* src の先頭が gzip（1F 8B 08）かどうか。 */
int  gzip_is(const unsigned char *src, long src_len);

/* gzip の src(長さ src_len) を dst(容量 dst_max) へ展開。展開バイト数 / -1(壊れている・容量不足)。
 * 容量の判定は末尾の ISIZE で展開前に行う。 */
long gzip_decode(const unsigned char *src, long src_len,
                 unsigned char *dst, long dst_max);

#endif /* INFLATE_H */
