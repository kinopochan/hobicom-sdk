#!/bin/sh
# tga_test.sh -- lib/tga.c の書き出しを PC で試す (中身は tests/tga_test.c)。
#   tests/tga_test.sh [作業用ディレクトリ]
set -e
cd "$(dirname "$0")/.."
W=${1:-${TMPDIR:-/tmp}/tga_test}
mkdir -p "$W"
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -I lib \
    -o "$W/tga_test" tests/tga_test.c lib/tga.c
ASAN_OPTIONS=detect_leaks=0 "$W/tga_test"
