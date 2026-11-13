#!/usr/bin/env bash
# GPU 시험 블록 하나를 android Vulkan·GLES3 에서 두 번씩 돌리고 이미지를 비교합니다(spec-04n G8d). APK 는 빌드하지 않습니다 — 먼저:
#   android/gradlew -p android assembleVulkanDebug assembleGles3Debug -Pyrgputest     (산출물 android/app/build-gputest/)
#
#   ./gputest_android.sh <block> [WxH] [frames] [Debug|Release]
#
# 실행마다: 이전 결과를 지우고 → am start -S(인텐트 extra yr_args) → 앱이 gputest_exit.txt 를 남길 때까지 기다림(YR_GPUTEST_TIMEOUT 초,
# 기본 120) → 앱 외부 파일 폴더의 gputest/ 를 adb pull → am force-stop. 화면이 꺼지고 잠겨 있어도 됩니다(틀은 화면 노드가 없어 표면을 잃어도 루프가 돎, S23, spec-04o G8e).
# 출력: build/gputest/<block>_<WxH>_android/run1·run2 와 diff_*.png.
# 확인: 실행마다 종료 코드 0, run2 = run1(정확히), build/gputest/<block>_<WxH>/run1 에 PC vulkan 결과가 있으면 그것과 비교
# (허용 차는 gputest_web 과 같은 변수·기본값. 기기 GPU 가 달라 기본값은 아직 실측 전입니다).
# 기기가 여럿이면 ANDROID_SERIAL 로 고르십시오. 종료 코드: 0 모두 통과, 1 실패가 있음.
# YR_GPUTEST_ENV="NAME=VALUE [NAME=VALUE ...]" 는 쌍마다 앱에 --env 로 넘깁니다(그래픽스 시작 전에 둠 — 예 YR_LIGHT_CLUSTERS=1·YR_CHAIN_UNMERGED=1).
# 실행마다 adb logcat -s yerm(블록 출력, YR_LOG)을 <run>/logcat_<backend>.txt 로 남깁니다.
# 실행 전체가 GPU 시험 잠금을 쥡니다(spec-04p G8f, build/tools/yr_gpulock, 없으면 빌드). YR_GPUTEST_LOCK_ARGS 로 --lock-timeout N(기본 600)·--no-wait·--no-lock 을 넘깁니다.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BLOCK="${1:-}"
SIZE="${2:-640x360}"
FRAMES="${3:-10}"
CONFIG="${4:-Debug}"
cfg="${CONFIG,,}"

if [[ -z "$BLOCK" || "$BLOCK" == -h || "$BLOCK" == --help ]]; then
    echo "  ./gputest_android.sh <block> [WxH] [frames] [Debug|Release]"
    exit 1
fi
[[ "$cfg" == debug || "$cfg" == release ]] || { echo "[gputest_android] 구성은 Debug 또는 Release 입니다: $CONFIG"; exit 1; }
command -v adb >/dev/null 2>&1 || { echo "[gputest_android] adb 가 PATH 에 없습니다."; exit 1; }
# Git Bash(MSYS)는 /sdcard·/data 로 시작하는 인자를 Windows 경로로 바꿔 adb pull 이 깨짐 — 기기 경로만 변환에서 뺌
# (MSYS_NO_PATHCONV 는 yr_imgcmp 에 넘기는 /c/ 경로까지 막아 안 됨). 다른 셸에선 아무 효과 없음.
export MSYS2_ARG_CONV_EXCL="${MSYS2_ARG_CONV_EXCL:+$MSYS2_ARG_CONV_EXCL;}/sdcard;/data"

