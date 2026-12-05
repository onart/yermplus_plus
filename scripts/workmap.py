"""작업 지도 짓기(spec-44 WM): STRUCTURE.txt + review/queue.md + git 브랜치 → HTML 한 파일. 글 판단 없이 기계로만.

  python scripts/workmap.py [--queue review/queue.md] [--out build/workmap/index.html] [--base main] [--no-branches]

- 칸 = 장부 항목. 노드의 work 코드(가장 작은 queue 항목, G6·RT4 꼴)를 앞 대문자(G·RT)가 queue 에 있으면 그 항목 칸으로 묶음.
  칸을 펼치면 소속 노드. work 가 없는 노드는 묶음마다 「장부 없음」 칸.
- 세로 줄 = STRUCTURE.txt 의 묶음(「# ===… 묶음 N: 이름」), 칸은 소속 노드가 가장 많은 묶음(같으면 앞 묶음).
  노드가 없는 항목은 끝의 「코드 없음」 줄.
- 선 = 소속 노드 needs 를 칸으로 올린 것(자기 칸 뺌, 하나로) + queue 「선행」 칸(점선, needs 선이 없을 때만).
- 상태 = queue 상태 칸 첫 낱말(STATUS). 브랜치에만 있는 노드(--base 와 갈라진 뒤 더한 노드, *-shelved 브랜치 뺌)가
  있는 항목은 「진행」.
- 줄 = 기대는 사슬 깊이(아래가 바탕). 고리는 한 덩이로 봄.
같은 입력(파일·git 상태) → 같은 바이트. 표준 라이브러리만, STRUCTURE.txt 파서는 testrec 것.
"""

import argparse
import html
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import testrec  # noqa: E402

ROOT = testrec.ROOT
STATUS = ['끝', '진행', '설계', '착수 가능', '보류', '폐기', '백로그']   # queue 상태 칸 첫 낱말(spec-44 축 3)
STATUS_CLASS = {'끝': 'done', '진행': 'work', '설계': 'plan', '착수 가능': 'plan', '보류': 'stop', '폐기': 'stop', '백로그': 'back', '?': 'unk'}
NO_CODE = '코드 없음'
SECTION_RE = re.compile(r'^# =+ 묶음 (\d+): (.+?)\s*$')
TOP_RE = re.compile(r'[A-Z]+')


# ------------------------------------------------------------------ 읽기
def sections(lines):
    """STRUCTURE.txt 줄들 → [(줄 번호, 묶음 이름)]."""
    out = []
    for no, raw in enumerate(lines, 1):
        m = SECTION_RE.match(raw.rstrip('\r\n'))
        if m:
            out.append((no, m.group(2)))
    return out


def section_of(secs, line):
    name = None
    for no, nm in secs:
        if no < line:
            name = nm
    return name


def strip_md(s):
    s = re.sub(r'\[([^\]]*)\]\([^)]*\)', r'\1', s)
    return s.replace('**', '').replace('`', '').strip()


