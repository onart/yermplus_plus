# 시험 블록 하나의 기본 허용 차를 tests/suite.tsv 에서 읽음(spec-23 TR — 허용 차의 자리는 suite 하나).
#   source "$(dirname "${BASH_SOURCE[0]}")/_suite_tol.sh"; suite_tol <block>
# kind 가 gpu 이고 name 이 <block> 인 줄의 tol·depth_tol·allow(5·6·7 칸)를 SUITE_TOL·SUITE_DTOL·SUITE_ALLOW 에 넣음(줄이 없으면 0).
suite_tol() {
    SUITE_TOL=0; SUITE_DTOL=0; SUITE_ALLOW=0
    local f
    f="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)/tests/suite.tsv"
    local line
    line="$(awk -F'	' -v b="$1" '$1 == "gpu" && $2 == b { print $5, $6, $7; exit }' "$f")"
    [[ -n "$line" ]] && read -r SUITE_TOL SUITE_DTOL SUITE_ALLOW <<< "$line"
    return 0
}
