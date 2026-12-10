#!/usr/bin/env bash
# GPU 시험 블록 하나를 WebGL2·WebGPU 에서 두 번씩 돌리고 이미지를 비교합니다(spec-04n G8d). 시험 페이지는 빌드하지 않습니다 — 먼저:
#   cmake --build build/web-debug --target yerm_gputest_webgl yerm_gputest_webgpu
#
#   ./gputest_web.sh <block> [WxH] [frames] [Debug|Release]
#
# 실행마다 scripts/gputest_server.py 가 페이지를 내주고 기본 브라우저로 열어 이미지를 POST 로 받습니다. 브라우저는 가려진 탭의
# requestAnimationFrame 을 멈추므로 시험 동안 탭을 앞에 두십시오. YR_GPUTEST_NO_OPEN=1 이면 주소만 찍고 기다립니다.
# 출력: build/gputest/<block>_<WxH>_web/run1·run2 와 diff_*.png.
# 확인: 실행마다 종료 코드 0, run2 = run1(정확히), build/gputest/<block>_<WxH>/run1 에 PC vulkan 결과(gputest.bat·.sh)가 있으면 그것과 비교.
# 그 비교의 허용 차(환경 변수): YR_GPUTEST_TOL(색, 기본 0), YR_GPUTEST_DEPTH_TOL(깊이, 기본 0.000001 — WebGL 은 깊이를 z_ndc = 2d - 1 로
# 넣어 D24 값이 한 단계 움직임), YR_GPUTEST_ALLOW(넘어도 되는 픽셀, 기본 0). 블록 기본값: shadow 색 2·픽셀 1(Windows 의 WebGPU 는
# D3D12 위에서 돌아 같은 검정 픽셀을 그림).
# 종료 코드: 0 모두 통과, 1 실패가 있음.
# 실행 전체가 GPU 시험 잠금을 쥡니다(spec-04p G8f, build/tools/yr_gpulock, 없으면 빌드). YR_GPUTEST_LOCK_ARGS 로 --lock-timeout N(기본 600)·--no-wait 를 넘깁니다.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BLOCK="${1:-}"
SIZE="${2:-640x360}"
FRAMES="${3:-10}"
CONFIG="${4:-Debug}"
cfg="${CONFIG,,}"

if [[ -z "$BLOCK" || "$BLOCK" == -h || "$BLOCK" == --help ]]; then
    echo "  ./gputest_web.sh <block> [WxH] [frames] [Debug|Release]"
    exit 1
fi
[[ "$cfg" == debug || "$cfg" == release ]] || { echo "[gputest_web] 구성은 Debug 또는 Release 입니다: $CONFIG"; exit 1; }
# 실제로 도는 것을 고릅니다(Windows 의 python3 는 스토어 안내 스텁일 수 있음).
PY=""
for c in python3 python; do
    if command -v "$c" >/dev/null 2>&1 && "$c" -c "import sys" >/dev/null 2>&1; then PY="$c"; break; fi
done
[[ -n "$PY" ]] || { echo "[gputest_web] python 이 필요합니다."; exit 1; }

# 블록 기본값은 tests/suite.tsv(spec-23 TR), 깊이 0 은 여기서 0.000001(WebGL 깊이 한 단계).
source "$ROOT/scripts/_suite_tol.sh"; suite_tol "$BLOCK"
[[ "$SUITE_DTOL" == 0 ]] && SUITE_DTOL=0.000001
TOL="${YR_GPUTEST_TOL:-$SUITE_TOL}"
DTOL="${YR_GPUTEST_DEPTH_TOL:-$SUITE_DTOL}"
ALLOW="${YR_GPUTEST_ALLOW:-$SUITE_ALLOW}"
PORT="${YR_GPUTEST_PORT:-8792}"
OPEN=(--open); [[ -n "${YR_GPUTEST_NO_OPEN:-}" ]] && OPEN=()

BIN="$ROOT/build/web-$cfg/bin/$CONFIG"
OUT="$ROOT/build/gputest/${BLOCK}_${SIZE}_web"
# YR_GPUTEST_APP=gputest_wait 면 대기 꼴 시험 앱 yerm_gputest_wait_<b> 를 돌립니다(spec-49 EL4, YR_WAIT_LOOP — waitloop 블록만).
APP="${YR_GPUTEST_APP:-gputest}"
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

# GPU 시험 상호 배제(spec-04p G8f, spec-23 TR): 브라우저 쪽 앱은 잠금을 모르므로 나머지를 yr_gpulock 으로 감쌉니다
# (데스크톱 잠금 yerm_gpu_test 를 공유로 — 동작 시험끼리 함께, 성능 측정만 막음). YR_GPUTEST_LOCK_ARGS 를 그대로 넘깁니다(--lock-timeout N 기본 600 · --no-wait).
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
    exec "$LOCK" --lock-shared ${YR_GPUTEST_LOCK_ARGS:-} -- "$BASH" "${BASH_SOURCE[0]}" "$@"
fi

rm -rf "$OUT"
mkdir -p "$OUT/run1" "$OUT/run2"
fails=0

echo "---------------------------------------------------------------- $BLOCK $SIZE frames $FRAMES [$CONFIG]"
for b in webgl webgpu; do
    if [[ ! -f "$BIN/yerm_${APP}_$b.html" ]]; then echo "[gputest_web] 빌드되지 않음: $BIN/yerm_${APP}_$b.html"; fails=$((fails + 1)); continue; fi
    for r in run1 run2; do
        echo "$b $r"
        "$PY" "$ROOT/scripts/gputest_server.py" --root "$BIN" --page "yerm_${APP}_$b.html" \
            --args "--block $BLOCK --size $SIZE --frames $FRAMES" --out "$OUT/$r" --port "$PORT" "${OPEN[@]}" \
            || { echo "[gputest_web] $b $r 실패"; fails=$((fails + 1)); }
    done
done

echo "---------------------------------------------------------------- 결정성 (run2 vs run1, 정확히)"
for f in "$OUT"/run1/*.yrimg; do
    [[ -e "$f" ]] || continue
    n="$(basename "$f")"
    line="$("$CMP" "$f" "$OUT/run2/$n" --show 0)" || fails=$((fails + 1))
    echo "${n%.yrimg}: $line"
done

if compgen -G "$REF/${BLOCK}_vulkan_*.yrimg" >/dev/null; then
    echo "---------------------------------------------------------------- 웹 vs PC vulkan (허용 $TOL, 깊이 $DTOL, 픽셀 $ALLOW)"
    for f in "$REF/${BLOCK}_vulkan_"*.yrimg; do
        n="$(basename "$f")"
        for b in webgl webgpu; do
            other="${n/_vulkan_/_${b}_}"
            t="$TOL"; [[ "$n" == *_depth* ]] && t="$DTOL"
            if [[ ! -f "$OUT/run1/$other" ]]; then echo "$other: 없음"; fails=$((fails + 1)); continue; fi
            res="$("$CMP" "$f" "$OUT/run1/$other" --tol "$t" --allow "$ALLOW" --show 3 --diff "$OUT/diff_${other%.yrimg}.png")" || fails=$((fails + 1))
            echo "$other: $res"
        done
    done
else
    echo "---------------------------------------------------------------- $REF 에 PC vulkan 결과가 없어 비교를 건너뜀(gputest.bat·.sh 먼저)"
fi

echo "----------------------------------------------------------------"
if [[ $fails -eq 0 ]]; then echo "[gputest_web] $BLOCK $SIZE: OK"; exit 0; fi
echo "[gputest_web] $BLOCK $SIZE: 실패 $fails"
exit 1