def load_queue(path, warn):
    """queue.md 대기열 표 → {코드: {name, status, pre}} (표 머리 「| # | 항목 | 상태 | … | 선행 |」 를 가진 표만)."""
    items, cols = {}, None
    for no, raw in enumerate(open(path, encoding='utf-8'), 1):
        line = raw.rstrip('\r\n')
        if not line.startswith('|'):
            cols = None
            continue
        cells = [c.strip() for c in line.strip().strip('|').split('|')]
        if cols is None:
            if cells and cells[0] == '#' and '상태' in cells:
                cols = {c: i for i, c in enumerate(cells)}
            continue
        if set(cells[0]) <= set('-: '):
            continue
        code = strip_md(cells[0])
        if not re.fullmatch(r'[A-Za-z0-9_-]+', code):
            warn('queue:%d: # 칸이 코드 하나가 아님: %s' % (no, cells[0]))
            continue
        if code in items:
            warn('queue:%d: 코드 %s 가 두 번' % (no, code))
            continue
        st_text = strip_md(cells[cols['상태']])
        status = next((w for w in STATUS if st_text.startswith(w)), '?')
        if status == '?':
            warn('queue:%d: %s 상태 첫 낱말이 정해진 낱말이 아님: %s' % (no, code, st_text[:30]))
        name = strip_md(cells[cols['항목']]) if '항목' in cols else code
        name = re.split(r'[:(：—]', name, maxsplit=1)[0].strip()
        pre = []
        if '선행' in cols:
            pre_text = strip_md(cells[cols['선행']]).split('(', 1)[0]
            pre = [t.strip() for t in pre_text.split('·') if t.strip() and t.strip() not in ('—', '-')]
        items[code] = {'name': name[:48], 'status': status, 'pre': pre, 'line': no}
    for code, it in items.items():
        for p in it['pre']:
            if p not in items:
                warn('queue:%d: %s 선행 %s 는 queue 코드가 아님' % (it['line'], code, p))
        it['pre'] = [p for p in it['pre'] if p in items]
    return items


def branch_nodes(base, main_names, warn):
    """브랜치에만 있는 노드: {이름: (브랜치, Node, 묶음)} — base 와 갈라진 뒤 더했고 main 에 없는 노드, *-shelved·base 자신 뺌."""
    out = {}
    refs = testrec.git('for-each-ref', '--format=%(refname:short)', 'refs/heads/').split()
    for b in sorted(refs):
        if b == base or b.endswith('-shelved'):
            continue
        mb = testrec.git('merge-base', base, b, check=False).strip()
        tip = testrec.git('rev-parse', b).strip()
        if not mb or mb == tip:
            continue
        text = testrec.git('show', '%s:STRUCTURE.txt' % b, check=False)
        if not text:
            continue
        old = testrec.git('show', '%s:STRUCTURE.txt' % mb, check=False)
        lines = text.splitlines(True)
        try:
            nodes = testrec.load_structure(lines)
            old_names = set(testrec.load_structure(old.splitlines(True))) if old else set()
        except RuntimeError as e:
            warn('브랜치 %s: %s' % (b, e))
            continue
        secs = sections(lines)
        for nm in sorted(nodes):
            if nm in old_names or nm in main_names:
                continue
            if nm in out:
                warn('노드 %s 가 브랜치 %s·%s 둘에 — 앞 것' % (nm, out[nm][0], b))
                continue
            out[nm] = (b, nodes[nm], section_of(secs, nodes[nm].line))
    return out


# ------------------------------------------------------------------ 짓기
def top_of(code, queue):
    m = TOP_RE.match(code)
    p = m.group(0) if m else code
    return p if p != code and p in queue else code


def scc_levels(ids, deps):
    """고리를 한 덩이로 보고 깊이: 기대는 것이 없으면 0, 아니면 1 + 기대는 덩이 깊이 최대."""
    index, low, stack, on, comp, n = {}, {}, [], set(), {}, [0]
    comps = []

    def visit(v):   # 반복형 Tarjan(재귀 한도 피함)
        work = [(v, iter(sorted(deps[v])))]
        index[v] = low[v] = n[0]
        n[0] += 1
        stack.append(v)
        on.add(v)
        while work:
            u, it = work[-1]
            nxt = next(it, None)
            if nxt is not None:
                if nxt not in index:
                    index[nxt] = low[nxt] = n[0]
                    n[0] += 1
                    stack.append(nxt)
                    on.add(nxt)
                    work.append((nxt, iter(sorted(deps[nxt]))))
                elif nxt in on:
                    low[u] = min(low[u], index[nxt])
                continue
            work.pop()
            if work:
                low[work[-1][0]] = min(low[work[-1][0]], low[u])
            if low[u] == index[u]:
                c = len(comps)
                comps.append([])
                while True:
                    w = stack.pop()
                    on.discard(w)
                    comp[w] = c
                    comps[c].append(w)
                    if w == u:
                        break

    for v in sorted(ids):
        if v not in index:
            visit(v)
    lv = {}
    for c in range(len(comps)):   # Tarjan 은 기대는 덩이를 먼저 냄
        lv[c] = max([lv[comp[d]] + 1 for v in comps[c] for d in deps[v] if comp[d] != c] or [0])
    return {v: lv[comp[v]] for v in ids}


