#!/bin/bash
# build-gxx.sh -- sh-elf 向けの g++ (GCC 13.2.0) を作って <SDK>/toolchain/install/ に入れる
#
#   <SDK>/tools/build-gxx.sh            … 軽い C++ (例外・RTTI・STL なし)。cc1plus と g++ の入口だけ
#   <SDK>/tools/build-gxx.sh --full     … ちゃんとした C++ (例外・RTTI・STL)。toolchain/full/install/ へ
#
# ---- --full (2026-12-05) ----
# GCC を丸ごと (libgcc / libsupc++ / libstdc++-v3 も) 組む。m2 のビッグエンディアンの 1 組だけ
# (--with-cpu=m2、multilib なし)。スレッドなし、共有ライブラリなし。
# C ライブラリは Ubuntu の newlib (libnewlib-sh-elf-dev の m2 の物) を toolchain/full/install/sh-elf/ に写して使う。
# libgcc は自前の物なので、Ubuntu の sh-elf-gcc と版を揃えなくてよい。15〜20 分くらい。
# 使い方は docs/cxx.md の「ちゃんとした C++」。
#
# Ubuntu の gcc-sh-elf は C だけなので、同じ版のソースから cc1plus と g++ の入口だけを作る
# (make all-gcc)。libgcc / newlib は Ubuntu の物 (/usr/lib/gcc/sh-elf/13、/usr/sh-elf) をそのまま使う。
# libstdc++ / libsupc++ は作らない。new / delete などは lib/cxxrt.cpp が持つ。
# リンクは build.sh が sh-elf-gcc (Ubuntu の物) で行うので、libgcc の在りかは向こうが知っている。
#
# **版を揃える:** cc1plus の版 (V) と、Ubuntu の sh-elf-gcc の版が違うと止まる。libgcc は向こうの物を
# 借りるので、Ubuntu の gcc-sh-elf が上がったら V を合わせて作り直す (toolchain/ を消してからこれを流す)。
#
# 要る物: binutils-sh-elf / gcc-sh-elf / libnewlib-sh-elf-dev、GCC を組む道具 (build-essential など)、curl。
# 作った物は toolchain/ の下 (git には入れない)。ソースの tar は toolchain/src/ に置いてあれば落とさない。
# 40 並列で数分。
#
# 元は hobicom-abuse の tools/build-gxx.sh (2026-12-05 に SDK へ移した)。
set -euo pipefail
TOP=$(cd "$(dirname "$0")/.." && pwd)
T=$TOP/toolchain
V=13.2.0

fetch_src() {
    mkdir -p "$T/src"
    cd "$T/src"
    [ -f gcc-$V.tar.xz ] || curl -sSfLO https://ftp.gnu.org/gnu/gcc/gcc-$V/gcc-$V.tar.xz
    [ -d gcc-$V ] || { tar xf gcc-$V.tar.xz && (cd gcc-$V && ./contrib/download_prerequisites); }
}

if [ "${1:-}" = "--full" ]; then
    F=$T/full
    NL=/usr/sh-elf
    if [ ! -f $NL/lib/m2/libc.a ] || [ ! -f $NL/include/stdio.h ]; then
        echo "build-gxx.sh: newlib が無い ($NL/lib/m2/libc.a)。libnewlib-sh-elf-dev を入れる" >&2
        exit 1
    fi
    fetch_src
    # newlib (m2) を、このコンパイラが探す場所 (<prefix>/sh-elf/include、/lib) に写す
    mkdir -p "$F/install/sh-elf/lib" "$F/build"
    rm -rf "$F/install/sh-elf/include"
    cp -a $NL/include "$F/install/sh-elf/include"
    cp -a $NL/lib/m2/. "$F/install/sh-elf/lib/"
    cd "$F/build"
    [ -f Makefile ] || ../../src/gcc-$V/configure --target=sh-elf --prefix="$F/install" \
        --with-cpu=m2 --with-endian=big --with-multilib-list= \
        --enable-languages=c,c++ --with-newlib --disable-threads --disable-shared --disable-tls \
        --disable-gdb --disable-libcc1 --disable-nls --disable-libssp --disable-libgomp \
        --disable-libquadmath --disable-libstdcxx-pch --disable-libstdcxx-verbose \
        --with-as=/usr/bin/sh-elf-as --with-ld=/usr/bin/sh-elf-ld
    make -j"$(nproc)"
    make install
    echo "OK: $F/install/bin/sh-elf-g++ (--full)"
    exit 0
fi

HAVE=$(sh-elf-gcc -dumpfullversion 2>/dev/null || true)
if [ "$HAVE" != "$V" ]; then
    echo "build-gxx.sh: sh-elf-gcc の版 ($HAVE) が $V と違う。libgcc を借りるので版を揃えること" >&2
    echo "  (V=$HAVE に直して toolchain/ を消してから流し直す)" >&2
    exit 1
fi

fetch_src
mkdir -p "$T/build"
cd "$T/build"
[ -f Makefile ] || ../src/gcc-$V/configure --target=sh-elf --prefix="$T/install" \
    --enable-languages=c,c++ --with-newlib --disable-gdb --disable-libcc1 --disable-nls --disable-libssp \
    --with-as=/usr/bin/sh-elf-as --with-ld=/usr/bin/sh-elf-ld
make -j"$(nproc)" all-gcc
make install-gcc
echo "OK: $T/install/bin/sh-elf-g++"
