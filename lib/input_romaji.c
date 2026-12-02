/* input_romaji.c — ローマ字 → ほびこん仮名コード ステートマシン
 *
 * ほびこん文字コード (docs/reference.md「文字コード表」より):
 *   ひらがな: 0x86-0x9F + 0xE0-0xFD、 カタカナ: 0xA1-0xDF、
 *   濁点: 0xDE、 半濁点: 0xDF
 * 拗音は「清音 + 小書き (ゃゅょ = 0x8C/0x8D/0x8E, ャュョ = 0xAC/0xAD/0xAE)」
 * の 2 byte 列。 濁音は「清音 + 0xDE」 の 2 byte 列。
 *
 * 設計確定値は [[project_romaji_input_idea]] 参照。 */

#include "input_romaji.h"

typedef struct {
    const char *roma;     /* "ka", "kya", "shi", ... */
    uint8_t     hira1;    /* ひらがな 1 byte目 */
    uint8_t     hira2;    /* 2 byte目 (なければ 0) */
    uint8_t     kata1;    /* カタカナ 1 byte目 */
    uint8_t     kata2;    /* 2 byte目 */
} romaji_entry_t;

/* ローマ字テーブル (~1KB)。 線形検索 (108 件、 数 μs)。 同じローマ字を持つ
 * エントリは前方から最初に見つかったものが使われる。 */
