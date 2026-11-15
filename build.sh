#!/bin/sh
# build.sh -- ほびこん(DDR3常駐アプリ、HOBICOM.SYS形式)向けビルドスクリプト
#
#   ./build.sh out prog.c [extra.S ...]
#   HOBICOM_ISA=m3 ./build.sh out prog.c [extra.S ...]   # SHAD/SHLD拡張を使う場合
#   HOBICOM_OPT=-Os ./build.sh out prog.c                # 最適化を変える (既定は -O2)
#   HOBICOM_OPT="-O2 -DFPU_NOLOCK" ./build.sh out prog.c # -D なども入れられる (.S にも効く)
#   HOBICOM_CHARSET=shift_jis ./build.sh out prog.c       # 文字列リテラルを SJIS で埋め込む (前の既定)
#
# **文字列リテラルは UTF-8 のまま (2026-11-02 から。それまでは -fexec-charset=shift_jis)。**
# SJIS は漢字キャラクタモード (IOCS の KPUTS) のためだったが、漢字 ROM と一緒に外した。
# 漢字は lib/font.c が UTF-8 で描く (docs/text-draw.md)。IOCS の iocs_puts は 1 バイトのほびこんコードで、
# UTF-8 とも SJIS とも別 (ひらがなは hobicom-artix の tools/hobiconv.py で変換する。半角カナは
# ほびこんコードも SJIS も A1-DF なので、前は "ｱｲｳ" がそのまま出たが、UTF-8 では 3 バイトになって化ける)
#
# **既定は -O2 (2026-10-31、それまでは -Os)。** DDR3 には容量の心配が無いので速さを取る。
# レイトレーシング (1 CPU) で -Os 7,525 ms → -O2 6,890 ms。ROM (--rom) は 16KB に入れるため -Os のまま。
#
# 生成物: out.elf / out.SYS(DDR3向けバイナリ、SDカードへ置くファイル) / out.dis(逆アセンブル)
#
# fpu_hw.S (浮動小数) と div_hw.S (整数の割り算) は**既定で常にリンクする**
# (2026-10-20)。libgcc の __addsf3 / __udivsi3 等を横取りして HW を使う形で、
# -lgcc より前に置く。使わなければ何も変わらない (合わせて約 0.5KB 増えるだけ)。
#   HOBICOM_SOFTLIB=1 ./build.sh …   … どちらもリンクしない (libgcc のソフト版。比較用)
#   ./build.sh out prog.c my/fpu_hw.S … 同じ名前の追加ソースを渡すと、SDK の版の
#                                       代わりにそちらを使う (別の版を試すとき)
# 何をリンクしたかは「経路:」の行に出る。
#
# HOBICOM_ISA: m2(既定・安全)/m3(独自CPU拡張のSHAD/SHLDが使えるが、割込み
# ハンドラ(interrupt_handler属性の関数)がある場合は要注意。このコアはSHAD/SHLD
# のみSH-3互換でRTEの実装は素のSH-2のままなので、-m3だとRTEの遅延スロットに
# pop命令が押し込まれて起動直後にハングすることがある(jintoriプロジェクトで
# 実機確認済みの既知の罠)。対策は割込みハンドラのソース側で該当関数だけ
# `#pragma GCC optimize ("no-delayed-branch")` / `#pragma GCC reset_options`
# で挟んで局所的に遅延スロット最適化を抑制すること(ビルドスクリプト側の
# 対応はISA切り替えのみで、遅延スロット対策はソース側の責務)。
#
# ---- ブート ROM (firmware/) --------------------------------------------
#   <SDK>/build.sh --rom           … カレントに sdboot.elf / sdboot.bin / sdboot.dis を作る
#   <SDK>/build.sh --rom-sources   … ROM のソースの並び (firmware/ からの相対) を表示
#
# 出力は .bin まで。.bin をボードの BRAM の形 (memory_fpga.v) に変えるのは
# ハードのリポジトリ側 (hobicom-artix の firmware/build.sh rom → gen_rom.py)。
# ROM は -m2 固定、-fexec-charset は付けない。容量 16KB は firmware/sh2.ld が持つ。
set -e

