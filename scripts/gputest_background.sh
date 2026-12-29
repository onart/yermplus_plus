#!/usr/bin/env bash
# background 블록(tests/gpu/block_background.cpp)을 android 기기에서 돌립니다: 앱을 HOME 키로 뒤로 보냈다가 다시 부릅니다. APK 는 먼저 빌드:
#   android/gradlew -p android assembleVulkanDebug assembleGles3Debug -Pyrgputest
#
#   ./gputest_background.sh [gles3|vulkan ...]      (기본 둘 다)
#
# 화면이 켜지고 잠금이 풀려 있어야 합니다. 기기가 여럿이면 ANDROID_SERIAL. 전체가 그 기기의 GPU 시험 잠금을 쥡니다(build/tools/yr_gpulock, 먼저
# 빌드되어 있어야 함). 종료 코드: 0 모두 통과, 1 실패가 있음. 로그는 build/gputest/background_android/logcat_<backend>.txt.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
command -v adb >/dev/null 2>&1 || { echo "[gputest_background] adb 가 PATH 에 없습니다."; exit 1; }
if [[ "${YR_GPULOCK_HELD:-}" != 1 ]]; then
    SERIAL="${ANDROID_SERIAL:-$(adb get-serialno 2>/dev/null | tr -d '\r')}"
    [[ -n "$SERIAL" ]] || { echo "[gputest_background] 기기가 없습니다."; exit 1; }
    exec "$ROOT/build/tools/yr_gpulock/bin/yr_gpulock" --lock-name "yerm_gpu_android_${SERIAL//:/_}" -- "$BASH" "$0" "$@"
fi
PKG=onart.yermplus.gputest
DEV=/sdcard/Android/data/$PKG/files/gputest
OUT="$ROOT/build/gputest/background_android"
export MSYS2_ARG_CONV_EXCL="/sdcard;/data;onart."
mkdir -p "$OUT"

# 로그에 $1 이 나오거나 앱이 끝날 때까지(최대 20초)
wait_log() {
    for _ in $(seq 100); do
        adb logcat -d -s yerm </dev/null | grep -qaF "$1" && return 0
        [[ -n "$(adb shell "cat $DEV/gputest_exit.txt 2>/dev/null" </dev/null)" ]] && return 1
        sleep 0.2
    done
    return 1
}

fails=0
for b in ${@:-vulkan gles3}; do
    adb install -r "$ROOT/android/app/build-gputest/outputs/apk/$b/debug/app-$b-debug.apk" >/dev/null || { echo "[gputest_background] $b 설치 실패"; fails=$((fails + 1)); continue; }
    adb shell "rm -rf $DEV; input keyevent KEYCODE_WAKEUP" </dev/null
    adb logcat -c </dev/null
    adb shell "am start -S -W -n $PKG/onart.yermplus.MainActivity --es yr_args '--block background --size 64x64 --frames 1'" </dev/null >/dev/null
    if wait_log "[background] waiting for the background"; then
        adb shell "input keyevent KEYCODE_HOME" </dev/null
        # 가려진 동안의 검사가 실패해도 다시 부름 — single-top 이라 있던 액티비티가 앞으로 옴(새로 띄우지 않음)
        wait_log "[background] waiting for the return" \
            && adb shell "am start --activity-single-top -n $PKG/onart.yermplus.MainActivity" </dev/null >/dev/null
    fi
    code=""
    for _ in $(seq 60); do
        code="$(adb shell "cat $DEV/gputest_exit.txt 2>/dev/null" </dev/null | tr -d '\r')"
        [[ -n "$code" ]] && break
        sleep 0.5
    done
    adb logcat -d -s yerm </dev/null > "$OUT/logcat_$b.txt"
    adb shell "am force-stop $PKG" </dev/null
    grep -aoE '\[background\].*|surface (lost|attached).*' "$OUT/logcat_$b.txt"
    echo "[gputest_background] $b: ${code:-시간 넘김}"
    [[ "${code%%$'\n'*}" == 0 ]] || fails=$((fails + 1))
done
exit $((fails > 0))
