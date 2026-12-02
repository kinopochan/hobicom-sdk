/* kbd.c -- キー入力の共通部品 (説明は kbd.h)
 *
 * かな直接入力は JIS かな配列 (上の段は ぬふあうえおやゆよわほへー)。
 * 英語配列のキーボードに無い「ろ」は ` 、「む」は Shift+` (JIS の「む」のキー 0x32 も使える)。
 * Shift で小さいかなと 、。・「」。Alt+イ/エ で ヰ/ヱ (ひらがなでは ゐ/ゑ)。
 * ローマ字入力では Shift+英字は英字のまま。Alt+, . - で 、。ー。
 */
#include <stdint.h>
#include "iocs.h"
#include "kbd.h"
#include "input_romaji.h"

#define KC_ENTER      0x28u
#define KC_ESC        0x29u
#define KC_BACKSPACE  0x2Au
#define KC_CAPSLOCK   0x39u
#define KC_F1         0x3Au
#define KC_F10        0x43u
#define KC_F11        0x44u
#define KC_F12        0x45u
#define KC_INSERT     0x49u
#define KC_HOME       0x4Au
#define KC_PGUP       0x4Bu
#define KC_DELETE     0x4Cu
#define KC_END        0x4Du
#define KC_PGDN       0x4Eu
#define KC_RIGHT      0x4Fu
#define KC_LEFT       0x50u
#define KC_DOWN       0x51u
#define KC_UP         0x52u
#define KC_MAX        0x68u

#define MOD_CTRL   0x11u
#define MOD_SHIFT  0x22u
#define MOD_ALT    0x44u

static const uint8_t hid2asc[KC_MAX] = {
/*00*/ 0,0,0,0,'a','b','c','d',
/*08*/ 'e','f','g','h','i','j','k','l',
/*10*/ 'm','n','o','p','q','r','s','t',
/*18*/ 'u','v','w','x','y','z','1','2',
/*20*/ '3','4','5','6','7','8','9','0',
/*28*/ '\n', 0x1B, '\b','\t',' ','-','=','[',
/*30*/ ']','\\', '#', ';','\'','`',',','.',
/*38*/ '/',
};

static const uint8_t hid2shift[KC_MAX] = {
/*00*/ 0,0,0,0,'A','B','C','D',
/*08*/ 'E','F','G','H','I','J','K','L',
/*10*/ 'M','N','O','P','Q','R','S','T',
/*18*/ 'U','V','W','X','Y','Z','!','@',
/*20*/ '#','$','%','^','&','*','(',')',
/*28*/ '\n', 0x1B, '\b','\t',' ','_','+','{',
/*30*/ '}','|', '~', ':','"','~','<','>',
/*38*/ '?',
};

/* HID → カタカナ (JIS かな配列)。0 = かなが無いキー (英字の表を使う) */
static const uint8_t hid2kata[KC_MAX] = {
/*00*/ 0,0,0,0,
/*04 A*/ 0xC1u, 0xBAu, 0xBFu, 0xBCu, 0xB2u, 0xCAu, 0xB7u, 0xB8u,   /* チコソシイハキク */
/*0C I*/ 0xC6u, 0xCFu, 0xC9u, 0xD8u, 0xD3u, 0xD0u, 0xD7u, 0xBEu,   /* ニマノリモミラセ */
/*14 Q*/ 0xC0u, 0xBDu, 0xC4u, 0xB6u, 0xC5u, 0xCBu, 0xC3u, 0xBBu,   /* タストカナヒテサ */
/*1C Y*/ 0xDDu, 0xC2u,                                             /* ンツ */
/*1E 1*/ 0xC7u, 0xCCu, 0xB1u, 0xB3u, 0xB4u, 0xB5u, 0xD4u, 0xD5u, 0xD6u, 0xDCu,   /* ヌフアウエオヤユヨワ */
/*28*/ 0, 0, 0, 0, 0, 0xCEu, 0xCDu, 0xDEu,                         /* - ホ  = ヘ  [ ゛ */
/*30*/ 0xDFu, 0xB0u, 0xD1u, 0xDAu, 0xB9u, 0xDBu, 0xC8u, 0xD9u,      /* ] ゜ \ ー # ム ; レ ' ケ ` ロ , ネ . ル */
/*38*/ 0xD2u,                                                      /* / メ */
};

