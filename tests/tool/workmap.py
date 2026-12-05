"""Work map generator test (spec-44 WM): scripts/workmap.py on a small fake STRUCTURE.txt and queue.md.

  A  testrec.load_structure reads `work` (several codes, several lines); an unknown field is still an error.
  B  queue: first status word (bold stripped, two-word "착수 가능", unknown -> '?' + warning), name cut, 선행 codes before '('
     (unknown code -> warning, dropped), a # cell that is not one code -> warning.
  C  cells: work G6 groups under G (G is a queue code) and S23 under S (the rule is the letter prefix only),
     unknown work code -> warning + own cell, nodes without work -> one "장부 없음" cell per section,
     queue items without nodes -> the last "코드 없음" column; column = section with most nodes (tie -> earlier).
  D  edges: node needs lifted to cells (self dropped, one per pair), 선행 edges only where no needs edge, multi-code node
     -> edges from each of its cells; levels: base at the bottom, a cycle is one level.
  E  branch-only nodes make their cell 진행 and are listed with the branch.
  F  CLI: --structure/--queue/--no-branches twice -> same bytes; the page carries the data.

  python tests/tool/workmap.py      Exit code 0 = all good. No build, no GPU.
"""

import json
import os
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import testrec  # noqa: E402
import workmap  # noqa: E402

FAILS = []
CHECKS = [0]


def check(ok, what):
    CHECKS[0] += 1
    if not ok:
        FAILS.append(what)
        print("FAIL", what)


STRUCTURE = """# fake
# ================================================================== 묶음 1: 바탕
node LOG
  what  log
  work  BASE
node MATH
  what  math
  needs LOG
  work  BASE
node NOWORK
  needs LOG
node TIE_A
  needs LOG
  work  T
# ================================================================== 묶음 2: 그래픽스
node GFX
  needs LOG MATH  # comment
  work  G
node GFX_COPY
  needs GFX
  work  G6
node GFX_MSAA
  needs GFX GFX_COPY
  work  G6 G7
  work  RT
node RT_A
  needs GFX RT_B
  work  RT
node RT_B
  needs RT_A
  work  RT
node DEVICE
  needs GFX
  work  S23
node ODD
  needs GFX
  work  ZZ9
# ================================================================== 묶음 3: 씬
node SCENE
  needs GFX
  work  S
node SCENE_X
  needs SCENE
  work  S
node SCENE_Y
  needs GFX
  work  RT
node TIE_B
  needs SCENE
  work  T
"""

QUEUE = """# 장부

| # | 항목 | 상태 | 착수문·스펙 | 선행 | 비고 |
|---|---|---|---|---|---|
| BASE | 바탕: 로그와 수학 | **끝** · 다 됨 | x | — | |
| G | 그래픽스(단계) | **진행** · 진행 중 | x | BASE | |
| G6 | 저수준 접근 — 길게 | **끝** | x | G5·BASE | |
| G7 | 칸 묶음 | 착수 가능 · 담당 대기 | x | G (G3 꼴) | |
| RT | 광선 | **설계** | x | S·G | |
| S | 씬 | 보류 | x | G | |
| S23 | 기기 확인 | **끝** | x | — | |
| NEW | 새 일 | 백로그 | x | RT·S | |
| T | 갈린 것 | 끝 | x | — | |
| Q | 이상한 상태 | 몰라 | x | — | |
| A B | 두 코드 | 끝 | x | — | |

## 끝남

| 항목 | 비고 |
|---|---|
| G5 옛 일 | 끝 |
"""