def build(nodes, secs_main, queue, bnodes, warn):
    cols = [nm for _, nm in secs_main]
    # 노드 → (묶음, 코드들, 브랜치)
    info = {}
    for nm, nd in nodes.items():
        info[nm] = (section_of(secs_main, nd.line), list(nd.work), None, nd)
    for nm, (b, nd, sec) in bnodes.items():
        info[nm] = (sec, list(nd.work), b, nd)
    for nm, (sec, codes, b, nd) in info.items():
        if sec not in cols:
            warn('노드 %s 의 묶음을 모름(%s)' % (nm, sec))
        for c in codes:
            if c not in queue:
                warn('노드 %s 의 work %s 는 queue 코드가 아님' % (nm, c))
    # 칸
    cells = {}

    def cell(cid, name, status):
        if cid not in cells:
            cells[cid] = {'id': cid, 'name': name, 'status': status, 'subs': [], 'nodes': [], 'branches': set()}
        return cells[cid]

    for code in sorted(queue):
        t = top_of(code, queue)
        top = cell(t, queue[t]['name'] if t in queue else t, queue[t]['status'] if t in queue else '?')
        if code != t:
            top['subs'].append(code)
    node_cells = {}
    for nm in sorted(info):
        sec, codes, b, nd = info[nm]
        ids = []
        for c in codes:
            t = top_of(c, queue)
            cell(t, queue[t]['name'] if t in queue else t, queue[t]['status'] if t in queue else '?')
            ids.append(t)
        if not ids:
            k = cols.index(sec) if sec in cols else len(cols)
            ids.append('_%d' % k)
            cell(ids[0], '장부 없음', '?')['col'] = k
        for cid in sorted(set(ids)):
            cells[cid]['nodes'].append(nm)
            if b:
                cells[cid]['branches'].add(b)
        node_cells[nm] = sorted(set(ids))
    # 묶음(줄)
    for c in cells.values():
        if 'col' in c:
            continue
        cnt = {}
        for nm in c['nodes']:
            sec = info[nm][0]
            if sec in cols:
                cnt[cols.index(sec)] = cnt.get(cols.index(sec), 0) + 1
        c['col'] = min(cnt, key=lambda k: (-cnt[k], k)) if cnt else len(cols)
    # 상태: 브랜치에만 있는 노드가 있으면 진행
    for c in cells.values():
        if c['branches']:
            c['status'] = '진행'
    # 선
    edges = set()
    for nm in sorted(info):
        for d in info[nm][3].needs:
            if d not in node_cells:
                continue
            for a in node_cells[nm]:
                for b in node_cells[d]:
                    if a != b:
                        edges.add((a, b, 'needs'))
    needs_pairs = {(a, b) for a, b, _ in edges}
    for code in sorted(queue):
        a = top_of(code, queue)
        for p in queue[code]['pre']:
            b = top_of(p, queue)
            if a != b and (a, b) not in needs_pairs:
                edges.add((a, b, 'pre'))
    deps = {cid: set() for cid in cells}
    for a, b, _ in edges:
        deps[a].add(b)
    lv = scc_levels(list(cells), deps)
    top = max(lv.values() or [0])
    out_cells = []
    for cid in sorted(cells, key=lambda x: (cells[x]['col'], -lv[x], x)):
        c = cells[cid]
        subs = sorted(c['subs'], key=natural)
        out_cells.append({
            'id': cid, 'col': c['col'], 'row': top - lv[cid], 'name': c['name'], 'st': c['status'],
            'own': queue[cid]['status'] if cid in queue else None,
            'subs': [[s, queue[s]['name'], queue[s]['status']] for s in subs],
            'nodes': [[nm, info[nm][3].what, info[nm][2] or ''] for nm in sorted(c['nodes'])],
        })
    return {'cols': cols + [NO_CODE], 'rows': top + 1, 'cells': out_cells,
            'edges': sorted([a, b, k] for a, b, k in edges)}


