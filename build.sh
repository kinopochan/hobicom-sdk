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
# ---- C++ (2026-12-05) ---------------------------------------------------
#   ./build.sh out prog.cpp [extra.c extra.cpp ...]
# .cpp / .cc / .cxx が 1 つでもあると C++ の経路になる。軽い C++ (例外・RTTI・STL なし)。
#   - g++ は SDK の toolchain/install/bin/sh-elf-g++ (tools/build-gxx.sh で作る)。HOBICOM_GXX で変えられる
#   - C++ のファイルに -fno-exceptions -fno-rtti -fno-threadsafe-statics -nostdinc++ と
#     -isystem include/cxx (<cstring> などは C のヘッダを読むだけの偽物) を付ける
#   - lib/cxxrt.cpp (new / delete など) を自動でリンクする。main の頭で hb_run_ctors() を呼ぶこと
#   - g++ は .c も C++ として組んでしまうので、ファイルごとに <出力名>.obj/ へ組み、sh-elf-gcc でリンクする
#   HOBICOM_CXX=full ./build.sh out prog.cpp lib/newlib_min.c …   ちゃんとした C++ (例外・RTTI・STL)
#   - tools/build-gxx.sh --full で作った toolchain/full/install/ の g++ / gcc で組む。-ffreestanding なし、
#     偽のヘッダなし、cxxrt.cpp は -DHB_CXX_FULL。g++ でリンクする (libstdc++ / libm / newlib / libgcc)
#   - newlib の _sbrk / _write などはプログラムが持つ。lib/newlib_min.c が最小の物
# 詳しくは docs/cxx.md。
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
    echo "usage: ./build.sh <出力名> <prog.c|prog.cpp> [追加ソース...]" >&2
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
# C++ のソースがあるか
CXX_MODE=0
for x in $EXTRA "$PROG"; do
    case "$x" in *.cpp|*.cc|*.cxx) CXX_MODE=1 ;; esac
done

if [ "$CXX_MODE" = 0 ]; then
echo "経路: -$ISA $OPT${CHARSET:+ $CHARSET} crt0_ddr3.S${HWLIB:+ +}$HWLIB${EXTRA:+ + }$EXTRA + $PROG${HOBICOM_SOFTLIB:+ (HOBICOM_SOFTLIB=$HOBICOM_SOFTLIB)}"

sh-elf-gcc "-$ISA" -mb $OPT -nostdlib -ffreestanding -Wall -Wextra \
    -Wl,--no-warn-rwx-segments $CHARSET \
    -I "$HERE" -T "$HERE/ddr3.ld" -Wl,-Map="$OUT_NAME.map" \
    -o "$OUT_NAME.elf" "$HERE/crt0_ddr3.S" $HWLIB $EXTRA "$PROG" -lgcc
else
# HOBICOM_CXX=full: ちゃんとした C++ (例外・RTTI・STL)。tools/build-gxx.sh --full で作った物を使う
CXX_KIND="${HOBICOM_CXX:-light}"
case "$CXX_KIND" in
    light) TC="$HERE/toolchain/install" ;;
    full)  TC="$HERE/toolchain/full/install" ;;
    *) echo "build.sh: HOBICOM_CXX は light か full ($CXX_KIND)" >&2; exit 1 ;;
esac
GXX="${HOBICOM_GXX:-$TC/bin/sh-elf-g++}"
if [ ! -x "$GXX" ]; then
    [ "$CXX_KIND" = full ] && how="tools/build-gxx.sh --full" || how="tools/build-gxx.sh"
    echo "build.sh: C++ ($CXX_KIND) には sh-elf-g++ が要る ($GXX が無い)。$HERE/$how で作る" >&2
    exit 1
fi
CXXRT="$HERE/lib/cxxrt.cpp"
for x in $EXTRA; do [ "$(basename "$x")" = cxxrt.cpp ] && CXXRT=""; done
echo "経路: C++ ($CXX_KIND) -$ISA $OPT${CHARSET:+ $CHARSET} crt0_ddr3.S${HWLIB:+ +}$HWLIB${EXTRA:+ + }$EXTRA + $PROG${CXXRT:+ + $CXXRT}${HOBICOM_SOFTLIB:+ (HOBICOM_SOFTLIB=$HOBICOM_SOFTLIB)}"

OBJ_DIR="$OUT_NAME.obj"
rm -rf "$OBJ_DIR"
mkdir -p "$OBJ_DIR"
if [ "$CXX_KIND" = light ]; then
    CC_="sh-elf-gcc"
    COMMON="-$ISA -mb $OPT -ffreestanding -Wall -Wextra $CHARSET -I $HERE"
    CXXFLAGS="-fno-exceptions -fno-rtti -fno-threadsafe-statics -nostdinc++ -isystem $HERE/include/cxx -isystem /usr/sh-elf/include"
else
    # newlib と libstdc++ を使うので -ffreestanding は付けない (付けると libstdc++ が freestanding の分だけになる)。
    # C も同じ組の gcc で組む (libgcc を揃える)
    CC_="$(dirname "$GXX")/sh-elf-gcc"
    COMMON="-$ISA -mb $OPT -Wall -Wextra $CHARSET -I $HERE"
    CXXFLAGS="-DHB_CXX_FULL"
fi
OBJS=""
n=0
for src in "$HERE/crt0_ddr3.S" $HWLIB $EXTRA "$PROG" $CXXRT; do
    n=$((n + 1))
    base=$(basename "$src"); obj="$OBJ_DIR/$n-${base%.*}.o"
    case "$src" in
        *.cpp|*.cc|*.cxx) "$GXX" $COMMON $CXXFLAGS -c "$src" -o "$obj" ;;
        *)                "$CC_" $COMMON -c "$src" -o "$obj" ;;
    esac
    OBJS="$OBJS $obj"
done
if [ "$CXX_KIND" = light ]; then
    sh-elf-gcc "-$ISA" -mb -nostdlib -Wl,--no-warn-rwx-segments \
        -T "$HERE/ddr3.ld" -Wl,-Map="$OUT_NAME.map" \
        -o "$OUT_NAME.elf" $OBJS -lgcc
else
    # g++ が -lstdc++ -lm -lc -lgcc を付ける。crt0 は自前なので -nostartfiles。
    # newlib の _sbrk / _write などはプログラムが持つ (lib/newlib_min.c を渡してもよい)
    "$GXX" "-$ISA" -mb -nostartfiles -Wl,--no-warn-rwx-segments \
        -T "$HERE/ddr3.ld" -Wl,-Map="$OUT_NAME.map" \
        -o "$OUT_NAME.elf" $OBJS
fi
fi
sh-elf-objdump -d "$OUT_NAME.elf" > "$OUT_NAME.dis"
# このコアで動かない命令 (-m3 の pref、SH-3 の制御レジスタ、RTE の遅延スロットの
# pop、正体不明の .word) が無いかを見る。**.SYS を作る前に**見るので、異常があれば
# .SYS はできない。HOBICOM_ISA_CHECK=warn で警告だけにできる。tools/check_isa.sh 参照
rm -f "$OUT_SYS"
"$HERE/tools/check_isa.sh" "$OUT_NAME.elf" "$OUT_NAME.map"
# C++ のときは例外の表 (.eh_frame) も写す (.text と .data の間にあるので、C の .SYS は 0 で埋まるだけ)
EH=""
[ "$CXX_MODE" = 1 ] && EH="-j .eh_frame"
sh-elf-objcopy -O binary -j .text $EH -j .data "$OUT_NAME.elf" "$OUT_SYS"
ls -l "$OUT_SYS"