def main():
    # A
    lines = STRUCTURE.splitlines(True)
    nodes = testrec.load_structure(lines)
    check(nodes["GFX_MSAA"].work == ["G6", "G7", "RT"], "A work: several codes over two lines")
    check(nodes["NOWORK"].work == [], "A work: missing -> empty")
    check(nodes["GFX"].needs == ["LOG", "MATH"], "A comment after needs")
    try:
        testrec.load_structure(["node X\n", "  wrk A\n"])
        check(False, "A unknown field is an error")
    except RuntimeError:
        pass

    with tempfile.TemporaryDirectory() as tmp:
        sp, qp = os.path.join(tmp, "STRUCTURE.txt"), os.path.join(tmp, "queue.md")
        with open(sp, "w", encoding="utf-8", newline="\n") as f:
            f.write(STRUCTURE)
        with open(qp, "w", encoding="utf-8", newline="\n") as f:
            f.write(QUEUE)

        # B
        warns = []
        q = workmap.load_queue(qp, warns.append)
        check(sorted(q) == ["BASE", "G", "G6", "G7", "NEW", "Q", "RT", "S", "S23", "T"], "B codes %s" % sorted(q))
        check(q["BASE"]["status"] == "끝" and q["G7"]["status"] == "착수 가능" and q["S"]["status"] == "보류"
              and q["NEW"]["status"] == "백로그" and q["RT"]["status"] == "설계", "B status words")
        check(q["Q"]["status"] == "?" and any("Q 상태" in w for w in warns), "B unknown status -> ? + warning")
        check(q["BASE"]["name"] == "바탕" and q["G"]["name"] == "그래픽스" and q["G6"]["name"] == "저수준 접근", "B name cut")
        check(q["G6"]["pre"] == ["BASE"] and any("G5" in w for w in warns), "B unknown 선행 dropped + warning")
        check(q["G7"]["pre"] == ["G"], "B 선행 before '('")
        check(any("코드 하나가 아님" in w for w in warns), "B '# A B' warning")

        # C, D
        secs = workmap.sections(lines)
        check([n for _, n in secs] == ["바탕", "그래픽스", "씬"], "C sections")
        warns = []
        q = workmap.load_queue(qp, lambda w: None)
        d = workmap.build(nodes, secs, q, {}, warns.append)
        cells = {c["id"]: c for c in d["cells"]}
        check(d["cols"] == ["바탕", "그래픽스", "씬", "코드 없음"], "C columns")
        check(set(cells) == {"BASE", "G", "RT", "S", "T", "ZZ9", "NEW", "Q", "_0"}, "C cells %s" % sorted(cells))
        check([s[0] for s in cells["G"]["subs"]] == ["G6", "G7"], "C G6·G7 under G")
        check([n[0] for n in cells["G"]["nodes"]] == ["GFX", "GFX_COPY", "GFX_MSAA"], "C G nodes")
        check([n[0] for n in cells["_0"]["nodes"]] == ["NOWORK"] and cells["_0"]["col"] == 0, "C 장부 없음 in its section")
        check(any("ZZ9" in w for w in warns) and cells["ZZ9"]["st"] == "?", "C unknown work code -> warning + own cell")
        check([s[0] for s in cells["S"]["subs"]] == ["S23"] and "DEVICE" in [n[0] for n in cells["S"]["nodes"]], "C S23 goes under S (letter prefix rule)")
        check(cells["RT"]["col"] == 1, "C RT: 3 nodes in 그래픽스 + 1 in 씬 -> 그래픽스")
        check(cells["S"]["col"] == 2 and cells["BASE"]["col"] == 0, "C majority section")
        check(cells["T"]["col"] == 0, "C tie 바탕 1 · 씬 1 -> earlier section")
        check(cells["NEW"]["col"] == 3 and cells["Q"]["col"] == 3, "C items without nodes -> 코드 없음")
        e = {(a, b): k for a, b, k in d["edges"]}
        check(len(e) == len(d["edges"]), "D one edge per pair")
        check(e.get(("G", "BASE")) == "needs" and ("G", "G") not in e, "D needs lifted, self dropped")
        check(e.get(("RT", "G")) == "needs" and e.get(("RT", "S")) == "pre", "D RT: needs G, 선행 S as pre")
        check(e.get(("S", "G")) == "needs" and e.get(("NEW", "RT")) == "pre" and e.get(("NEW", "S")) == "pre", "D pre edges")
        check("GFX_MSAA" in [n[0] for n in cells["RT"]["nodes"]] and ("G", "RT") not in e, "D GFX_MSAA (G6·G7·RT) in both cells, no edge between its own cells")
        check(("RT", "S") in e and ("S", "RT") not in e, "D SCENE_Y(RT) needs GFX only")
        rows = {c: cells[c]["row"] for c in cells}
        check(rows["BASE"] > rows["G"] > rows["S"] > rows["RT"] > rows["NEW"], "D levels: base at the bottom %s" % rows)
        check(cells["G"]["st"] == "진행" and cells["S"]["st"] == "보류", "D status from queue")

        # E
        bn = workmap.testrec.load_structure(["node HAIR\n", "  needs SCENE\n", "  work  S\n"])
        d2 = workmap.build(nodes, secs, q, {"HAIR": ("claude/pv-x", bn["HAIR"], "씬")}, lambda w: None)
        c2 = {c["id"]: c for c in d2["cells"]}
        check(c2["S"]["st"] == "진행" and ["HAIR", "", "claude/pv-x"] in c2["S"]["nodes"], "E branch node -> 진행")
        check(c2["G"]["st"] == "진행" and c2["BASE"]["st"] == "끝", "E others unchanged")

        # F
        outs = []
        for i in range(2):
            out = os.path.join(tmp, "map%d.html" % i)
            p = subprocess.run([sys.executable, os.path.join(ROOT, "scripts", "workmap.py"), "--structure", sp, "--queue", qp,
                                "--no-branches", "--out", out], capture_output=True, encoding="utf-8", errors="replace")
            check(p.returncode == 0, "F exit %d %s" % (p.returncode, p.stderr[-300:]))
            outs.append(open(out, "rb").read())
        check(outs[0] == outs[1], "F same bytes")
        page = outs[0].decode("utf-8")
        data = json.loads(page.split("const D=", 1)[1].split(";\n", 1)[0])
        check(data == json.loads(json.dumps(workmap.build(nodes, secs, q, {}, lambda w: None), ensure_ascii=False)), "F page data")

    print("workmap: %d checks, %d failed" % (CHECKS[0], len(FAILS)))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
