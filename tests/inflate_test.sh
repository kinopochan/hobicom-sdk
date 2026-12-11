#!/bin/sh
# inflate_test.sh -- lib/inflate.c を PC で試す (中身は tests/inflate_test.c)。zlib が要る。
#   tests/inflate_test.sh [作業用ディレクトリ]
set -e
cd "$(dirname "$0")/.."
W=${1:-${TMPDIR:-/tmp}/inflate_test}
mkdir -p "$W"
gcc -O2 -Wall -Wextra -I lib -o "$W/inflate_test" tests/inflate_test.c lib/inflate.c -lz
"$W/inflate_test"
echo "== AddressSanitizer / UBSan で組んでもう一度"
gcc -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -I lib \
    -o "$W/inflate_test_san" tests/inflate_test.c lib/inflate.c -lz
ASAN_OPTIONS=detect_leaks=0 "$W/inflate_test_san"