/* Shift+かな: 小さいかなと記号 */
static const uint8_t hid2kata_shift[KC_MAX] = {
    [0x08] = 0xA8u,                                   /* E ィ */
    [0x1D] = 0xAFu,                                   /* Z ッ */
    [0x20] = 0xA7u, [0x21] = 0xA9u, [0x22] = 0xAAu, [0x23] = 0xABu,   /* 3 ァ 4 ゥ 5 ェ 6 ォ */
    [0x24] = 0xACu, [0x25] = 0xADu, [0x26] = 0xAEu, [0x27] = 0xA6u,   /* 7 ャ 8 ュ 9 ョ 0 ヲ */
    [0x2F] = 0xA2u, [0x30] = 0xA3u,                   /* [ 「  ] 」 */
    [0x35] = 0xD1u,                                   /* ` ム (英語配列には ム のキーが無い) */
    [0x36] = 0xA4u, [0x37] = 0xA1u, [0x38] = 0xA5u,   /* , 、 . 。 / ・ */
};

static uint8_t kata_to_hira(uint8_t k)
{
    if (k >= 0xA6u && k <= 0xAFu) return (uint8_t)(k - 0x20u);   /* ヲ-ッ */
    if (k >= 0xB1u && k <= 0xBFu) return (uint8_t)(k - 0x20u);   /* ア-ソ */
    if (k >= 0xC0u && k <= 0xDDu) return (uint8_t)(k + 0x20u);   /* タ-ン */
    return k;                                                    /* ー ゛ ゜ 記号 */
}

static int shift_held, ctrl_held, alt_held, caps_lock;
static int kana_mode;          /* KBD_KANA_* */
static int romaji_mode = 1;

static unsigned char pending_out[4];
static int pending_len, pending_pos;

static uint32_t down[4];

/* キーリピート */
static unsigned rep_delay = 400, rep_interval = 40;
static uint8_t  rep_code;      /* くり返すキー (0 = 無し) */
static uint8_t  rep_mod;
static uint32_t rep_next;      /* 次にくり返す時刻 (ms) */

static uint8_t evq_code[16], evq_brk[16], evq_mod[16];
static int evq_head, evq_tail;

static void evq_push(uint8_t code, uint8_t brk, uint8_t mod)
{
    int next = (evq_tail + 1) & 15;
    if (next == evq_head) return;
    evq_code[evq_tail] = code;
    evq_brk[evq_tail] = brk;
    evq_mod[evq_tail] = mod;
    evq_tail = next;
}

static int is_down(unsigned code) { return (down[code >> 5] >> (code & 31u)) & 1u; }

static void set_mods(uint8_t mod)
{
    shift_held = (mod & MOD_SHIFT) != 0;
    ctrl_held = (mod & MOD_CTRL) != 0;
    alt_held = (mod & MOD_ALT) != 0;
}

static int map_char(uint8_t code)
{
    uint8_t c;
    if (code >= KC_MAX) return 0;
    c = shift_held ? hid2shift[code] : hid2asc[code];
    if (c < 0x20) return c;                        /* Enter Esc BS Tab はかなでも同じ */
    if (kana_mode != KBD_KANA_OFF && !romaji_mode) {
        uint8_t k = shift_held ? hid2kata_shift[code] : 0;
        if (k == 0) k = hid2kata[code];
        if (k == 0) return c;
        if (alt_held && k == 0xB2u) k = 0x81u;     /* Alt+イ = ヰ */
        else if (alt_held && k == 0xB4u) k = 0x83u;    /* Alt+エ = ヱ */
        if (kana_mode == KBD_KANA_HIRA) k = k == 0x81u ? 0x80u : k == 0x83u ? 0x82u : kata_to_hira(k);
        return k;
    }
    if (caps_lock) {
        if (c >= 'a' && c <= 'z') c -= 32;
        else if (c >= 'A' && c <= 'Z') c += 32;
    }
    return c;
}

