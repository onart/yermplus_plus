#!/usr/bin/env bash
# Published<T> (spec-36 publish pointer) under ThreadSanitizer. Linux (WSL) g++ / clang++.
#   ./build.sh            tsan release (-DNDEBUG), then tsan debug (NDEBUG off)
#   ./build.sh release    tsan release only
#   ./build.sh debug      tsan debug only
# From Windows: wsl.exe -d Ubuntu -- bash tests/unit/published/build.sh   (run from the repo root, path under /mnt/c)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
CXX="${CXX:-g++}"
MODES="${1:-release debug}"
for MODE in $MODES; do
    OUT="$HOME/.cache/yr_unit/published/tsan-$MODE"   # Linux side (fast, outside /mnt/c)
    mkdir -p "$OUT"
    FLAGS="-std=c++17 -Wall -Wextra -Werror -fno-exceptions -fsanitize=thread -g -O1 -pthread -DYR_NO_LOG -I$ROOT/src/core"
    SRCS="$HERE/test_published.cpp $ROOT/src/core/yr_published.cpp"
    if [ "$MODE" = "release" ]; then
        FLAGS="$FLAGS -DNDEBUG"
    else
        :
    fi
    echo "== tsan $MODE ($CXX)"
    $CXX $FLAGS -o "$OUT/test_published" $SRCS
    # setarch -R: TSan 은 커널의 높은 ASLR 엔트로피(WSL 6.x)와 부딪혀 "unexpected memory mapping" 으로 멈춤 — 실행만 ASLR 끔
    TSAN_OPTIONS="halt_on_error=1 second_deadlock_stack=1" setarch "$(uname -m)" -R "$OUT/test_published"
done
