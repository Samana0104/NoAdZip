#!/bin/sh
# Makes an input that crashed a fuzzer as small as possible and keeps it in Fuzz/Regressions, where every run of ctest tries it again.
# Usage: Fuzz/Keep.sh <fuzzer> <crash file> <name>      The name says what was wrong, for example stream-longer-than-file.
# Do this before the error is fixed. Afterwards the input does not crash any more and cannot be made smaller.
set -e
cd "$(dirname "$0")/.."
name=$1
crash=$2
kept=Fuzz/Regressions/$name/$3
fuzzer=build/linux-fuzz/Fuzz/$name
if [ $# -ne 3 ] || [ ! -f "$crash" ] || [ -e "$kept" ]; then
    echo "usage: Fuzz/Keep.sh <fuzzer> <crash file> <new name>" >&2
    exit 2
fi
if "$fuzzer" -timeout=10 -rss_limit_mb=2048 "$crash" > /dev/null 2>&1; then
    echo "$crash does not crash $name" >&2
    exit 1
fi
mkdir -p "$(dirname "$kept")"
cp "$crash" "$kept"
# Ends with an error when it finds nothing smaller, which is fine.
"$fuzzer" -minimize_crash=1 -max_total_time=60 -timeout=10 -rss_limit_mb=2048 -exact_artifact_path="$kept" "$crash" > /dev/null 2>&1 || true
echo "$kept: $(wc -c < "$kept") bytes"
