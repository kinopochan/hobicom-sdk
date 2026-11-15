#ifndef TEXTCON_H
#define TEXTCON_H

/* textcon.h -- 仮想テキスト VRAM (lib/font.c の上に組んだ見本)。設計: docs/text-draw.md §6 の手順 4
 *
 * 升目の並び (大きさは自由) に文字を書き、それを好きな面の好きな場所へ写す。
 *   * 升目は半角 1 字の幅。全角の字は升目 2 つ (右半分は CON_CONT)
 *   * con_putc / con_puts は改行 (\n) と右端の折り返し、下まで来たら 1 行スクロール
 *   * con_draw で、升目のどこからどこまでを、どの面のどこに写すか
 *   * con_bind + con_flush で、書き換わった行だけを描き直す
 *   * 各行はその行のピッチの帯の中だけに描く (隣の行を壊さないように。はみ出すぶんは切れる)
 *   * 背景なし (FONT_NOBG) は使わない (描き直しで前の字が残る)。テキストの面なら背景 0 が透明
 *
 * SDK の本体ではない。写して、自分のプログラムに合わせて直して使う。 */

#include <stdint.h>
#include "lib/font.h"

#define CON_CONT     0xFFFFFFFEu   /* 全角の字の右半分 (左の升目の続き) */
#define CON_MAXROWS  64

typedef struct {
    uint32_t cp;          /* 文字の番号 (0 は空白) */
    uint32_t fg, bg;      /* 色 (描く面の種類の値。16 色の番号 / RGB565 / パレットの番号) */
} ConCell;

typedef struct {
    const Font *font;
    ConCell *cell;        /* cols * rows (使う人が用意する) */
    int cols, rows;
    int cellw;            /* 升目の幅 (半角 1 字) */
    int cx, cy;           /* カーソル */
    uint32_t fg, bg;      /* これから書く字の色 */
    uint8_t dirty[CON_MAXROWS];
    /* con_bind で決める、con_flush の描く先 */
    FontSurf surf;
    int vx, vy, pitch;
} Con;

void con_init  (Con *c, const Font *f, ConCell *cells, int cols, int rows);
void con_color (Con *c, uint32_t fg, uint32_t bg);
void con_locate(Con *c, int x, int y);
void con_clear (Con *c);
void con_putc  (Con *c, uint32_t cp);
void con_puts  (Con *c, const char *utf8);

/* 升目 (sc, sr) から ncols x nrows を、面 s の (x, y) に、行の間隔 pitch で写す */
void con_draw  (const Con *c, const FontSurf *s, int x, int y, int pitch,
                int sc, int sr, int ncols, int nrows);

/* con_flush の描く先 (升目全体を、面 s の (x, y) に、行の間隔 pitch で) */
void con_bind  (Con *c, const FontSurf *s, int x, int y, int pitch);
void con_flush (Con *c);       /* 書き換わった行だけ描き直す */

#endif