def natural(s):
    return [int(t) if t.isdigit() else t for t in re.split(r'(\d+)', s)]


# ------------------------------------------------------------------ HTML
PAGE = r'''<!doctype html>
<html lang="ko"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>yermplus_plus 작업 지도</title>
<style>
:root{--bg:#f3f4f1;--panel:#fff;--fg:#1c2421;--muted:#5e6b66;--line:#aeb8b4;--hl:#0f6e66;--col:#e9ece8;
 --done:#2f7d5b;--done-bg:#e3f1ea;--work:#b2621a;--work-bg:#fbeee0;--plan:#3b5ea8;--plan-bg:#e6ecf8;
 --back:#6f757c;--back-bg:#eceef0;--stop:#8a5a5a;--stop-bg:#f3e7e7;--unk:#8a7a2a;--unk-bg:#f5f0dc;
 --sans:"Malgun Gothic","Apple SD Gothic Neo",system-ui,sans-serif;--mono:ui-monospace,Consolas,monospace}
@media (prefers-color-scheme:dark){:root{--bg:#141917;--panel:#1d2421;--fg:#e4ebe7;--muted:#9aa8a2;--line:#4c5956;--hl:#5cc6b9;--col:#1a201e;
 --done:#6fcf9f;--done-bg:#1f3a2e;--work:#f0a45c;--work-bg:#3d2c1a;--plan:#8fb0f0;--plan-bg:#1f2a44;--back:#a7adb4;--back-bg:#262b30;
 --stop:#d9a0a0;--stop-bg:#3a2424;--unk:#d8c870;--unk-bg:#36311a;color-scheme:dark}}
body{margin:0;background:var(--bg);color:var(--fg);font:14px/1.5 var(--sans);padding:24px 16px 40px}
header{margin:0 0 16px;display:flex;flex-wrap:wrap;gap:12px 28px;align-items:end;justify-content:space-between}
h1{font-size:22px;margin:0}
header p{margin:4px 0 0;color:var(--muted);max-width:72ch}
.legend{display:flex;flex-wrap:wrap;gap:8px}
.chip{font-size:12px;padding:1px 9px;border-radius:999px;font-weight:500;white-space:nowrap}
.s-done{color:var(--done);background:var(--done-bg)}.s-work{color:var(--work);background:var(--work-bg)}
.s-plan{color:var(--plan);background:var(--plan-bg)}.s-back{color:var(--back);background:var(--back-bg)}
.s-stop{color:var(--stop);background:var(--stop-bg)}.s-unk{color:var(--unk);background:var(--unk-bg)}
.wrap{overflow-x:auto;padding-bottom:6px}
.map{position:relative;display:grid;column-gap:12px;row-gap:22px}
.colbg{grid-row:1/-1;background:var(--col);border-radius:10px}
.colhead{grid-row:1;padding:8px 10px 0;font-size:12px;color:var(--muted);font-weight:500;z-index:1}
.slot{display:flex;flex-direction:column;gap:8px;margin:0 6px;align-self:center;z-index:2}
svg.links{position:absolute;inset:0;width:100%;height:100%;pointer-events:none;overflow:visible;z-index:1}
svg.links path{fill:none;stroke:var(--line);stroke-width:1.3}
svg.links path.pre{stroke-dasharray:5 4}
svg.links path.on{stroke:var(--hl);stroke-width:2.4}
.map.focus svg.links path:not(.on){opacity:.1}
.card{background:var(--panel);border:1px solid var(--line);border-radius:8px;padding:7px 9px 8px}
.card.on{border-color:var(--hl)} .map.focus .card:not(.on){opacity:.35}
.card .nm{font-weight:700;font-size:13px;cursor:pointer}
.card .nm b{font-family:var(--mono);font-weight:500;margin-right:6px}
.card ul{margin:6px 0 0;padding:0;list-style:none;font-size:12px;color:var(--muted)}
.card li{display:flex;gap:6px;align-items:baseline}
.card li b{font-family:var(--mono);font-weight:500;font-size:11px;min-width:2.6em}
.card details{margin-top:4px;font-size:12px;color:var(--muted)}
.card details li{font-family:var(--mono);font-size:11px}
.warn{margin-top:16px;color:var(--muted);font-size:12px}
.warn li{font-family:var(--mono)}
footer{margin-top:14px;color:var(--muted);font-size:12px}
</style></head><body>
<header><div><h1>yermplus_plus 작업 지도</h1>
<p>세로 줄 = STRUCTURE.txt 묶음, 칸 = 장부 항목(queue.md), 아래가 바탕. 실선 = 소속 노드의 needs, 점선 = queue 「선행」. 칸 이름을 누르면 그 칸의 선만 밝아지고, 「노드」를 펼치면 소속 노드가 보입니다. 기계로 지은 지도입니다(scripts/workmap.py, spec-44).</p></div>
<div class="legend" id="legend"></div></header>
<div class="wrap"><div class="map" id="map"><svg class="links" id="links" aria-hidden="true"></svg></div></div>
<section class="warn" id="warn"></section>
<footer>__SOURCE__</footer>
<script>
const D=__DATA__;
const CL=Object.fromEntries(__CLASS__);
const esc=s=>String(s).replace(/[&<>"]/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c]));
const chip=s=>`<span class="chip s-${CL[s]||"unk"}">${esc(s)}</span>`;
document.getElementById("legend").innerHTML=Object.keys(CL).map(chip).join("");
const map=document.getElementById("map"),svg=document.getElementById("links"),NS="http://www.w3.org/2000/svg";
map.style.gridTemplateColumns=`repeat(${D.cols.length},minmax(190px,1fr))`;
map.style.gridTemplateRows=`auto repeat(${D.rows},auto)`;
D.cols.forEach((t,i)=>{const b=document.createElement("div");b.className="colbg";b.style.gridColumn=i+1;map.appendChild(b);
 const h=document.createElement("div");h.className="colhead";h.style.gridColumn=i+1;h.textContent=t;map.appendChild(h);});
const slots={},cards={};
for(const c of D.cells){
 const k=c.col+","+c.row;
 if(!slots[k]){const s=document.createElement("div");s.className="slot";s.style.gridColumn=c.col+1;s.style.gridRow=c.row+2;map.appendChild(s);slots[k]=s;}
 const d=document.createElement("div");d.className="card";
 const code=c.id.startsWith("_")?"":`<b>${esc(c.id)}</b>`;
 d.innerHTML=`<div class="nm">${code}${esc(c.name)}</div>${chip(c.st)}`+
  (c.subs.length?`<ul>${c.subs.map(([k,n,s])=>`<li><b>${esc(k)}</b><span>${esc(n)} ${chip(s)}</span></li>`).join("")}</ul>`:"")+
  (c.nodes.length?`<details><summary>노드 ${c.nodes.length}</summary><ul>${c.nodes.map(([n,w,b])=>`<li title="${esc(w)}">${esc(n)}${b?" · "+esc(b):""}</li>`).join("")}</ul></details>`:"");
 slots[k].appendChild(d);cards[c.id]=d;
}
const paths=D.edges.map(([a,b,k])=>{const p=document.createElementNS(NS,"path");p.dataset.a=a;p.dataset.b=b;if(k==="pre")p.classList.add("pre");svg.appendChild(p);return p;});
function draw(){const m=map.getBoundingClientRect();
 for(const p of paths){const A=cards[p.dataset.a].getBoundingClientRect(),B=cards[p.dataset.b].getBoundingClientRect();
  const x1=A.left+A.width/2-m.left,y1=A.bottom-m.top,x2=B.left+B.width/2-m.left,y2=B.top-m.top,k=Math.max(30,Math.abs(y2-y1)*0.5);
  p.setAttribute("d",`M${x1},${y1} C${x1},${y1+k} ${x2},${y2-k} ${x2},${y2}`);}}
let pinned=null;
function focus(id){map.classList.toggle("focus",!!id);for(const c of Object.values(cards))c.classList.remove("on");
 for(const p of paths){const on=!!id&&(p.dataset.a===id||p.dataset.b===id);p.classList.toggle("on",on);
  if(on){cards[p.dataset.a].classList.add("on");cards[p.dataset.b].classList.add("on");}}
 if(id)cards[id].classList.add("on");}
for(const [id,c] of Object.entries(cards))c.querySelector(".nm").addEventListener("click",()=>{pinned=pinned===id?null:id;focus(pinned);});
const W=__WARN__;
if(W.length)document.getElementById("warn").innerHTML=`<details><summary>기계 경고 ${W.length}</summary><ul>${W.map(w=>`<li>${esc(w)}</li>`).join("")}</ul></details>`;
new ResizeObserver(draw).observe(map);window.addEventListener("load",draw);draw();
</script></body></html>
'''


