#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT HUP INT TERM
cd "$WORK"
cat > worker <<'SH'
#!/bin/sh
if [ "$1" = search ]; then exec sleep 10; fi
printf '1706.03762\tFirst\tAuthor\t2017-06-01\tFirst abstract\n'
printf 'hep-th/9901001\tSecond\tAuthor\t1999-01-01\tSecond abstract\n'
exit 2
SH
chmod +x worker
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wno-unused-function -Wno-unused-variable -fno-omit-frame-pointer \
    -fsanitize=address,undefined -I"$ROOT/third_party/stb" "$ROOT/src/test/arxiv.c" -lm -o test
ASAN_OPTIONS=detect_leaks=1 ./test
python3 "$ROOT/src/test/arxiv.py"
