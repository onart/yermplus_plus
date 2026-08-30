#!/usr/bin/env bash
# 이 머신에서 만들 수 있는 모든 타겟을 빌드하고 결과를 요약합니다.
#   ./build_all.sh [Debug|Release]
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/scripts/_targets.sh"
CONFIG="${1:-Debug}"

ok=(); fail=()
for t in $YR_TARGETS_ALL; do
    echo
    echo "================================================================ $t [$CONFIG]"
    if "$ROOT/scripts/build.sh" "$t" "$CONFIG"; then ok+=("$t"); else fail+=("$t"); fi
done

echo
echo "================================================================ 요약 [$CONFIG]"
[[ ${#ok[@]}   -gt 0 ]] && echo "  성공 : ${ok[*]}"
[[ ${#fail[@]} -gt 0 ]] && echo "  실패 : ${fail[*]}"
[[ ${#fail[@]} -gt 0 ]] && exit 1
exit 0
