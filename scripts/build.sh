#!/usr/bin/env bash
# 타겟 하나를 빌드합니다.
#   ./build.sh <target> [Debug|Release]
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/scripts/_targets.sh"

TARGET="${1:-}"
CONFIG="${2:-Debug}"
cfg="${CONFIG,,}"   # 프리셋 이름은 소문자입니다

usage() {
    cat <<USAGE

  ./build.sh <target> [Debug|Release]

  linux   : ${YR_TARGETS_LINUX}
  web     : ${YR_TARGETS_WEB}
  android : ${YR_TARGETS_ANDROID}

  linux- 접두사는 생략할 수 있습니다. 전부 빌드하려면 build_all.sh 를 쓰십시오.

USAGE
    exit 1
}

[[ -z "$TARGET" || "$TARGET" == -h || "$TARGET" == --help ]] && usage
[[ "$TARGET" == linux-* || "$TARGET" == web-* || "$TARGET" == android-* ]] || TARGET="linux-$TARGET"
[[ " $YR_TARGETS_ALL " == *" $TARGET "* ]] || { echo "[build] 알 수 없는 타겟입니다: $TARGET"; usage; }

# 셰이더 도구(tools/yr_shaderc)·글꼴 굽는 도구(tools/yr_fontbake)·팩 도구(tools/yr_pack)·KTX2 도구(tools/ktx, KTX-Software 를 내려받아 빌드)·glTF 가져오기 도구(tools/yr_gltf)·
# 굽는 스크립트 생성기(tools/yr_scripting, spec-37)는
# 호스트 실행 파일이라 엔진과 따로 빌드합니다.
# 어느 타겟이든 굽기에 쓰므로 먼저 만듭니다(바뀐 게 없으면 금방 끝남).
for tool in yr_shaderc yr_fontbake yr_pack ktx yr_gltf yr_scripting; do
    tool_build="$ROOT/build/tools/$tool"
    if [[ ! -f "$tool_build/CMakeCache.txt" ]]; then
        gen=()
        command -v ninja >/dev/null 2>&1 && gen=(-G Ninja)
        cmake -S "$ROOT/tools/$tool" -B "$tool_build" "${gen[@]}"
    fi
    cmake --build "$tool_build" --config Release
done

case "$TARGET" in
linux-*)
    backend="${TARGET#linux-}"
    # 프리셋은 제너레이터를 비워 둡니다. 여기서 구성할 때는 ninja 가 있으면 Ninja(병렬)를, 없거나 CMAKE_GENERATOR 가 있으면 CMake 의 선택을 씁니다.
    # 이미 구성한 폴더는 그 제너레이터 그대로입니다.
    gen=()
    [[ -z "${CMAKE_GENERATOR:-}" ]] && command -v ninja >/dev/null 2>&1 && gen=(-G Ninja)
    [[ -f "$ROOT/build/linux-$cfg/CMakeCache.txt" ]] || cmake --preset "linux-$cfg" "${gen[@]}"
    cmake --build "$ROOT/build/linux-$cfg" --config "$CONFIG" --target "yerm_${backend}"
    echo "[build] OK  $ROOT/build/linux-$cfg/bin/$CONFIG/yerm_${backend}"
    ;;
web-*)
    backend="${TARGET#web-}"
    if [[ -z "${EMSDK:-}" ]]; then
        echo "[build] EMSDK가 설정되지 않았습니다. emsdk_env.sh를 먼저 source 하십시오."; exit 1
    fi
    [[ -f "$ROOT/build/web-$cfg/CMakeCache.txt" ]] || cmake --preset "web-$cfg"
    cmake --build "$ROOT/build/web-$cfg" --config "$CONFIG" --target "yerm_${backend}"
    echo "[build] OK  $ROOT/build/web-$cfg/bin/$CONFIG/yerm_${backend}.html"
    ;;
android-*)
    backend="${TARGET#android-}"
    case "$backend" in
        vulkan) flavor=Vulkan ;;
        gles3)  flavor=Gles3 ;;
    esac
    ( cd "$ROOT/android" && ./gradlew "assemble${flavor}${CONFIG}" --console=plain )
    echo "[build] OK  $ROOT/android/app/build/outputs/apk/$backend/${CONFIG,,}"  # gradle은 config를 소문자로 씁니다
    ;;
esac
