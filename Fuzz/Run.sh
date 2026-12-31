#!/bin/sh
# Searches with one fuzzer for longer than ctest does. What it learns stays in build/corpus, so the next run goes on from there.
# Usage: Fuzz/Run.sh <fuzzer> [seconds]      Example: Fuzz/Run.sh NInflateFuzz 600
# A crash leaves a file in build/crashes. Fuzz/Run.sh <fuzzer> <file> runs it again.
set -e
cd "$(dirname "$0")/.."
name=$1
argument=${2:-600}
fuzzer=build/linux-fuzz/Fuzz/$name
export UBSAN_OPTIONS=print_stacktrace=1
if [ -f "$argument" ]; then
    exec "$fuzzer" -timeout=10 "$argument"
fi
mkdir -p "build/corpus/$name" build/crashes
build/linux-fuzz/Fuzz/NSeedMaker build/linux-fuzz/Fuzz/Seeds
exec "$fuzzer" -max_total_time="$argument" -timeout=10 -rss_limit_mb=2048 -artifact_prefix="build/crashes/$name-" \
    "build/corpus/$name" "build/linux-fuzz/Fuzz/Seeds/$name"