HERE="$(cd "$(dirname "$0")" && pwd)"
ROM_SRC="sdboot.c iocs.c fatfs/ff.c fatfs/diskio.c fatfs/ffsystem.c fatfs/ffstub.c"

if [ "${1:-}" = "--rom-sources" ]; then
    echo "$ROM_SRC"
    exit 0
fi

if [ "${1:-}" = "--rom" ]; then
    FW="$HERE/firmware"
    SRCS=""
    for s in $ROM_SRC; do SRCS="$SRCS $FW/$s"; done
    echo "経路: ROM ($FW: crt0.S $ROM_SRC + sh2.ld)"
    sh-elf-gcc -m2 -mb -Os -nostdlib -ffreestanding -Wall -Wextra \
        -Wl,--no-warn-rwx-segments -I "$HERE" \
        -T "$FW/sh2.ld" -o sdboot.elf "$FW/crt0.S" $SRCS -lgcc
    sh-elf-objcopy -O binary -j .vectors -j .text -j .data sdboot.elf sdboot.bin
    sh-elf-objdump -d sdboot.elf > sdboot.dis
    sh-elf-nm -n sdboot.elf | grep -E "_bss_(start|end)|_stack_top"
    ls -l sdboot.bin
    exit 0
fi

if [ $# -lt 2 ]; then
    echo "usage: ./build.sh <出力名> <prog.c> [追加ソース...]" >&2
    exit 1
fi

OUT_NAME="$1"; shift
PROG="$1"; shift
EXTRA="$*"
OUT_SYS=$(echo "$OUT_NAME" | tr a-z A-Z).SYS
ISA="${HOBICOM_ISA:-m2}"
OPT="${HOBICOM_OPT:--O2}"
CHARSET=${HOBICOM_CHARSET:+-fexec-charset=$HOBICOM_CHARSET}

# HW の算術ライブラリ。同じ名前の追加ソースがあればそちらを優先する
HWLIB=""
if [ "${HOBICOM_SOFTLIB:-0}" != 1 ]; then
    for lib in fpu_hw.S div_hw.S; do
        mine=""
        for x in $EXTRA; do [ "$(basename "$x")" = "$lib" ] && mine="$x"; done
        [ -z "$mine" ] && HWLIB="$HWLIB $HERE/$lib"
    done
fi
echo "経路: -$ISA $OPT${CHARSET:+ $CHARSET} crt0_ddr3.S${HWLIB:+ +}$HWLIB${EXTRA:+ + }$EXTRA + $PROG${HOBICOM_SOFTLIB:+ (HOBICOM_SOFTLIB=$HOBICOM_SOFTLIB)}"

sh-elf-gcc "-$ISA" -mb $OPT -nostdlib -ffreestanding -Wall -Wextra \
    -Wl,--no-warn-rwx-segments $CHARSET \
    -I "$HERE" -T "$HERE/ddr3.ld" -Wl,-Map="$OUT_NAME.map" \
    -o "$OUT_NAME.elf" "$HERE/crt0_ddr3.S" $HWLIB $EXTRA "$PROG" -lgcc
sh-elf-objdump -d "$OUT_NAME.elf" > "$OUT_NAME.dis"
# このコアで動かない命令 (-m3 の pref、SH-3 の制御レジスタ、RTE の遅延スロットの
# pop、正体不明の .word) が無いかを見る。**.SYS を作る前に**見るので、異常があれば
# .SYS はできない。HOBICOM_ISA_CHECK=warn で警告だけにできる。tools/check_isa.sh 参照
rm -f "$OUT_SYS"
"$HERE/tools/check_isa.sh" "$OUT_NAME.elf" "$OUT_NAME.map"
sh-elf-objcopy -O binary -j .text -j .data "$OUT_NAME.elf" "$OUT_SYS"
ls -l "$OUT_SYS"
