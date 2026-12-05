#!/bin/sh
# cxx_test.sh -- C++ を試す (build.sh の C++ の経路、lib/cxxrt.cpp、ddr3.ld)。docs/cxx.md
#   tests/cxx_test.sh [作業用ディレクトリ]
# 軽い C++: tests/cxx/cxx_test.cpp + cxx_test_c.c を組み、UART の最後の行が "CXX OK" かを見る。
# ちゃんとした C++: toolchain/full/install/ があれば、tests/cxx/cxx_full_test.cpp + lib/newlib_min.c を
#   HOBICOM_CXX=full で組み、"CXX FULL OK" かを見る。
# 要る物: toolchain/install/bin/sh-elf-g++ (tools/build-gxx.sh)、ほびこんの QEMU と mksd.sh、起動 ROM。
#   QEMU / MKSD / BIOS で場所を変えられる。QEMU が無ければ組むところまで。HOBICOM_ISA なども効く。
set -e
SDK=$(cd "$(dirname "$0")/.." && pwd)
W=${1:-${TMPDIR:-/tmp}/cxx_test}
QEMU=${QEMU:-$HOME/hobicom_qemu/qemu/build/qemu-system-sh4eb}
MKSD=${MKSD:-$HOME/hobicom_qemu/tools/mksd.sh}
BIOS=${BIOS:-$HOME/hobicom/hobicom-artix/firmware/sdboot.bin}
mkdir -p "$W"
cd "$W"

HAVE_QEMU=1
if [ ! -x "$QEMU" ] || [ ! -x "$MKSD" ] || [ ! -f "$BIOS" ]; then
    echo "QEMU / mksd.sh / 起動 ROM が無いので、組むところまで"
    HAVE_QEMU=0
fi

# run <名前> <最後の行>
run() {
    [ "$HAVE_QEMU" = 1 ] || return 0
    "$MKSD" "$1.img" "$(echo "$1" | tr a-z A-Z).SYS" > /dev/null
    timeout "${CXX_TEST_TIMEOUT:-20}" "$QEMU" -M hobicom -bios "$BIOS" -drive if=sd,format=raw,file="$1.img" \
        -serial file:"$1.log" -display none || true
    cat "$1.log"
    if grep -q "^$2\$" "$1.log"; then
        echo "== $1: $2"
    else
        echo "== $1: 失敗"
        return 1
    fi
}

"$SDK/build.sh" cxxtest "$SDK/tests/cxx/cxx_test.cpp" "$SDK/tests/cxx/cxx_test_c.c" "$SDK/libc_min.c"
run cxxtest "CXX OK"

if [ -x "$SDK/toolchain/full/install/bin/sh-elf-g++" ]; then
    HOBICOM_CXX=full "$SDK/build.sh" cxxfull "$SDK/tests/cxx/cxx_full_test.cpp" "$SDK/lib/newlib_min.c"
    run cxxfull "CXX FULL OK"
    # .X の置き直しを真似る: 同じオブジェクトを番地 0 で --emit-relocs を付けてリンクし、R_SH_DIR32 だけで
    # 0x2000_0000 へ置き直した物 (tests/xreloc_sim.py) でも例外が通るか
    sed 's/ORIGIN = 0x20000000/ORIGIN = 0/' "$SDK/ddr3.ld" > x0.ld
    "$SDK/toolchain/full/install/bin/sh-elf-g++" -m2 -mb -nostartfiles -Wl,--no-warn-rwx-segments \
        -T x0.ld -Wl,--emit-relocs -o cxxxrel0.elf cxxfull.obj/*.o
    python3 "$SDK/tests/xreloc_sim.py" cxxxrel0.elf CXXXREL.SYS
    run cxxxrel "CXX FULL OK"
else
    echo "toolchain/full/install が無いので、ちゃんとした C++ の試験は飛ばす (tools/build-gxx.sh --full)"
fi