def js(v):
    return json.dumps(v, ensure_ascii=False, sort_keys=True).replace('</', '<\\/')


def render(data, warns, source):
    return (PAGE.replace('__DATA__', js(data)).replace('__CLASS__', js([[w, STATUS_CLASS[w]] for w in STATUS + ['?']])).replace('__WARN__', js(warns))
            .replace('__SOURCE__', html.escape(source)))


# ------------------------------------------------------------------ 명령
def main():
    for st in (sys.stdout, sys.stderr):
        if hasattr(st, 'reconfigure'):
            st.reconfigure(encoding='utf-8')   # 한국어 출력이 콘솔 코드 페이지에 깨지지 않게(testrec 꼴)
    ap = argparse.ArgumentParser(description='작업 지도 짓기(spec-44 WM)')
    ap.add_argument('--queue', default=os.path.join(ROOT, 'review', 'queue.md'))
    ap.add_argument('--structure', help='STRUCTURE.txt 대신 읽을 파일(시험용)')
    ap.add_argument('--out', default=os.path.join(ROOT, 'build', 'workmap', 'index.html'))
    ap.add_argument('--base', default='main', help='브랜치 노드를 가를 바탕 브랜치')
    ap.add_argument('--no-branches', action='store_true', help='git 브랜치를 보지 않음')
    a = ap.parse_args()
    warns = []
    warn = warns.append
    try:
        path = a.structure or testrec.STRUCTURE
        lines = open(path, encoding='utf-8').readlines()
        nodes = testrec.load_structure(lines)
        queue = load_queue(a.queue, warn)
        bnodes = {} if a.no_branches else branch_nodes(a.base, set(nodes), warn)
        data = build(nodes, sections(lines), queue, bnodes, warn)
    except (RuntimeError, OSError) as e:
        print('[workmap] %s' % e, file=sys.stderr)
        return 2
    if a.no_branches:
        source = '입력: STRUCTURE.txt·queue.md (브랜치 안 봄)'
    else:
        source = '입력: %s %s · STRUCTURE.txt·queue.md 작업 트리 · 브랜치 노드 %d' % (
            a.base, testrec.git('rev-parse', '--short=10', a.base).strip(), len(bnodes))
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, 'w', encoding='utf-8', newline='\n') as f:
        f.write(render(data, warns, source))
    for w in warns:
        print('[workmap] ' + w, file=sys.stderr)
    print('[workmap] 칸 %d, 선 %d, 경고 %d → %s' % (len(data['cells']), len(data['edges']), len(warns), a.out), file=sys.stderr)
    return 0


if __name__ == '__main__':
    sys.exit(main())