dtol=0; dallow=0
[[ "$BLOCK" == shadow ]] && { dtol=2; dallow=1; }
[[ "$BLOCK" == glyph ]] && { dtol=8; }   # SDF 경계의 fwidth 차(gputest.sh)
[[ "$BLOCK" == ui ]] && { dtol=8; }      # glyph 와 같은 SDF 경계 + 클립 경계 덮임(fwidth)
[[ "$BLOCK" == sprite ]] && { dtol=1; }  # S23 이 반투명·알파 128 픽셀을 windows vulkan 과 한 단계 다르게 반올림
# S23 의 조명·톤 매핑 부동소수 반올림이 windows vulkan 과 다름(2026-11-08 측정)
[[ "$BLOCK" == subpass || "$BLOCK" == deferred ]] && { dtol=1; }
[[ "$BLOCK" == lighting_tm || "$BLOCK" == deferred_tm ]] && { dtol=3; }
[[ "$BLOCK" == lighting ]] && { dtol=0.01; }
[[ "$BLOCK" == gbuffer ]] && { dtol=0.04; }
# S23 대 windows vulkan(2026-11-13 측정): Lit TONEMAPPED 구 가장자리(최대 8), 장·MSAA 반올림(최대 1),
# 광선 그림자 마스크 HDR f32(rtmask 최대 0.0017, rtmaskpath 는 0.01 넘는 가장자리 픽셀 3~75)
[[ "$BLOCK" == mesh || "$BLOCK" == mesh_flat || "$BLOCK" == mesh_expand || "$BLOCK" == datamesh ]] && { dtol=8; }
[[ "$BLOCK" == stage || "$BLOCK" == msaa || "$BLOCK" == msaaresolve ]] && { dtol=1; }
[[ "$BLOCK" == rtmask ]] && { dtol=0.002; }
[[ "$BLOCK" == rtmaskpath ]] && { dtol=0.01; dallow=100; }
TOL="${YR_GPUTEST_TOL:-$dtol}"
DTOL="${YR_GPUTEST_DEPTH_TOL:-0.000001}"
ALLOW="${YR_GPUTEST_ALLOW:-$dallow}"
TIMEOUT="${YR_GPUTEST_TIMEOUT:-120}"

PKG=onart.yermplus.gputest
DEV="/sdcard/Android/data/$PKG/files/gputest"
OUT="$ROOT/build/gputest/${BLOCK}_${SIZE}_android"
REF="$ROOT/build/gputest/${BLOCK}_${SIZE}/run1"

CMP="$ROOT/build/tools/yr_imgcmp/bin/yr_imgcmp"
[[ -f "$CMP.exe" ]] && CMP="$CMP.exe"
if [[ ! -x "$CMP" ]]; then
    tb="$ROOT/build/tools/yr_imgcmp"
    if [[ ! -f "$tb/CMakeCache.txt" ]]; then
        gen=(); command -v ninja >/dev/null 2>&1 && gen=(-G Ninja)
        cmake -S "$ROOT/tools/yr_imgcmp" -B "$tb" "${gen[@]}" || exit 1
    fi
    cmake --build "$tb" --config Release || exit 1
    CMP="$ROOT/build/tools/yr_imgcmp/bin/yr_imgcmp"
    [[ -f "$CMP.exe" ]] && CMP="$CMP.exe"
fi

# GPU 시험 상호 배제(spec-04p G8f): 기기 쪽 앱은 잠금을 모르므로 나머지를 yr_gpulock 으로 감쌉니다(데스크톱 시험 앱과 같은 잠금 yerm_gpu_test).
# YR_GPUTEST_LOCK_ARGS 를 그대로 넘깁니다(--lock-timeout N 기본 600 · --no-wait · --no-lock).
if [[ "${YR_GPULOCK_HELD:-}" != 1 ]]; then
    LOCK="$ROOT/build/tools/yr_gpulock/bin/yr_gpulock"
    [[ -f "$LOCK.exe" ]] && LOCK="$LOCK.exe"
    if [[ ! -x "$LOCK" ]]; then
        tb="$ROOT/build/tools/yr_gpulock"
        if [[ ! -f "$tb/CMakeCache.txt" ]]; then
            gen=(); command -v ninja >/dev/null 2>&1 && gen=(-G Ninja)
            cmake -S "$ROOT/tools/yr_gpulock" -B "$tb" "${gen[@]}" || exit 1
        fi
        cmake --build "$tb" --config Release || exit 1
        LOCK="$ROOT/build/tools/yr_gpulock/bin/yr_gpulock"
        [[ -f "$LOCK.exe" ]] && LOCK="$LOCK.exe"
    fi
    # shellcheck disable=SC2086
    exec "$LOCK" ${YR_GPUTEST_LOCK_ARGS:-} -- "$BASH" "${BASH_SOURCE[0]}" "$@"
fi

