#!/usr/bin/env bash
# GPU 시험 블록 하나를 PC 백엔드마다 두 번 돌리고 이미지를 비교합니다(spec-04n G8c). 시험 앱은 빌드하지 않습니다 — 먼저:
#   cmake --build build/linux-debug --target yerm_gputest_vulkan yerm_gputest_gl3
#
#   ./gputest.sh <block> [WxH] [frames] [Debug|Release]
#
# 출력: build/gputest/<block>_<WxH>/run1·run2(이미지·로그)와 diff_*.png.
# 확인: 실행마다 종료 코드 0(블록 자기 검사 통과), run2 = run1(결정성, 정확히), 백엔드마다 run1 이 vulkan 의 run1 과 맞음.
# 백엔드 비교의 허용 차(환경 변수, 기본 0): YR_GPUTEST_TOL(색, 8비트 성분), YR_GPUTEST_DEPTH_TOL(깊이, float 절댓값),
# YR_GPUTEST_ALLOW(허용 차를 넘어도 되는 픽셀 수). 블록 기본값은 tests/suite.tsv(아래). 다른 곳의 실행 파일은 YR_GPUTEST_BIN(폴더)·YR_GPUTEST_BACKENDS("vulkan gl3")로.
# 시험 창은 숨깁니다(spec-04o G8e). 보려면 YR_GPUTEST_SHOW=1(실행에 --show 를 붙임).
# 종료 코드: 0 모두 통과, 1 실패가 있음.
# 시험 앱마다 도는 동안 GPU 시험 잠금을 쥐고 다른 GPU 시험을 기다립니다(spec-04p G8f). YR_GPUTEST_LOCK_ARGS 로 --lock-timeout N(기본 600)·--no-wait·--lock-shared 를 넘깁니다(기본 배타).
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BLOCK="${1:-}"
SIZE="${2:-640x360}"
FRAMES="${3:-10}"
CONFIG="${4:-Debug}"
cfg="${CONFIG,,}"

if [[ -z "$BLOCK" || "$BLOCK" == -h || "$BLOCK" == --help ]]; then
    echo "  ./gputest.sh <block> [WxH] [frames] [Debug|Release]   (블록 목록: yerm_gputest_vulkan --list)"
    exit 1
fi
[[ "$cfg" == debug || "$cfg" == release ]] || { echo "[gputest] 구성은 Debug 또는 Release 입니다: $CONFIG"; exit 1; }

# 블록 기본값(변수가 없을 때)은 tests/suite.tsv 의 그 gpu 줄 tol·depth_tol·allow(까닭은 note 칸, spec-23 TR).
source "$ROOT/scripts/_suite_tol.sh"; suite_tol "$BLOCK"
TOL="${YR_GPUTEST_TOL:-$SUITE_TOL}"
DTOL="${YR_GPUTEST_DEPTH_TOL:-$SUITE_DTOL}"
ALLOW="${YR_GPUTEST_ALLOW:-$SUITE_ALLOW}"
BIN="${YR_GPUTEST_BIN:-$ROOT/build/linux-$cfg/bin/$CONFIG}"
BACKENDS="${YR_GPUTEST_BACKENDS:-vulkan gl3}"
OUT="$ROOT/build/gputest/${BLOCK}_${SIZE}"
# YR_GPUTEST_APP=gputest_wait 면 대기 꼴 시험 앱 yerm_gputest_wait_<b> 를 돌립니다(spec-49 EL4, YR_WAIT_LOOP — waitloop 블록만).
APP="${YR_GPUTEST_APP:-gputest}"
SHOWARG=(); [[ "${YR_GPUTEST_SHOW:-}" == 1 ]] && SHOWARG=(--show)

# 백엔드 타깃 이름 → 파일 이름에 쓰는 backendName()
backend_name() { [[ "$1" == gl3 ]] && echo opengl3 || echo "$1"; }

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

rm -rf "$OUT"
mkdir -p "$OUT/run1" "$OUT/run2"
fails=0

echo "---------------------------------------------------------------- $BLOCK $SIZE frames $FRAMES [$CONFIG]"
for b in $BACKENDS; do
    exe="$BIN/yerm_${APP}_$b"
    [[ -f "$exe.exe" ]] && exe="$exe.exe"
    if [[ ! -f "$exe" ]]; then echo "[gputest] 빌드되지 않음: $exe"; fails=$((fails + 1)); continue; fi
    for r in run1 run2; do
        "$exe" --block "$BLOCK" --size "$SIZE" --frames "$FRAMES" --out "$OUT/$r" "${SHOWARG[@]}" ${YR_GPUTEST_LOCK_ARGS:-} > "$OUT/$r/$b.log" 2>&1
        rc=$?
        grep -h "exit=" "$OUT/$r/$b.log" | sed "s/^/$r /"
        if [[ $rc -ne 0 ]]; then echo "[gputest] $b $r 종료 코드 $rc, $OUT/$r/$b.log"; fails=$((fails + 1)); fi
    done
done

echo "---------------------------------------------------------------- 결정성 (run2 vs run1, 정확히)"
for f in "$OUT"/run1/*.yrimg; do
    [[ -e "$f" ]] || continue
    n="$(basename "$f")"
    line="$("$CMP" "$f" "$OUT/run2/$n" --show 0)" || fails=$((fails + 1))
    echo "${n%.yrimg}: $line"
done

ref="$(backend_name "${BACKENDS%% *}")"
echo "---------------------------------------------------------------- 백엔드 vs $ref (허용 $TOL, 깊이 $DTOL, 픽셀 $ALLOW)"
for f in "$OUT"/run1/"${BLOCK}_${ref}"_*.yrimg; do
    [[ -e "$f" ]] || continue
    n="$(basename "$f")"
    for b in ${BACKENDS#* }; do
        [[ "$b" == "${BACKENDS%% *}" ]] && continue
        other="${n/_${ref}_/_$(backend_name "$b")_}"
        t="$TOL"; [[ "$n" == *_depth* ]] && t="$DTOL"
        if [[ ! -f "$OUT/run1/$other" ]]; then echo "$other: 없음"; fails=$((fails + 1)); continue; fi
        res="$("$CMP" "$f" "$OUT/run1/$other" --tol "$t" --allow "$ALLOW" --show 3 --diff "$OUT/diff_${other%.yrimg}.png")" || fails=$((fails + 1))
        echo "$other: $res"
    done
done

echo "----------------------------------------------------------------"
if [[ $fails -eq 0 ]]; then echo "[gputest] $BLOCK $SIZE: OK"; exit 0; fi
echo "[gputest] $BLOCK $SIZE: 실패 $fails"
exit 1
