#!/usr/bin/env bash
# 호스트 도구를 전역 도구 폴더에 짓습니다(spec-50 SM2).
#   ./tools.sh [도구 ...]
# 엔진을 서브모듈로 문 앱 리포가 한 번 부릅니다(engine/scripts/tools.sh). 도구마다
#   $YERM_TOOLS_DIR/<도구>/<해시>/bin     (기본 $HOME/.yerm/tools)
# <해시> 는 그 도구가 실제로 읽은 엔진 파일로 정합니다(bin 옆 inputs.txt, cmake/YrTools.cmake). 적힌 입력이 이 엔진 체크아웃과 같으면
# 건너뛰므로 엔진 커밋이 다른 앱 리포끼리도 맞는 판을 나눠 씁니다. 빌드 트리는 지우고 bin 과 inputs.txt 만 남깁니다.
# 입력 기록이 ninja 의 헤더 의존을 읽으므로 Ninja 가 있어야 합니다.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
YERM_TOOLS_DIR="${YERM_TOOLS_DIR:-$HOME/.yerm/tools}"
echo "[tools] 폴더: $YERM_TOOLS_DIR"
command -v ninja >/dev/null 2>&1 || { echo "[tools] ninja 가 없습니다."; exit 1; }

tools=("$@")
[[ ${#tools[@]} -eq 0 ]] && tools=(yr_shaderc yr_fontbake yr_pack ktx yr_gltf yr_scripting)
for tool in "${tools[@]}"; do
    found="$(cmake -DYR_TOOLS_MODE=find -DYR_TOOL="$tool" -DYERM_TOOLS_DIR="$YERM_TOOLS_DIR" -P "$ROOT/cmake/YrTools.cmake" \
             | sed -n 's/^-- YR_TOOL_FOUND=//p')"
    if [[ -n "$found" ]]; then
        echo "[tools] $tool 그대로: $found"
        continue
    fi
    b="$YERM_TOOLS_DIR/$tool/_build"
    rm -rf "$b"
    echo "[tools] $tool 짓기"
    cmake -S "$ROOT/tools/$tool" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
    cmake --build "$b"
    cmake -DYR_TOOLS_MODE=record -DYR_TOOL="$tool" -DYR_BUILD="$b" -DYERM_TOOLS_DIR="$YERM_TOOLS_DIR" -P "$ROOT/cmake/YrTools.cmake"
    rm -rf "$b"
done
echo "[tools] OK"
