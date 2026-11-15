#ifndef HOBICOM_FONT_H
#define HOBICOM_FONT_H

/* font.h -- 文字をソフトで描く。設計: docs/text-draw.md
 *
 * フォント (HFNT、tools/bdf2hfnt.py で BDF から作る) を読み、UTF-8 の文字列を
 * テキストの面 (1bpp / 16 色) か 16bpp / 8bpp のグラフィックに、ピクセル単位の位置で描く。
 * 折り返しと改行は扱わない (font_fit で 1 行ぶんを切り出して font_putsn で描く)。
 *
 * テキストの面へ 16 色で描くときは、使う人が先にテキストの CTRL (0x0B00_0000) の
 * [1] (文字の面、ascii_en) と [0] (overlay) を 0 にしておく。SDK は確かめられない (CTRL は読み戻せない)。 */

#include <stdint.h>

typedef struct {
    uint8_t  height;      /* 字の高さ (全部同じ) */
    uint8_t  rowbytes;    /* 1 行のバイト数 (1-4)。1 字 = height * rowbytes バイト */
    uint8_t  maxw;        /* 一番広い字の幅 (無い字の空白の幅) */
    uint32_t count;       /* 字の数 */
    const uint8_t *code;  /* Unicode の番号の表 (u32 BE、小さい順) */
    const uint8_t *wid;   /* 字ごとの幅 (次の x までの量) */
    const uint8_t *bits;  /* ドット。i 番目の字は bits + i * height * rowbytes */
} Font;

#define FONT_TX1   0      /* テキストの面・1bpp (1 面だけ) */
#define FONT_TX16  1      /* テキストの面・16 色 (4 面) */
#define FONT_G16   2      /* 16bpp のグラフィック (RGB565) */
#define FONT_G8    3      /* 8bpp のグラフィック (パレットの番号) */

typedef struct {
    uint8_t  kind;        /* FONT_TX1 / FONT_TX16 / FONT_G16 / FONT_G8 */
    uint8_t  plane;       /* FONT_TX1 のときの面 (0-3) */
    uint16_t w, h;        /* はみ出しを切る範囲 (ピクセル) */
    uint32_t base;        /* 先頭番地 (テキストの面は面 0 の先頭) */
    uint32_t stride;      /* 1 ラインのバイト数 */
} FontSurf;

#define FONT_NOBG 0xFFFFFFFFu   /* 背景を塗らない (透かす) */

/* フォント。成功で 0 以上 (font_load は読んだバイト数)、失敗で -1 */
int  font_load (Font *f, const char *path, uint32_t dst, uint32_t cap);   /* SD から dst へ読む */
int  font_open (Font *f, const void *mem, uint32_t len);                  /* メモリにあるものを使う */

/* 描く先 */
void font_surf_tx1 (FontSurf *s, int plane);
void font_surf_tx16(FontSurf *s);
void font_surf_g16 (FontSurf *s, uint32_t base, int stride, int w, int h);
void font_surf_g8  (FontSurf *s, uint32_t base, int stride, int w, int h);

/* 描く。戻り値は次の x */
int  font_putc (const Font *f, const FontSurf *s, int x, int y, uint32_t cp,      uint32_t fg, uint32_t bg);
int  font_puts (const Font *f, const FontSurf *s, int x, int y, const char *utf8, uint32_t fg, uint32_t bg);
int  font_putsn(const Font *f, const FontSurf *s, int x, int y, const char *utf8, int n,
                uint32_t fg, uint32_t bg);              /* 先頭 n バイトだけ */

/* 測る */
int  font_width(const Font *f, const char *utf8);       /* 描かずに幅だけ */
int  font_fit  (const Font *f, const char *utf8, int maxw); /* maxw に収まる先頭のバイト数 (字の途中で切らない) */

#endif