/* くり返してよいキーか (切り替えのキーはくり返さない) */
static int repeatable(uint8_t code)
{
    return code != KC_CAPSLOCK && code != KC_F11 && code != KC_F12 && code != KC_ESC;
}

/* 1 つのイベント。文字 (>0) か KEY_* を返す。0 は出力なし */
static int process_event(uint8_t code, uint8_t brk)
{
    int c;
    if (brk) {
        if (code == rep_code) rep_code = 0;
        return 0;
    }
    if (rep_delay && repeatable(code)) {
        rep_code = code;
        rep_next = iocs_gettick() + rep_delay;
    } else rep_code = 0;
    switch (code) {
    case KC_CAPSLOCK: caps_lock ^= 1; return 0;
    case KC_F12: kana_mode = (kana_mode + 1) % 3; rom_reset(); return 0;
    case KC_F11: romaji_mode = !romaji_mode; rom_reset(); return 0;
    case KC_LEFT:   return KEY_LEFT;
    case KC_RIGHT:  return KEY_RIGHT;
    case KC_UP:     return KEY_UP;
    case KC_DOWN:   return KEY_DOWN;
    case KC_HOME:   return KEY_HOME;
    case KC_END:    return KEY_END;
    case KC_DELETE: return KEY_DELETE;
    case KC_PGUP:   return KEY_PGUP;
    case KC_PGDN:   return KEY_PGDN;
    case KC_INSERT: return KEY_INSERT;
    }
    if (code >= KC_F1 && code <= KC_F10) return KEY_F1 + (int)(code - KC_F1);
    if (ctrl_held && code >= 0x04 && code <= 0x1D) { rom_reset(); return (int)(code - 0x04 + 1); }   /* Ctrl+A..Z */

    c = map_char(code);
    if (c == 0) return 0;
    if (c < 0x20) {
        /* Enter Esc BS Tab。BS は未確定のローマ字があればそれを消す */
        if (c == '\b' && kana_mode != KBD_KANA_OFF && romaji_mode && rom_backspace()) return 0;
        rom_reset();
        return c;
    }
    if (kana_mode != KBD_KANA_OFF && romaji_mode) {
        int nb;
        if (alt_held && code == 0x36) return 0xA4;     /* Alt+, 、 */
        if (alt_held && code == 0x37) return 0xA1;     /* Alt+. 。 */
        if (alt_held && code == 0x2D) return 0xB0;     /* Alt+- ー */
        if (c == ' ') { rom_reset(); return ' '; }
        nb = rom_input((unsigned char)c, kana_mode == KBD_KANA_KATA, pending_out);
        if (nb <= 0) return 0;
        pending_len = nb;
        pending_pos = 0;
        return pending_out[pending_pos++];
    }
    return c;
}

static void snapshot_sync(void)
{
    unsigned char buf[8];
    uint32_t now[4];
    int i;
    unsigned k;
    for (i = 0; i < 8; i++) buf[i] = 0;
    for (i = 0; i < 4; i++) now[i] = 0;
    iocs_getkey(buf);
    for (i = 2; i < 8; i++)
        if (buf[i] != 0 && buf[i] < KC_MAX) now[buf[i] >> 5] |= 1u << (buf[i] & 31u);
    for (k = 1; k < KC_MAX; k++)
        if (is_down(k) && !((now[k >> 5] >> (k & 31u)) & 1u)) evq_push((uint8_t)k, 1, buf[0]);
    for (k = 1; k < KC_MAX; k++)
        if (!is_down(k) && ((now[k >> 5] >> (k & 31u)) & 1u)) evq_push((uint8_t)k, 0, buf[0]);
    for (i = 0; i < 4; i++) down[i] = now[i];
}

