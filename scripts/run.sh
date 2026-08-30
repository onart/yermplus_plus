#!/usr/bin/env bash
# 타겟 하나를 실행합니다. 빌드는 하지 않습니다.
#   ./run.sh <target> [Debug|Release]
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/scripts/_targets.sh"

TARGET="${1:-}"
CONFIG="${2:-Debug}"
cfg="${CONFIG,,}"   # 프리셋 이름은 소문자입니다
PORT="${YR_WEB_PORT:-8791}"

usage() {
    cat <<USAGE

  ./run.sh <target> [Debug|Release]

  linux   : ${YR_TARGETS_LINUX}    실행 파일을 바로 띄웁니다
  web     : ${YR_TARGETS_WEB}      로컬 서버를 띄우고 브라우저를 엽니다
  android : ${YR_TARGETS_ANDROID}  adb로 설치·실행하고 logcat을 붙입니다

USAGE
    exit 1
}

[[ -z "$TARGET" || "$TARGET" == -h || "$TARGET" == --help ]] && usage
[[ "$TARGET" == linux-* || "$TARGET" == web-* || "$TARGET" == android-* ]] || TARGET="linux-$TARGET"

case "$TARGET" in
linux-*)
    exe="$ROOT/build/linux-$cfg/bin/$CONFIG/yerm_${TARGET#linux-}"
    [[ -x "$exe" ]] || { echo "[run] 실행 파일이 없습니다: $exe"; echo "[run] 먼저 ./build.sh $TARGET $CONFIG 을 실행하십시오."; exit 1; }
    exec "$exe"
    ;;
web-*)
    backend="${TARGET#web-}"
    dir="$ROOT/build/web-$cfg/bin/$CONFIG"
    [[ -f "$dir/yerm_${backend}.html" ]] || { echo "[run] 산출물이 없습니다: $dir/yerm_${backend}.html"; exit 1; }
    url="http://localhost:$PORT/yerm_${backend}.html"
    echo "[run] $url  (Ctrl+C 로 종료)"
    ( command -v xdg-open >/dev/null && xdg-open "$url" || command -v open >/dev/null && open "$url" ) >/dev/null 2>&1 &
    exec python3 -m http.server "$PORT" --bind 127.0.0.1 --directory "$dir"
    ;;
android-*)
    backend="${TARGET#android-}"
    apk=$(find "$ROOT/android/app/build/outputs/apk/$backend" -name '*.apk' 2>/dev/null | head -1)
    [[ -n "$apk" ]] || { echo "[run] APK가 없습니다. 먼저 ./build.sh $TARGET $CONFIG 을 실행하십시오."; exit 1; }
    echo "[run] install $apk"
    adb install -r "$apk"
    adb shell am start -n onart.yermplus/onart.yermplus.MainActivity
    echo "[run] logcat (Ctrl+C 로 종료)"
    exec adb logcat -s yerm
    ;;
*)
    usage
    ;;
esac