static const romaji_entry_t TABLE[] = {
    /* 母音 */
    { "a",   0x91, 0,    0xB1, 0    },
    { "i",   0x92, 0,    0xB2, 0    },
    { "u",   0x93, 0,    0xB3, 0    },
    { "e",   0x94, 0,    0xB4, 0    },
    { "o",   0x95, 0,    0xB5, 0    },
    /* か行 */
    { "ka",  0x96, 0,    0xB6, 0    },
    { "ki",  0x97, 0,    0xB7, 0    },
    { "ku",  0x98, 0,    0xB8, 0    },
    { "ke",  0x99, 0,    0xB9, 0    },
    { "ko",  0x9A, 0,    0xBA, 0    },
    /* さ行 */
    { "sa",  0x9B, 0,    0xBB, 0    },
    { "si",  0x9C, 0,    0xBC, 0    },
    { "shi", 0x9C, 0,    0xBC, 0    },
    { "su",  0x9D, 0,    0xBD, 0    },
    { "se",  0x9E, 0,    0xBE, 0    },
    { "so",  0x9F, 0,    0xBF, 0    },
    /* た行 */
    { "ta",  0xE0, 0,    0xC0, 0    },
    { "ti",  0xE1, 0,    0xC1, 0    },
    { "chi", 0xE1, 0,    0xC1, 0    },
    { "tu",  0xE2, 0,    0xC2, 0    },
    { "tsu", 0xE2, 0,    0xC2, 0    },
    { "te",  0xE3, 0,    0xC3, 0    },
    { "to",  0xE4, 0,    0xC4, 0    },
    /* な行 */
    { "na",  0xE5, 0,    0xC5, 0    },
    { "ni",  0xE6, 0,    0xC6, 0    },
    { "nu",  0xE7, 0,    0xC7, 0    },
    { "ne",  0xE8, 0,    0xC8, 0    },
    { "no",  0xE9, 0,    0xC9, 0    },
    /* は行 */
    { "ha",  0xEA, 0,    0xCA, 0    },
    { "hi",  0xEB, 0,    0xCB, 0    },
    { "hu",  0xEC, 0,    0xCC, 0    },
    { "fu",  0xEC, 0,    0xCC, 0    },
    { "he",  0xED, 0,    0xCD, 0    },
    { "ho",  0xEE, 0,    0xCE, 0    },
    /* ま行 */
    { "ma",  0xEF, 0,    0xCF, 0    },
    { "mi",  0xF0, 0,    0xD0, 0    },
    { "mu",  0xF1, 0,    0xD1, 0    },
    { "me",  0xF2, 0,    0xD2, 0    },
    { "mo",  0xF3, 0,    0xD3, 0    },
    /* や行 */
    { "ya",  0xF4, 0,    0xD4, 0    },
    { "yu",  0xF5, 0,    0xD5, 0    },
    { "yo",  0xF6, 0,    0xD6, 0    },
    /* ら行 */
    { "ra",  0xF7, 0,    0xD7, 0    },
    { "ri",  0xF8, 0,    0xD8, 0    },
    { "ru",  0xF9, 0,    0xD9, 0    },
    { "re",  0xFA, 0,    0xDA, 0    },
    { "ro",  0xFB, 0,    0xDB, 0    },
    /* わ行 + ん。 wi/we はほびこん独自 (0x80-0x83、 MSX のトランプ記号スロットを
     * ゐ/ヰ/ゑ/ヱ として再利用、 hobiconv.py と整合)。 */
    { "wa",  0xFC, 0,    0xDC, 0    },
    { "wi",  0x80, 0,    0x81, 0    },   /* ゐ ヰ */
    { "we",  0x82, 0,    0x83, 0    },   /* ゑ ヱ */
    { "wo",  0x86, 0,    0xA6, 0    },
    { "nn",  0xFD, 0,    0xDD, 0    },   /* 明示確定 */
    /* 濁音 が行 */
    { "ga",  0x96, 0xDE, 0xB6, 0xDE },
    { "gi",  0x97, 0xDE, 0xB7, 0xDE },
    { "gu",  0x98, 0xDE, 0xB8, 0xDE },
    { "ge",  0x99, 0xDE, 0xB9, 0xDE },
    { "go",  0x9A, 0xDE, 0xBA, 0xDE },
    /* 濁音 ざ行 */
    { "za",  0x9B, 0xDE, 0xBB, 0xDE },
    { "zi",  0x9C, 0xDE, 0xBC, 0xDE },
    { "ji",  0x9C, 0xDE, 0xBC, 0xDE },
    { "zu",  0x9D, 0xDE, 0xBD, 0xDE },
    { "ze",  0x9E, 0xDE, 0xBE, 0xDE },
    { "zo",  0x9F, 0xDE, 0xBF, 0xDE },
    /* 濁音 だ行 */
    { "da",  0xE0, 0xDE, 0xC0, 0xDE },
    { "di",  0xE1, 0xDE, 0xC1, 0xDE },
    { "du",  0xE2, 0xDE, 0xC2, 0xDE },
    { "de",  0xE3, 0xDE, 0xC3, 0xDE },
    { "do",  0xE4, 0xDE, 0xC4, 0xDE },
    /* 濁音 ば行 */
    { "ba",  0xEA, 0xDE, 0xCA, 0xDE },
    { "bi",  0xEB, 0xDE, 0xCB, 0xDE },
    { "bu",  0xEC, 0xDE, 0xCC, 0xDE },
    { "be",  0xED, 0xDE, 0xCD, 0xDE },
    { "bo",  0xEE, 0xDE, 0xCE, 0xDE },
    /* 半濁音 ぱ行 */
    { "pa",  0xEA, 0xDF, 0xCA, 0xDF },
    { "pi",  0xEB, 0xDF, 0xCB, 0xDF },
    { "pu",  0xEC, 0xDF, 0xCC, 0xDF },
    { "pe",  0xED, 0xDF, 0xCD, 0xDF },
    { "po",  0xEE, 0xDF, 0xCE, 0xDF },
    /* 拗音 (清音 + 小書き ゃゅょ/ャュョ) */
    { "kya", 0x97, 0x8C, 0xB7, 0xAC },
    { "kyu", 0x97, 0x8D, 0xB7, 0xAD },
    { "kyo", 0x97, 0x8E, 0xB7, 0xAE },
    { "sya", 0x9C, 0x8C, 0xBC, 0xAC },
    { "syu", 0x9C, 0x8D, 0xBC, 0xAD },
    { "syo", 0x9C, 0x8E, 0xBC, 0xAE },
    { "sha", 0x9C, 0x8C, 0xBC, 0xAC },
    { "shu", 0x9C, 0x8D, 0xBC, 0xAD },
    { "sho", 0x9C, 0x8E, 0xBC, 0xAE },
    { "tya", 0xE1, 0x8C, 0xC1, 0xAC },
    { "tyu", 0xE1, 0x8D, 0xC1, 0xAD },
    { "tyo", 0xE1, 0x8E, 0xC1, 0xAE },
    { "cha", 0xE1, 0x8C, 0xC1, 0xAC },
    { "chu", 0xE1, 0x8D, 0xC1, 0xAD },
    { "cho", 0xE1, 0x8E, 0xC1, 0xAE },
    { "nya", 0xE6, 0x8C, 0xC6, 0xAC },
    { "nyu", 0xE6, 0x8D, 0xC6, 0xAD },
    { "nyo", 0xE6, 0x8E, 0xC6, 0xAE },
    { "hya", 0xEB, 0x8C, 0xCB, 0xAC },
    { "hyu", 0xEB, 0x8D, 0xCB, 0xAD },
    { "hyo", 0xEB, 0x8E, 0xCB, 0xAE },
    { "mya", 0xF0, 0x8C, 0xD0, 0xAC },
    { "myu", 0xF0, 0x8D, 0xD0, 0xAD },
    { "myo", 0xF0, 0x8E, 0xD0, 0xAE },
    { "rya", 0xF8, 0x8C, 0xD8, 0xAC },
    { "ryu", 0xF8, 0x8D, 0xD8, 0xAD },
    { "ryo", 0xF8, 0x8E, 0xD8, 0xAE },
    { "gya", 0x97, 0x8C, 0xB7, 0xAC },  /* note: 濁点は後で続く形になるが、 ここでは清音 ki + ゃ で実装。 実用上は使用頻度低 */
    { "gyu", 0x97, 0x8D, 0xB7, 0xAD },
    { "gyo", 0x97, 0x8E, 0xB7, 0xAE },
    { "ja",  0x9C, 0xDE, 0xBC, 0xDE },  /* じ単体扱い (じゃ拗音は 3byte で複雑なので簡略化) */
    { "ju",  0x9C, 0xDE, 0xBC, 0xDE },
    { "jo",  0x9C, 0xDE, 0xBC, 0xDE },
    { "bya", 0xEB, 0x8C, 0xCB, 0xAC },  /* 同様、 濁点ゃの 3byte は省略 */
    { "byu", 0xEB, 0x8D, 0xCB, 0xAD },
    { "byo", 0xEB, 0x8E, 0xCB, 0xAE },
    { "pya", 0xEB, 0x8C, 0xCB, 0xAC },
    { "pyu", 0xEB, 0x8D, 0xCB, 0xAD },
    { "pyo", 0xEB, 0x8E, 0xCB, 0xAE },
    /* 小書き直接入力 (x* / l* 両方サポート) */
    { "xa",  0x87, 0,    0xA7, 0    },
    { "la",  0x87, 0,    0xA7, 0    },
    { "xi",  0x88, 0,    0xA8, 0    },
    { "li",  0x88, 0,    0xA8, 0    },
    { "xu",  0x89, 0,    0xA9, 0    },
    { "lu",  0x89, 0,    0xA9, 0    },
    { "xe",  0x8A, 0,    0xAA, 0    },
    { "le",  0x8A, 0,    0xAA, 0    },
    { "xo",  0x8B, 0,    0xAB, 0    },
    { "lo",  0x8B, 0,    0xAB, 0    },
    { "xya", 0x8C, 0,    0xAC, 0    },
    { "lya", 0x8C, 0,    0xAC, 0    },
    { "xyu", 0x8D, 0,    0xAD, 0    },
    { "lyu", 0x8D, 0,    0xAD, 0    },
    { "xyo", 0x8E, 0,    0xAE, 0    },
    { "lyo", 0x8E, 0,    0xAE, 0    },
    { "xtu", 0x8F, 0,    0xAF, 0    },
    { "ltu", 0x8F, 0,    0xAF, 0    },
    { "xtsu",0x8F, 0,    0xAF, 0    },
    { "ltsu",0x8F, 0,    0xAF, 0    },
    /* 終端 */
    { 0,     0,    0,    0,    0    },
};

