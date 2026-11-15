#!/bin/sh
# font_test.sh -- lib/font.c を PC で試す (docs/text-draw.md §6 の手順 3)。
#   tests/font_test.sh [作業用ディレクトリ]
# HFNT を 2 つ (美咲 / M+) 作り、それぞれで 試験1 (故障なし) と 試験2 (1 点化けを入れる) を回す。
set -e
cd "$(dirname "$0")/.."
W=${1:-${TMPDIR:-/tmp}/font_test}
mkdir -p "$W"
python3 tools/bdf2hfnt.py fonts/misaki_gothic.bdf "$W/MISAKI.HFN" > /dev/null
python3 tools/bdf2hfnt.py fonts/mplus_j10r.bdf fonts/mplus_j10r-iso.bdf fonts/mplus_j10r-jisx0201.bdf "$W/MPLUS10.HFN" > /dev/null
# 美咲にも M+ にも U+FFFD (置き換え用の字) が無いので、その道を試すために 1 字だけの BDF を混ぜたものも作る
cat > "$W/fffd.bdf" <<'BDF'
STARTFONT 2.1
FONT test-fffd
SIZE 8 75 75
FONTBOUNDINGBOX 8 8 0 -2
STARTPROPERTIES 2
FONT_ASCENT 6
FONT_DESCENT 2
ENDPROPERTIES
CHARSET_REGISTRY "ISO10646"
CHARSET_ENCODING "1"
CHARS 1
STARTCHAR fffd
ENCODING 65533
SWIDTH 1000 0
DWIDTH 6 0
BBX 6 8 0 -2
BITMAP
FC
84
B4
94
A4
84
FC
00
ENDCHAR
ENDFONT
BDF
python3 tools/bdf2hfnt.py fonts/misaki_gothic.bdf "$W/fffd.bdf" "$W/MISAKIFD.HFN" > /dev/null
printf 'void *test_mem(unsigned int a);\n' > "$W/test_mem.h"
gcc -O1 -Wall -Wextra -Wno-sign-compare -I tests/host -I lib -include "$W/test_mem.h" \
    '-DFONT_MEM(a)=test_mem(a)' -o "$W/font_test" tests/font_test.c lib/font.c
for f in MISAKI MPLUS10 MISAKIFD; do
    echo "== $f 試験1 (故障なし)"
    "$W/font_test" "$W/$f.HFN" 20000
    for k in 7 8 9 10; do                     # 4 回ぶん: 面の種類が回ごとに乱数で変わる
        echo "== $f 試験2 (回 $k に 1 点化け。不一致 1 件で失敗するのが正しい)"
        if "$W/font_test" "$W/$f.HFN" 20 $k; then echo "!! 化けを見逃した"; exit 1; fi
    done
done
echo "== 全部終わり"
