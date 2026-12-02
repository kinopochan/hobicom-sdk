/* kbd.h -- キー入力の共通部品 (kbd.c)
 *
 * IOCS のキー (GETKEYEV、古い ROM なら GETKEY) を読み、文字 (ほびこんコード) にする。
 *   * 英語配列。Shift・CapsLock・Ctrl・Alt を見る
 *   * F12 でかな (英 → カナ → かな)、F11 でローマ字入力 ⇔ かな直接入力 (JIS かな配列)
 *   * キーリピート (押しっぱなしで同じキーをくり返す)。既定は 400ms のあと 40ms ごと
 *   * 文字にならないキー (矢印など) は KEY_* (0x100 以上) で返す
 *
 * hobicom-os/kbd_artix.c → hobicom-lisp/src/hw/kbd.c の形を引きついで、共通にしたもの。
 * 使う側は lib/kbd.c と lib/input_romaji.c をリンクする。
 */
#ifndef KBD_H
#define KBD_H

/* 文字にならないキー */
#define KEY_LEFT    0x100
#define KEY_RIGHT   0x101
#define KEY_UP      0x102
#define KEY_DOWN    0x103
#define KEY_HOME    0x104
#define KEY_END     0x105
#define KEY_DELETE  0x106
#define KEY_PGUP    0x107
#define KEY_PGDN    0x108
#define KEY_INSERT  0x109
#define KEY_F1      0x111       /* F1..F10 = 0x111..0x11A (F11/F12 はかな・ローマ字の切り替えに使う) */

#define KBD_KANA_OFF   0
#define KBD_KANA_KATA  1
#define KBD_KANA_HIRA  2

/* 押されたキーを 1 つ。無ければ 0 (待たない)。
 * 文字はほびこんコード。Enter は '\n'、BS は '\b'、Tab は '\t'、ESC は 0x1B、Ctrl+A..Z は 1..26。
 * ローマ字入力で 1 回のキーから 2〜3 バイト出るときは、続けて呼ぶと順に返る */
int kbd_poll(void);

/* キーリピート。delay_ms 押してから最初のくり返しまで、interval_ms くり返しの間。
 * delay_ms = 0 でリピートを止める (ゲームなど、押しっぱなしを自分で見るとき) */
void kbd_set_repeat(unsigned delay_ms, unsigned interval_ms);

int kbd_kana_mode(void);        /* KBD_KANA_* */
int kbd_romaji_mode(void);      /* 1 = ローマ字入力 */
int kbd_caps_lock(void);
const char *kbd_romaji_pending(void);   /* 未確定のローマ字 (状態の表示用) */

/* かなの状態を変える (アプリの設定から戻すときなど) */
void kbd_set_kana(int kana_mode, int romaji_mode);

#endif
