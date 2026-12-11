# 第三者の成果物について

この SDK が含む、または依存している外部の成果物の出どころとライセンスの記録。

## LZE (圧縮形式、`lib/lze.c` / `lib/lze.h`)

- 元: **GORRY** 氏の LZE (初版 2008-02-28)、<https://gorry.haun.org/pw/?lze>
  - ページの記述: 「このプログラムおよびソースコードは、一切の制限なく使用・改造・配布等を行うことができます」
- 移植: **Kei Moroboshi (諸星圭)** 氏の C# / Z80 版など、<https://kmoroboshi.web.fc2.com/software/LZE/index.html>
  - ページの記述: 「これらのルーチンは 一切の制限なく使用・改造・配布等を 行うことができます。」
- `lib/lze.c` は、上の Z80 版をもとにした Python 実装 (88image の `lze.py`、別リポジトリ) の `decode()` の C 移植。
  jintori の `src/lze.c` から中身を変えずに移した (2026-10-18)

## gzip の展開 (`lib/inflate.c` / `lib/inflate.h`)

- 自前の実装。2026-12-12 から hobicom-os-ukagaka の `src/nar/inflate.c` (`a08f83a` / `f0502a2`) を元にした物
  (zlib の inflate_fast と同じ「先頭 9 ビットの表で引く」考え方で書いたもので、zlib のコードは含まない)。
  それまでは betty `9ceabe3` (2026-10-18) の、puff.c (Mark Adler) と同じ方式の自前の実装だった。
- 形式は RFC 1951 (deflate) / RFC 1952 (gzip)

## FatFs (`firmware/fatfs/`)

- 元: **ChaN** 氏の FatFs、<http://elm-chan.org/fsw/ff/>
- ライセンス: FatFs License (1 条項 BSD 相当)。全文は `firmware/fatfs/LICENSE.txt`
  - **ソースを再配布するときは、各ファイル先頭の著作権表示と条件を残すこと。**
    バイナリ (ROM など) で配るときは表示不要
- このディレクトリは SDK 本体の 0BSD の対象外

## 美咲フォント (`fonts/misaki_gothic.bdf`)

- 元: **門真なむ (Num Kadoma)** 氏の美咲フォント (2021-05-05 版)、<http://littlelimit.net/> (`fonts/misaki.txt:258`)
- ライセンス: 改変の有無・商用を問わず自由に利用・複製・再配布できる。無保証。全文は `fonts/misaki.txt`

## M+ BITMAP FONTS (`fonts/mplus_j10r*.bdf`)

- 元: **COZ** 氏の M+ BITMAP FONTS (Copyright 2002-2005)
- ライセンス: 改変の有無・商用を問わず自由に利用・複製・再配布できる。無保証。
  全文は `fonts/mplus_LICENSE_J` (文字コードは EUC-JP)

## フォントから作ったデータ

`tools/bdf2hfnt.py` で上の 2 つのフォントから作ったフォントデータは、それぞれのフォントの
ライセンス (いずれも無条件で再配布可) に従う。

## リンクされるもの (同梱はしていない)

- **libgcc** (`build.sh` が `-lgcc` でリンク): GCC Runtime Library Exception により、
  ビルドした `.SYS` / ROM の配布に条件は付かない