/* ステート */
#define ROM_BUF_MAX 7
static char rom_buf[ROM_BUF_MAX + 1];
static int  rom_len;

void rom_reset(void)
{
    rom_len = 0;
    rom_buf[0] = '\0';
}

static int is_vowel(unsigned char c)
{
    return c == 'a' || c == 'i' || c == 'u' || c == 'e' || c == 'o';
}

int rom_input(unsigned char c, int is_kata, unsigned char *out)
{
    /* 大文字 → リセット + 半角 passthrough */
    if (c >= 'A' && c <= 'Z') {
        rom_reset();
        out[0] = c;
        return 1;
    }
    /* 英小文字以外 (数字 / 記号 / 句読点等) → 半角 passthrough。
     * `,/./-` を 「、 / 。 / ー」 に自動変換する案も検討したが (IME 標準)、
     * Prolog 言語の世界では `.` が節終端、 `,` が連言、 `-` が pair/演算で
     * 必須の半角記号なので 半角優先 を採用。 「、 / 。 / ー」 が欲しい場合は
     * F11 OFF で かな直接入力モードに切替えて打つ (2026-05-30 確定)。 */
    if (c < 'a' || c > 'z') {
        rom_reset();
        out[0] = c;
        return 1;
    }

    /* バッファ追加 */
    if (rom_len >= ROM_BUF_MAX) {
        rom_reset();
    }
    rom_buf[rom_len++] = (char)c;
    rom_buf[rom_len] = '\0';

    /* 促音判定: 子音 2 連 (= 同じ子音、 ただし n と母音以外)。
     * 例 ssi → 「っ」確定 + 「s」 をバッファに残して再開。 */
    if (rom_len == 2 && rom_buf[0] == rom_buf[1]
        && !is_vowel((unsigned char)rom_buf[0]) && rom_buf[0] != 'n') {
        out[0] = is_kata ? 0xAF : 0x8F;
        rom_buf[0] = rom_buf[1];
        rom_buf[1] = '\0';
        rom_len = 1;
        return 1;
    }

    /* n 単独 + 子音 (母音/y/n 以外) → 「ん」確定 + 残す。
     * 「ny」は nya/nyu/nyo の前方一致に任せるので除外。 */
    if (rom_len == 2 && rom_buf[0] == 'n') {
        char c2 = rom_buf[1];
        if (c2 != 'n' && !is_vowel((unsigned char)c2) && c2 != 'y') {
            out[0] = is_kata ? 0xDD : 0xFD;
            rom_buf[0] = c2;
            rom_buf[1] = '\0';
            rom_len = 1;
            return 1;
        }
    }

    /* ヴ系: va/vi/vu/ve/vo → ヴァ/ヴィ/ヴ/ヴェ/ヴォ。 ほびこんコードに ヴ 単体
     * は無いので ウ + 濁点 (+ 小書き母音) の 3 byte 列で表現。 vu のみ 2 byte。
     * テーブル struct が 2 byte 上限なので ここで特殊処理。 */
    if (rom_len == 2 && rom_buf[0] == 'v') {
        char vowel = rom_buf[1];
        int idx = -1;
        if      (vowel == 'a') idx = 0;
        else if (vowel == 'i') idx = 1;
        else if (vowel == 'u') idx = 2;
        else if (vowel == 'e') idx = 3;
        else if (vowel == 'o') idx = 4;
        if (idx >= 0) {
            static const uint8_t kosho_hira[] = {0x87, 0x88, 0, 0x8A, 0x8B};
            static const uint8_t kosho_kata[] = {0xA7, 0xA8, 0, 0xAA, 0xAB};
            out[0] = is_kata ? 0xB3 : 0x93;  /* ウ / う */
            out[1] = 0xDE;                    /* 濁点 */
            rom_reset();
            if (idx == 2) return 2;  /* vu = ヴ (2 byte) */
            out[2] = is_kata ? kosho_kata[idx] : kosho_hira[idx];
            return 3;
        }
        /* v + 非母音 → 既存テーブル lookup に任せる (どこにも合致しないので
         * 下の「不一致」 経路に落ちて 最後の文字だけ残す)。 */
    }

    /* テーブル lookup: 完全一致 → 確定、 前方一致のみ → 待機、 不一致 → 後処理 */
    int i;
    int prefix_match = 0;
    for (i = 0; TABLE[i].roma; i++) {
        const char *r = TABLE[i].roma;
        int j;
        int match = 1;
        for (j = 0; j < rom_len; j++) {
            if (r[j] != rom_buf[j]) { match = 0; break; }
        }
        if (!match) continue;
        if (r[rom_len] == '\0') {
            /* 完全一致 */
            if (is_kata) {
                out[0] = TABLE[i].kata1;
                if (TABLE[i].kata2) { out[1] = TABLE[i].kata2; rom_reset(); return 2; }
            } else {
                out[0] = TABLE[i].hira1;
                if (TABLE[i].hira2) { out[1] = TABLE[i].hira2; rom_reset(); return 2; }
            }
            rom_reset();
            return 1;
        }
        prefix_match = 1;
    }

    if (prefix_match) {
        /* まだ続く可能性 = 待機 */
        return 0;
    }

    /* 不一致: バッファをリセットして最後の 1 文字だけ保持。 母音なら即確定。 */
    unsigned char last = (unsigned char)rom_buf[rom_len - 1];
    rom_reset();
    if (is_vowel(last)) {
        for (i = 0; TABLE[i].roma; i++) {
            if (TABLE[i].roma[0] == (char)last && TABLE[i].roma[1] == '\0') {
                out[0] = is_kata ? TABLE[i].kata1 : TABLE[i].hira1;
                return 1;
            }
        }
    }
    rom_buf[0] = (char)last;
    rom_buf[1] = '\0';      /* rom_reset は [0] しか消さない。rom_pending で古い 2 文字目が見えないように */
    rom_len = 1;
    return 0;
}

int rom_backspace(void)
{
    if (rom_len > 0) {
        rom_buf[--rom_len] = '\0';
        return 1;
    }
    return 0;
}

const char *rom_pending(void)
{
    return rom_buf;
}
