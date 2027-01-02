#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p build-host/qa
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export LLVM_PROFILE_FILE="$work/%m-%p.profraw"
cmake -S tests/unit -B "$work" -DCMAKE_C_COMPILER=clang -DOPENSAFETY_QA=ON \
    -DCMAKE_C_FLAGS="-O0 -fprofile-instr-generate -fcoverage-mapping -fcoverage-mcdc"
cmake --build "$work" --parallel
ctest --test-dir "$work" --no-tests=error --output-on-failure
objects=()
for binary in "$work"/test_*; do
    if [[ "$binary" != "$work/test_ivt" ]]; then objects+=(-object "$binary"); fi
done
llvm=()
if [[ $(uname) == Darwin ]]; then llvm=(xcrun); fi
"${llvm[@]}" llvm-profdata merge -sparse "$work"/*.profraw -o "$work/merged.profdata"
"${llvm[@]}" llvm-cov report -show-mcdc-summary "$work/test_ivt" "${objects[@]}" \
    -instr-profile="$work/merged.profdata" -ignore-filename-regex='tests/unit/' \
    | tee build-host/qa/coverage.txt
# Require nonempty line, branch and MC/DC counters, and zero misses.
awk '$1 == "TOTAL" && NF == 16 && $8 >= 965 && $9 == 0 && $11 >= 418 && $12 == 0 && $14 >= 131 && $15 == 0 {ok=1}
     END {exit !ok}' build-host/qa/coverage.txt