rm -rf "$OUT"
mkdir -p "$OUT/run1" "$OUT/run2"
fails=0

extra=""
for e in ${YR_GPUTEST_ENV:-}; do extra="$extra --env $e"; done
echo "---------------------------------------------------------------- $BLOCK $SIZE frames $FRAMES [$CONFIG]$extra"
for b in vulkan gles3; do
    apk="$ROOT/android/app/build-gputest/outputs/apk/$b/$cfg/app-$b-$cfg.apk"
    if [[ ! -f "$apk" ]]; then echo "[gputest_android] 빌드되지 않음: $apk"; fails=$((fails + 1)); continue; fi
    adb install -r "$apk" >/dev/null || { echo "[gputest_android] $b 설치 실패"; fails=$((fails + 1)); continue; }
    for r in run1 run2; do
        adb shell "rm -rf $DEV" >/dev/null 2>&1
        adb logcat -c >/dev/null 2>&1
        adb shell "am start -S -W -n $PKG/onart.yermplus.MainActivity --es yr_args '--block $BLOCK --size $SIZE --frames $FRAMES$extra'" >/dev/null
        code=""
        for ((t = 0; t < TIMEOUT; ++t)); do
            code="$(adb shell "cat $DEV/gputest_exit.txt 2>/dev/null" | head -1 | tr -d '\r')"
            [[ -n "$code" ]] && break
            sleep 1
        done
        if [[ -z "$code" ]]; then
            echo "$b $r: 시간 넘김(${TIMEOUT}초) - 앱이 죽었는지 adb logcat -s yerm 으로 보십시오"
            fails=$((fails + 1))
        else
            adb shell "sed -n 2p $DEV/gputest_exit.txt" | tr -d '\r' | sed "s/^/$r /"
            adb pull "$DEV/." "$OUT/$r" >/dev/null || { echo "[gputest_android] $b $r pull 실패"; fails=$((fails + 1)); }
            adb logcat -d -s yerm > "$OUT/$r/logcat_$b.txt" 2>/dev/null
            [[ "$code" == 0 ]] || { echo "[gputest_android] $b $r 종료 코드 $code"; fails=$((fails + 1)); }
        fi
        adb shell "am force-stop $PKG" >/dev/null 2>&1
    done
done
rm -f "$OUT"/run*/gputest_exit.txt

echo "---------------------------------------------------------------- 결정성 (run2 vs run1, 정확히)"
for f in "$OUT"/run1/*.yrimg; do
    [[ -e "$f" ]] || continue
    n="$(basename "$f")"
    line="$("$CMP" "$f" "$OUT/run2/$n" --show 0)" || fails=$((fails + 1))
    echo "${n%.yrimg}: $line"
done

if compgen -G "$REF/${BLOCK}_vulkan_*.yrimg" >/dev/null; then
    echo "---------------------------------------------------------------- android vs PC vulkan (허용 $TOL, 깊이 $DTOL, 픽셀 $ALLOW)"
    for f in "$REF/${BLOCK}_vulkan_"*.yrimg; do
        n="$(basename "$f")"
        # 파일 이름의 backendName(): android Vulkan 은 vulkan(PC 와 같음), GLES3 은 opengles3
        for b in vulkan opengles3; do
            other="${n/_vulkan_/_${b}_}"
            t="$TOL"; [[ "$n" == *_depth* ]] && t="$DTOL"
            if [[ ! -f "$OUT/run1/$other" ]]; then echo "$other: 없음"; fails=$((fails + 1)); continue; fi
            res="$("$CMP" "$f" "$OUT/run1/$other" --tol "$t" --allow "$ALLOW" --show 3 --diff "$OUT/diff_${b}_${other%.yrimg}.png")" || fails=$((fails + 1))
            echo "android $other: $res"
        done
    done
else
    echo "---------------------------------------------------------------- $REF 에 PC vulkan 결과가 없어 비교를 건너뜀(gputest.bat·.sh 먼저)"
fi

echo "----------------------------------------------------------------"
if [[ $fails -eq 0 ]]; then echo "[gputest_android] $BLOCK $SIZE: OK"; exit 0; fi
echo "[gputest_android] $BLOCK $SIZE: 실패 $fails"
exit 1