static int evq_next(void)
{
    while (evq_head != evq_tail) {
        uint8_t code = evq_code[evq_head], brk = evq_brk[evq_head], mod = evq_mod[evq_head];
        int r;
        evq_head = (evq_head + 1) & 15;
        set_mods(mod);
        if (!brk) rep_mod = mod;
        r = process_event(code, brk);
        if (r) return r;
    }
    return 0;
}

enum { KEYIN_UNINIT, KEYIN_FIFO, KEYIN_SNAPSHOT };
static int keyin_mode;

static int fifo_poll(void)
{
    int n;
    for (n = 0; n < 32; n++) {
        uint32_t ev = iocs_getkeyev();
        uint8_t code, brk;
        int r;
        if (ev == 0) return 0;
        if (ev == IOCS_KEYEV_OVERFLOW) {
            snapshot_sync();
            return evq_next();
        }
        code = (uint8_t)(ev & 0x7Fu);
        brk = (ev & 0x80u) ? 0 : 1;
        if (code == 0 || code >= KC_MAX) continue;
        if (brk ? !is_down(code) : is_down(code)) continue;   /* 重なって来たものを捨てる */
        down[code >> 5] ^= 1u << (code & 31u);
        set_mods((uint8_t)(ev >> 8));
        if (!brk) rep_mod = (uint8_t)(ev >> 8);
        r = process_event(code, brk);
        if (r) return r;
    }
    return 0;
}

/* 押しっぱなしのキーをくり返す */
static int repeat_poll(void)
{
    uint32_t now;
    uint8_t code = rep_code;
    if (!code || !rep_delay) return 0;
    if (!is_down(code)) { rep_code = 0; return 0; }
    now = iocs_gettick();
    if ((int32_t)(now - rep_next) < 0) return 0;
    rep_next = now + rep_interval;
    set_mods(rep_mod);
    {
        int r = process_event(code, 0);
        rep_code = code;                          /* process_event が時刻を置き直すので戻す */
        rep_next = now + rep_interval;
        return r;
    }
}

int kbd_poll(void)
{
    int r;
    if (pending_pos < pending_len) return pending_out[pending_pos++];
    r = evq_next();
    if (r) return r;
    if (keyin_mode == KEYIN_UNINIT) {
        unsigned f = iocs_call1(IOCS_GETKEYEV, IOCS_KEYEV_FLUSH);
        keyin_mode = f == IOCS_UNKNOWN ? KEYIN_SNAPSHOT : KEYIN_FIFO;
        snapshot_sync();
        evq_head = evq_tail;                      /* 始めに押されていたキーは押したことにしない */
        return 0;
    }
    if (keyin_mode == KEYIN_FIFO) r = fifo_poll();
    else { snapshot_sync(); r = evq_next(); }
    if (r) return r;
    return repeat_poll();
}

void kbd_set_repeat(unsigned delay_ms, unsigned interval_ms)
{
    rep_delay = delay_ms;
    rep_interval = interval_ms ? interval_ms : 1;
    if (!delay_ms) rep_code = 0;
}

int kbd_kana_mode(void)   { return kana_mode; }
int kbd_romaji_mode(void) { return romaji_mode; }
int kbd_caps_lock(void)   { return caps_lock; }
const char *kbd_romaji_pending(void) { return rom_pending(); }

void kbd_set_kana(int k, int r)
{
    kana_mode = k >= KBD_KANA_OFF && k <= KBD_KANA_HIRA ? k : KBD_KANA_OFF;
    romaji_mode = r != 0;
    rom_reset();
}
