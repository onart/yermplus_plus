#ifndef YR_UI_COMPONENTS_H_
#define YR_UI_COMPONENTS_H_

// 기초 성분 아홉(spec-08 축 10, spec-08a P5). ui::Registry::builtin() 에 든 이름으로 마크업에 씁니다. 사용자 성분과 같은 길입니다
// (Element 를 이어 만들고 onPropertiesResolved·measureContent·drawContent·onEvent 를 씀).
//
// 상태 클래스: 성분이 스스로 붙이고 떼어 스타일이 모양을 정합니다 — hover(포인터가 위에), pressed(누르는 중), checked(체크),
//   open(드롭다운이 펼침). 루트가 붙이는 focused·disabled 는 yr_ui_element.h.
// 값 속성(checked·value·selected·scroll-y)은 처음 값과, 그 속성 글이 바뀔 때(setProperty·스타일)만 따릅니다. 사용자 조작·set* 로
//   바뀐 값은 다른 속성 때문에 다시 풀려도 그대로입니다. 사용자 조작으로 바뀌면 CHANGE(Event::value)를 냅니다. set* 는 내지 않습니다.
// 끈 성분(enabled="false")은 누름·끌기·방향 이동·휠에 반응하지 않습니다.
//
// panel     배경·그림만(ui::Element 와 같음).
// text      글자. 글은 text 속성이 있으면 그것, 없으면 요소의 글. "@키" 는 문서의 문자열 표, "@@" 는 "@"(StringTable::resolve).
//   font            글꼴 경로들(공백으로 나눔 — 앞에서부터 대체 사슬). 물려받음.
//   font-size       UI 단위(기본 16). 그리는 크기 = font-size × 루트 배율. 물려받음.
//   font-mode       sdf(기본 — 배율대로) / bitmap(그리는 크기에 가장 가까운, 첫 글꼴의 구운 비트맵 크기 — 같으면 큰 쪽). 물려받음.
//   text-color      "#.."(기본 흰색). 물려받음.
//   text-align      left(기본) / center / right.   text-valign  top(기본) / center / bottom.
//   wrap            true(기본) / false.   overflow  none(기본) / clip / ellipsis / shrink.   min-font-size  shrink 의 가장 작은 크기.
//   line-spacing    줄 높이 배수(기본 1).   letter-spacing  글자 크기에 대한 비율(기본 0).
//   writing         horizontal(기본) / vertical.
//   내용 크기(fit)는 배치한 글의 크기이고, 글은 내용 상자(사각형 − padding)에 정렬합니다.
// image     그림(image 속성). 내용 크기는 구획의 크기(텍셀 하나 = UI 단위 하나).
// button    text 처럼 글을 그리고 눌림을 받습니다. 누른 뒤 안에서 떼거나, 포커스 중 CONFIRM 이면 CLICK. 독점을 빼앗기면(POINTER_CANCEL)
//           CLICK 을 내지 않습니다. 누름·움직임·뗌은 먹지 않고 올려 보냅니다(바깥 스크롤이 끌기를 보게).
// check     button 처럼 눌리고, 누르면 checked 가 뒤집혀 CHANGE(0·1). 체크 표는 checked 일 때 내용 상자에 mark-color·mark-image.
//   checked  true / false(기본).
// slider    가로 슬라이더. 누르고 끌거나 포커스 중 LEFT·RIGHT(step, step 이 0 이면 범위의 1/10)로 값을 바꿈 → CHANGE. 누름·끌기는 먹음.
//   min·max·value·step  기본 0·1·0·0(0 이면 이어짐).
//   fill-color·fill-image  막대 왼쪽부터 손잡이 가운데까지.   thumb-color·thumb-image·thumb-width  손잡이(너비 기본 = 내용 상자 높이).
//   fill-radius·thumb-radius  채움(fill-color)·손잡이(thumb-color)의 모서리 반경("모두" / 네 값, radius 와 같은 꼴). fill-radius 가 없으면 바탕의
//               radius 에서 padding 을 뺀 반경을 따르고(네모로 두려면 0), thumb-radius 는 기본 0(999 면 원). 둥근 채움은 짧아도 모양을 지키게
//               둥근 양 끝이 들어갈 너비 밑으로 줄지 않고, 값이 min 이면 그리지 않습니다. 그림(fill-image·thumb-image)에는 쓰지 않습니다.
//   값 글(spec-28 UV — 글꼴은 text 와 같은 속성 font·font-size·font-mode·text-color, 글꼴이 없으면 글은 그리지 않음):
//     value-place  thumb(손잡이 위에 겹침) / inside(막대 안 가운데) / end(오른쪽 끝 칸 — 기본). end 면 막대는 내용 상자에서 칸을 뺀 너비.
//     value-show   always(기본) / active(hover·끄는 동안·입력 중) / never.   value-width  end 칸 너비(UI 단위, 기본 48).
//                  end 칸은 그 칸에 아무것도 나올 수 없으면 0 입니다: 글꼴이 없거나, value-show never 이고 value-edit false(E15) —
//                  그러면 막대가 내용 상자를 다 씁니다. active 는 hover 때 칸이 생겼다 사라지지 않게 늘 자리를 둡니다.
//     precision·scientific-above·prefix·suffix  ui::ValueFormat(precision 이 없고 step 이 정수면 0). 세로는 늘 가운데, thumb·inside 는
//     가로 가운데, end 는 text-align(기본 left). 내용 크기(fit)는 너비 = end 칸(아니면 0), 높이 = 글 한 줄.
//   직접 입력(spec-28 축 4 — spec-11 Q9 를 바꿈): end 칸을 누름 / 마우스로 0.4 초 안에 두 번 누름 / 터치로 0.5 초 넘게(6 UI 단위 안)
//     누른 뒤 뗌(누른 자리로 옮긴 값은 되돌림) / 포커스 중 CONFIRM 이면 입력 모드: 안에 input(클래스 value-input — end 면 칸에, 아니면 내용
//     상자를 채움)을 만들고 포커스, 클래스 editing. Enter·포커스 잃음은 확정(범위로 자르고 step 에 맞춤, 못 읽으면 그대로, 바뀌면 CHANGE),
//     Escape 는 취소. 마우스·터치는 포인터 번호(마우스 -1)로 가립니다(플랫폼으로 고르지 않음).
//     value-edit  false 면 직접 입력을 끕니다(기본 true): end 칸을 눌러도 아무 일 없고, 두 번·길게 누름은 보통 끌기, CONFIRM 은 먹지
//     않습니다. 이미 입력 중이면 그 입력은 끝날 때까지 갑니다.
// progress  진행 막대. min·max·value, fill-color·fill-image(막대 왼쪽부터 값만큼), fill-radius(slider 와 같음).
//   값 글: slider 와 같은 속성(value-place 기본 inside — thumb 는 채움 끝 위), 더해 percent  true 면 (value − min)/(max − min) × 100 에 "%"
//   (precision 이 없으면 0). active 는 hover 일 때. 직접 입력은 없음.
// scroll    세로 스크롤 목록. 자식(행)을 세로로 쌓고(layout 은 늘 column, gap 은 씀) 늘 자릅니다. 스크롤은 자식을 그리기 전용으로 옮겨 다시
//           놓지 않습니다. 클립 밖의 행 갈래는 건너뜁니다(행은 자기 사각형 밖에 그리지 않는다고 봄). 휠(wheel-step), 끌기(누른 뒤
//           drag-threshold 넘게 세로로 움직이면 그 포인터의 독점을 가져옴), 방향 이동(포커스가 안에 있으면 UP·DOWN 은 다음 행의 포커스
//           후보로 옮기며 보이게 당김)으로 움직이고 CHANGE(위치). 내용·보기 크기는 마지막 update 의 놓기 기준입니다. 놓은 뒤 위치가
//           끝을 넘으면(내용이 줄거나 보기가 커짐) 끝으로 맞춥니다(CHANGE 없음, 숨긴 동안은 그대로).
//   scroll-y  위치(UI 단위, 기본 0).   wheel-step  눈금 하나(기본 40).   drag-threshold  기본 8.
//   drag-pointer  끌기 스크롤을 받을 포인터: all(기본) / touch(터치만 — 마우스 끌기는 스크롤하지 않음, 포인터 번호로 가림).
//   scrollbar  true(기본) 면 내용이 넘칠 때만 오른쪽 끝에 막대(엄지만, 자식 위에 겹침 — 배치는 그대로라 오른쪽 padding 이 막대보다 넓으면
//           내용을 가리지 않음)를 보입니다. 엄지를 끌거나, 막대 자리의 빈 곳을 누르면 그리로 옮깁니다(마우스 왼 단추·터치, drag-pointer 와
//           무관). 넘친 동안 막대 자리의 누름은 그 밑 자식이 아니라 막대가 받습니다. false 면 없음.
//   scrollbar-color·scrollbar-width  textarea 와 같음(기본 "#FFFFFF60"·6).
// dropdown  button 처럼 고른 항목의 글을 보이고, 누르면 펼칩니다: 자식으로 목록(panel, 클래스 dropdown-list, 세로 쌓기, 너비 fill)을
//           만들고 그 안에 항목마다 button(클래스 dropdown-item, 고른 것은 selected 도, focusable, 너비 fill)을 둔 뒤 층(아래 막기)으로 올리고 고른
//           항목에 포커스를 둡니다. 항목을 누르면 고르고(CHANGE, 번호) 닫고, 바깥을 누르거나 CANCEL 이면 닫습니다. 닫으면 포커스는 드롭다운.
//           항목은 마크업의 option 자식들의 요소 글(@키 풀림)이거나 setOptions 의 것입니다.
//           setOptionEnabled 로 끈 항목은 펼친 목록에서 enabled="false"(클래스 disabled — 누르거나 포커스로 고를 수 없음)입니다. 항목 목록이
//           바뀌면(setOptions·마크업 option) 모두 켜짐으로 돌아갑니다(spec-27).
//   selected  고른 번호(기본 0).
// option    드롭다운의 항목 글. 보이지 않습니다.
// input     한 줄 입력칸(P6, ui::TextField). text 처럼 글꼴·크기·색 속성을 쓰되 늘 한 줄(wrap·overflow·text-align·writing 은 보지 않음 —
//           왼쪽 정렬, 가로)이고, 넘치면 캐럿이 보이게 가로로 밉니다(내용 상자 밖 글자는 잘라 냄). 너비가 fit 이면 글 길이를 따릅니다.
//           포커스를 받으려면 focusable="true" 가 필요합니다(다른 성분과 같음). 포커스 중: 문자(TEXT)는 캐럿 자리에(선택은 바꿈), 조합 중 글
//           (COMPOSE)은 캐럿 자리에 밑줄로 보이고(확정되면 TEXT 로 들어옴), 포커스를 잃으면 보이던 조합 글을 확정으로 넣습니다.
//           키: 왼쪽·오른쪽(Shift 면 선택 넓힘)·Home·End·Backspace·Delete·Ctrl(또는 Super)+A·C·X·V, Enter·숫자판 Enter 는 SUBMIT. 위·아래는
//           먹지 않아 방향 이동이 됩니다. 누르면 그 자리로 캐럿(Shift 면 선택), 끌면 선택. 글이 사용자 조작으로 바뀌면 CHANGE(value 없음 —
//           TextField::text 로 읽음). 소프트 키보드·조합 취소·캐럿 자리·클립보드는 ui::Input 이 창에 잇습니다(yr_ui_input.h).
//   text             처음 글(값 속성 — 처음과 속성 글이 바뀔 때만 따름, "@키" 풂). 사용자 글에는 '@' 풀기를 하지 않습니다.
//   caret-color      기본 = text-color.   selection-color  기본 "#3366CC80".
// textarea  여러 줄 글 편집기(spec-48 ME, ui::TextArea). 고정폭 칸 배치: 첫 글꼴(고정폭)의 'M' 전진폭이 한 칸, 넓은 글자(한글·CJK·전각)는
//           두 칸, 탭은 다음 멈춤까지. 첫 글꼴에 없는 글자는 font 목록의 뒤 글꼴로 칸 가운데에 그립니다. 줄 높이는 첫 글꼴(× line-spacing).
//           크기는 width·height 로 정합니다(글로 늘지 않음). 보이는 줄만 그리고, 넘치면 세로·가로 스크롤(줄 감싸기 없음)과 얇은 막대(엄지,
//           끌기·누르기). 포커스 중: 문자·조합은 input 과 같고, Enter 는 줄바꿈 + 윗줄 들여쓰기, Tab 은 tab-size 멈춤까지(공백 또는 탭),
//           여러 줄 선택이면 Tab·Shift+Tab 이 줄 묶음 들여·내어쓰기. 키: 방향·Home(들여쓰기 끝 ↔ 줄 머리)·End·PageUp·PageDown, Ctrl+방향은
//           낱말(위·아래는 캐럿을 두고 한 줄 스크롤), Ctrl+Home·End 는 글 처음·끝, Backspace(들여쓰기 공백 안이면 탭 멈춤까지)·Delete·
//           Ctrl+Backspace·Delete(낱말), Ctrl+A·C·X·V·Z·Y(Ctrl+Shift+Z 도 다시 하기)·D(줄 복제)·Ctrl+Shift+K(줄 지우기). Shift 는 선택 넓힘.
//           누르면 캐럿, 두 번 누르면 낱말, 세 번 누르면 줄, 끌면 그 단위로 넓힘. 휠은 세 줄(Shift 면 가로 세 칸). Escape 는 먹지 않음.
//           글이 사용자 조작으로 바뀌면 CHANGE(TextArea::text·line 으로 읽음). 이어 친 글자는 되돌리기 하나(공백 뒤 낱말에서 끊음).
//   text             처음 글(값 속성 — 처음과 속성 글이 바뀔 때만 따름, "@키" 풂, 줄바꿈 \n·\r\n·\r). 따르면 되돌리기 기록을 비웁니다.
//   tab-size         탭 멈춤 칸 수(기본 4).   insert-spaces  true(기본) 면 Tab 이 공백을, false 면 탭 문자를 넣음.
//   undo-limit       되돌리기 묶음 수 한도(기본 1000, 0 이면 끔).
//   caret-color·selection-color   input 과 같음.   scrollbar-color  기본 "#FFFFFF60".   scrollbar-width  막대 굵기(UI 단위, 기본 6).
//   syntax           색칠 표 이름(spec-48 ME4 — glsl·json·ji, 없으면 색칠 없음, ui/yr_ui_syntax.h). 코드의 TextArea::setSyntax 가 앞섭니다.
//   syntax-keyword·syntax-type·syntax-builtin·syntax-number·syntax-string·syntax-comment·syntax-preprocessor·syntax-operator
//                    종류별 글자 색(없는 종류는 text-color). 조합 중 글은 늘 text-color.
//   line-numbers     여백(줄 번호 칸)을 보일지(spec-48 ME5, 기본 true). 폭은 자릿수(최소 2) + 2 칸 — 왼쪽 한 칸은 표식 막대(TextArea::setMarks).
//                    여백을 누르면 그 줄을 고르고, 끌면 줄 단위로 넓힘.
//   gutter-color     줄 번호 색(기본 text-color 의 알파 반).   gutter-background  여백 배경(기본 없음 — 상자 배경).
//
// 툴 바탕 성분(spec-17 T1 — 게임에도 씀):
// split     자식 둘을 나란히 놓고 그 사이 손잡이를 끌어 비율을 바꿈(ui::Split). 셋째부터의 자식은 크기 0, 하나뿐이면 그것이 내용 상자를 채움.
//           자식의 width·height 는 보지 않고(여백은 뺌) 칸을 채웁니다. 손잡이는 split 자기 사각형이라 누르면 split 이 받습니다.
//   direction     row(가로로 나란히, 기본) / column(세로로).
//   ratio         첫 칸의 비율 0~1(손잡이 뺀 길이에 대해, 기본 0.5. 값 속성 — 처음과 속성 글이 바뀔 때만 따름).
//   min-size      칸 하나의 가장 작은 길이(UI 단위, 기본 24 — 둘을 다 못 지키면 비율대로).   handle-size  손잡이 두께(기본 4).
//   handle-color  손잡이 색(없으면 그리지 않음).
//   끄는 동안 클래스 dragging, 비율이 바뀌면 CHANGE(value = 비율).
// tabs      자식(쪽)들을 겹쳐 고른 것만 보임(ui::TabGroup). 맨 앞에 머리줄(panel, 클래스 tab-bar, 가로 쌓기)을 스스로 만들고 쪽마다 그 안에
//           button(클래스 tab, 고른 것은 selected)을 둡니다. 배치는 세로 쌓기(머리줄 → 고른 쪽이 남는 높이를 채움)이고, 쪽의 visible·
//           width·height 는 성분이 둡니다. 쪽 목록은 build 뒤 첫 update 와 자식이 바뀔 때(addChild·moveTo·버림) 맞춥니다(그래서 마크업으로 만든
//           것은 첫 update 뒤 한 번 더 놓임).
//   쪽의 tab-title  탭 글("@키" 는 탭 버튼이 풂).   selected  고른 번호(기본 0, 값 속성).
//   탭을 누르면 고름 → CHANGE(번호). 탭을 끌면(6 UI 단위 넘게) 같은 루트의 탭 묶음 위에 놓을 자리를 미리 보이고(layer 로 올린 panel,
//   클래스 dock-preview, 안에 테두리 띠 넷 — 클래스 dock-preview-edge, 두께 2), 놓으면 옮깁니다: 다른 묶음의 머리줄·몸 가운데 → 그 묶음의 끝 쪽으로, 몸의 가장자리(위·아래·왼·오른 1/4) →
//   그 묶음 자리에 split(가르는 방향, 비율 0.5)을 두고 그 묶음과 새 tabs(옮긴 쪽 하나)를 나란히. 쪽이 빈 묶음은 버리고, 그 부모가 split 이면
//   남은 자식을 split 자리로 올려 split 도 버립니다. 옮긴 뒤 받은 묶음부터 DOCK 이 올라갑니다.
//   끄는 동안 겹 하나(층)에 유령(text, 클래스 dock-ghost — 탭 글, 커서 오른쪽 아래)과 보이는 모든 묶음의 다섯 칸 안내(panel, 클래스 dock-guide —
//   가운데·네 가장자리 구역 안, 크기는 스타일 width·height, 없으면 22; 커서가 있는 구역의 칸에 active)를 보입니다. 자기 묶음은 가운데를 빼고
//   쪽이 하나면 다 뺍니다. 커서(cursorAt)는 놓을 자리 위면 move, 아니면 not-allowed.
// window    루트 안의 떠 있는 창(ui::FloatingWindow, spec-63 DW2). 부모 안에서 제목 줄을 끌어 옮기고, 창(이나 그 안)을 누르면 창인 형제들 가운데
//           맨 앞으로 옵니다(창 아닌 형제와의 앞뒤는 트리 순서 그대로). 자식은 늘 세로로 쌓이고, 넘치면 스크롤되는 몸은 자식으로
//           scroll(width·height fill)을 둡니다. 창 위의 누름·움직임·뗌·휠은 창 밖(바깥 성분)으로 올라가지 않습니다.
//   title     제목 글("@키" 풂). 있으면 맨 앞 자식으로 제목 줄(panel, 클래스 window-bar, 가로 쌓기, 너비 fill)과 그 안의 글(text, 클래스
//             window-title)과 단추(button, 클래스 window-collapse·window-close)를 스스로 만듭니다(마크업으로 만든 것은 첫 update 뒤 한 번 더
//             놓임). 없으면 제목 줄이 없어 끌어 옮기기·접기·닫기를 할 수 없습니다.
//   movable   false 면 끌어 옮기지 못함(기본 true).
//   resizable false 면 끌어 크기를 바꾸지 못함(기본 true). 손잡이는 창 안쪽 가장자리로 자식보다 먼저 눌립니다. 끄는 축의 크기만 정하고(다른 축은
//             배치대로) 끄는 동안 창에 클래스 resizing. 창은 한계(min-*·max-*)와 부모 안에서, 제목 줄 높이(너비는 터치 손잡이 둘)까지만 줄어듭니다.
//             부모가 좁아 줄어들어도 정한 크기는 기억합니다. 커서는 손잡이 방향(cursorAt).
//   resize-width  네 변의 손잡이 폭(기본 6, UI 단위).   resize-width-touch  모서리의 길이(기본 16) — 마우스는 변 손잡이의 끝 이만큼이 모서리이고,
//             터치는 이 크기의 정사각형이 모서리입니다(제목 줄이 있으면 아래 둘만 — 단추·옮기기를 가리지 않게).
//   collapsible  접기 단추("-", 접히면 "+". 기본 true). 접히면 제목 줄만 남고(다른 자식은 숨김, 높이는 내용대로) 창에 클래스 collapsed.
//   closable  닫기 단추("x", 기본 false). 창은 CLOSE 만 냅니다.
//   크기는 다른 성분과 같은 속성(width·height·min-*·max-*)이고, 부모의 내용 상자를 넘으면 그만큼 줄입니다(최소 크기까지). 처음 자리는
//   배치(anchor·margin)대로, 옮긴 뒤에는 옮긴 자리(부모 내용 상자 기준)입니다. 어느 쪽이든 부모 밖으로 나가면 안으로 밀고, 부모가 다시
//   넓어지면 그 자리로 돌아갑니다. 옮기기는 offset 으로만 하므로(다시 놓지 않음) rect() 는 옮기기 전의 것이고, offset 속성·setOffset 은
//   창이 덮어씁니다.
//   끄는 동안 제목 줄에 클래스 dragging. 끌어서 자리나 크기가 바뀌었으면 끝날 때, 단추로 접거나 펴면 그때 CHANGE(value 없음 — state 로 읽음).
// tree      트리 보기(ui::TreeView). 항목은 코드로(addItem). 보이는 행만 그리고, 글은 text 처럼 font·font-size·font-mode·text-color 를 씁니다
//           (한 줄, 세로 가운데). 자기 그림이라 스스로 자르지 않으므로 스크롤은 행 단위로 맞추고 상자를 넘는 행은 그리지 않습니다.
//   row-height  행 높이(기본 20).   indent  깊이마다 들임(기본 16, 펼침 화살표도 이 폭).
//   selection-color  고른 행 배경(기본 "#3366CC80").   arrow-color  화살표(기본 = text-color).
//   누름: 화살표 칸이면 펼침/접음, 아니면 고름. 같은 행을 0.4 초 안에 두 번 누르면 펼침/접음. 휠로 스크롤(눈금 하나 = 행 셋).
//   키(포커스 중): 위·아래 이동, 왼쪽 접음(접혀 있으면 부모로), 오른쪽 펼침(펼쳐 있으면 첫 자식으로), Home·End. 고른 행은 보이게 당김.
//   고름이 사용자 조작으로 바뀌면 CHANGE(value = 항목 번호, 없으면 -1).
// menu      바로가기 메뉴(ui::ContextMenu). 마크업에 두면 닫힌 동안 보이지 않고, open(pos, items) 로 대상 좌표 pos 에 항목 목록을 층(아래
//           막음)으로 띄웁니다(대상 밖으로 나가면 안쪽으로 밂). 성분 자신이 목록 상자(background·padding)이고 항목은 button(클래스 menu-item,
//           hover 등은 button 그대로). 항목을 누르면 닫고 CHANGE(value = 항목 번호), 밖을 누르거나 Escape 면 닫기만(이벤트 없음).
//           setItemEnabled 로 끈 항목은 클래스 disabled 이고 누를 수 없습니다.
// number    끌어 바꾸는 숫자 칸(ui::NumberField). text 처럼 값을 글로 보입니다. 가로로 끌면(drag-threshold 넘게) 픽셀 → UI 단위마다
//           drag-step 씩(Shift ×0.1, Control ×10) 바꾸고 CHANGE, 끌기를 끝내면 SUBMIT. 끌지 않고 떼면 입력 모드: 안에 input 을 만들어 포커스를
//           주고, Enter 면 확정(값이 바뀌면 CHANGE, 그다음 SUBMIT), 포커스를 잃으면 확정(SUBMIT 없음), Escape 면 취소. 숫자로 못 읽으면 그대로.
//   min·max(기본 없음)  value(값 속성)  drag-step(기본 0.01)  precision(소수 자릿수, 기본 3 — 지수 표기면 가수의 소수 자릿수)
//   scientific-above(기본 1e7 — |값| 이 이것을 넘으면 지수 표기, 0 이면 늘 지수, 음수는 틀린 값)  drag-threshold(기본 3).   끄는 동안 클래스 dragging.
// viewport  렌더 타깃 텍스처를 내용 상자에 늘여 그림(ui::Viewport, setTexture). 내용 상자의 픽셀 크기가 바뀌면 update 끝에 RESIZE(size).
//           포인터·키는 다른 성분처럼 올라갑니다.

#include "../core/yr_string.h"
#include "../core/yr_array.h"

#include "../core/yr_gfx_resource.h"
#include "../font/yr_text_layout.h"
#include "yr_ui_drive.h"
#include "yr_ui_element.h"
#include "yr_ui_syntax.h"

namespace yr {
    class Font;
}

namespace yr::ui {

    class Panel : public Element {};

    class Text : public Element {
    public:
        /// text 속성을 둡니다(setProperty("text", ...) 와 같음 — "@키" 도 풂).
        void setText(StringView text);
        /// 보이는 글(풀린 것).
        StringView shownText() const noexcept { return shown_; }

    protected:
        void onPropertiesResolved() override;
        void measureContent(float availWidth, float availHeight, float* width, float* height) override;
        void drawContent(DrawList* list) const override;
        /// "@키"·"@@" 를 문서의 문자열 표로 풉니다(표가 없으면 "@@" 만).
        StringView resolveText(StringView text) const;
        /// 픽셀 상자(0 이면 내용 크기)에 배치합니다. 지난번과 같으면 다시 하지 않습니다. 실패하면 false(결과는 빔).
        bool layoutText(float boxWidth, float boxHeight) const;
        /// 속성과 상관없이 이 글을 보입니다(다시 풀지 않고 다시 잼 — 드롭다운이 고른 항목에 씀). 빈 값도 글입니다.
        void setShownOverride(StringView text);


    protected:
        // 입력칸(TextField)이 같은 글꼴·배치를 씁니다.
        static constexpr uint32_t MAX_FONTS = 8;
        const Font* fonts_[MAX_FONTS] = {};
        uint32_t fontCount_ = 0;
        bool sdf_ = true;
        uint32_t color_ = 0xFFFFFFFFu;
        TextLayoutOptions options_;
        mutable TextLayout layout_;

        /// font-size(UI 단위). 트리 보기가 행 글자 크기로 씁니다.
        float fontSize_ = 16;

    private:
        StringView shown_;
        String override_;
        bool hasOverride_ = false;
        mutable bool cached_ = false, cachedOk_ = false;
        mutable float cachedWidth_ = 0, cachedHeight_ = 0, cachedSize_ = 0;
    };

    class Image : public Element {
    protected:
        void measureContent(float availWidth, float availHeight, float* width, float* height) override;
    };

    class Button : public Text {
    protected:
        bool onEvent(const Event& event) override;
#if YR_UI_DRIVE
        DriveResult onDrive(const DriveCommand& command, bool execute) override;
        bool onRecord(const Event& event, DriveCommand* command) const override;
#endif
        /// 눌렸을 때(기본: CLICK 을 냄).
        virtual void click();
        /// 이 이벤트의 target 이 이 성분이거나 층을 거치지 않은 하위인지.
        bool owns(const Event& event) const;

    private:
        bool pressing_ = false;
        int64_t pointer_ = 0;
    };

    class Check : public Button {
    public:
        bool checked() const noexcept { return checked_; }
        void setChecked(bool checked);

    protected:
        void onPropertiesResolved() override;
        void drawContent(DrawList* list) const override;
        void click() override;
#if YR_UI_DRIVE
        DriveResult onDrive(const DriveCommand& command, bool execute) override;
        bool onRecord(const Event& event, DriveCommand* command) const override;
#endif

    private:
        /// 사용자 조작으로 바꿈: 다르면 바꾸고 CHANGE.
        void change(bool checked);
        bool checked_ = false;
        String checkedText_;   // 마지막으로 따른 checked 속성 글
        uint32_t markColor_ = 0;
        bool hasMarkColor_ = false;
        const Atlas* markAtlas_ = nullptr;
        const Atlas::Region* markRegion_ = nullptr;
    };

    class TextField;

    /// 값 글 형식(spec-28 UV — slider·progress 가 씀, 사용자 성분도 씀). number 와 같은 이름의 precision·scientific-above 에
    /// prefix(앞글)·suffix(꼬리)·percent(백분율)를 더한 것.
    class ValueFormat {
    public:
        /// 소수 자릿수(0~9). hasPrecision 이 거짓이면 기본 3(쓰는 성분이 바꿀 수 있음 — slider 의 정수 step, progress 의 percent).
        int precision = 3;
        bool hasPrecision = false;
        /// |값| 이 이것을 넘으면 지수 표기(0 이면 늘).
        float scientificAbove = 1e7f;
        String prefix, suffix;
        bool percent = false;

        /// e 의 속성에서 읽습니다(없는 것은 기본, 틀린 값은 알리고 기본).
        void read(const Element& e);
        /// v 를 글로(percent 면 min~max 에 대한 백분율 + "%"). prefix + 수 + suffix.
        void write(float v, float min, float max, String* out) const;
        /// 수만(prefix·suffix·percent 없이 — 입력 모드의 처음 글).
        void writeNumber(float v, String* out) const;
    };

    enum class ValuePlace : uint8_t { THUMB, INSIDE, END };
    enum class ValueShow : uint8_t { ALWAYS, ACTIVE, NEVER };

    class Slider : public Text {
    public:
        float value() const noexcept { return value_; }
        /// 범위로 자르고 step 에 맞춥니다.
        void setValue(float value);
        /// 입력 모드인지.
        bool editing() const noexcept { return field_ != nullptr; }

    protected:
        void onPropertiesResolved() override;
        void measureContent(float availWidth, float availHeight, float* width, float* height) override;
        void drawContent(DrawList* list) const override;
        bool onEvent(const Event& event) override;
#if YR_UI_DRIVE
        DriveResult onDrive(const DriveCommand& command, bool execute) override;
        bool onRecord(const Event& event, DriveCommand* command) const override;
#endif
        bool arrangeChildren(const Rect& content) override;

    private:
        /// 입력 모드로(안에 input 을 만들고 포커스).
        void beginEdit();
        /// 입력 모드를 끝냄(commit 이면 글을 읽어 값으로, 바뀌면 CHANGE).
        void finishEdit(bool commit);
        /// 값이 old 에서 바뀌었으면 CHANGE.
        void emitChange(float old);
        /// 값 글을 다시 씀.
        void reformat();

        float min_ = 0, max_ = 1, step_ = 0, value_ = 0;
        ValueFormat format_;
        ValuePlace place_ = ValuePlace::END;
        ValueShow show_ = ValueShow::ALWAYS;
        float valueWidth_ = 48;
        bool valueEdit_ = true;   // value-edit: 직접 입력 길을 여는지(E7)
        String formatted_;
        TextField* field_ = nullptr;
        /// 마우스 두 번 누름(시각, 초 — 음수면 없음)·터치 길게 누름(누른 시각·자리·누르기 전 값, 아직 후보인지).
        double lastPress_ = -1;
        double pressTime_ = 0;
        vec2 pressPos_{};
        float pressValue_ = 0;
        bool longPress_ = false;
        String valueText_;
        float thumbWidth_ = -1;   // UI 단위, 음수면 내용 상자 높이
        uint32_t fillColor_ = 0, thumbColor_ = 0;
        float fillRadius_[4] = { 0, 0, 0, 0 }, thumbRadius_[4] = { 0, 0, 0, 0 };   // UI 단위
        bool hasFillRadius_ = false;   // 없으면 바탕의 radius 를 따름
        bool hasFillColor_ = false, hasThumbColor_ = false;
        const Atlas* fillAtlas_ = nullptr;
        const Atlas::Region* fillRegion_ = nullptr;
        const Atlas* thumbAtlas_ = nullptr;
        const Atlas::Region* thumbRegion_ = nullptr;
        bool dragging_ = false;
        int64_t pointer_ = 0;
    };

    class Progress : public Text {
    public:
        float value() const noexcept { return value_; }
        void setValue(float value);

    protected:
        void onPropertiesResolved() override;
        void measureContent(float availWidth, float availHeight, float* width, float* height) override;
        void drawContent(DrawList* list) const override;
        bool onEvent(const Event& event) override;

    private:
        void reformat();

        float min_ = 0, max_ = 1, value_ = 0;
        ValueFormat format_;
        ValuePlace place_ = ValuePlace::INSIDE;
        ValueShow show_ = ValueShow::ALWAYS;
        float valueWidth_ = 48;
        String formatted_;
        String valueText_;
        uint32_t fillColor_ = 0;
        float fillRadius_[4] = { 0, 0, 0, 0 };   // UI 단위
        bool hasFillRadius_ = false;   // 없으면 바탕의 radius 를 따름
        bool hasFillColor_ = false;
        const Atlas* fillAtlas_ = nullptr;
        const Atlas::Region* fillRegion_ = nullptr;
    };

    class ScrollList : public Element {
    public:
        /// 위치(UI 단위). 0 ~ 가장 큰 위치로 자릅니다(마지막 update 의 놓기 기준).
        float scroll() const noexcept { return scroll_; }
        void setScroll(float y);
        /// 가장 큰 위치(내용 높이 − 보기 높이, 0 이상).
        float maxScroll() const;

    protected:
        void onPropertiesResolved() override;
        void drawOverlay(DrawList* list) const override;
        bool hitOverlay(vec2 local, int64_t pointer) const override;
        void onArranged() override;
        bool onEvent(const Event& event) override;

    private:
        float scroll_ = 0;
        String scrollText_;
        float wheelStep_ = 40, dragThreshold_ = 8;
        bool tracking_ = false, dragging_ = false, stealing_ = false;
        int64_t pointer_ = 0;
        float startY_ = 0, startScroll_ = 0;
        bool touchOnly_ = false;   // drag-pointer="touch"
        uint32_t scrollbarColor_ = 0x60FFFFFFu;
        float scrollbarWidth_ = 6;
        bool barDragging_ = false;
        float barGrab_ = 0;        // 엄지 위쪽 끝에서 잡은 자리까지(픽셀)
    };

    class Dropdown : public Button {
    public:
        uint32_t selected() const noexcept { return selected_; }
        /// 범위 밖이면 그대로.
        void setSelected(uint32_t index);
        /// 항목을 코드로 둡니다(마크업의 option 대신). 펼쳐 있으면 닫습니다.
        void setOptions(const Array<String>& options);
        const Array<String>& options() const noexcept { return options_; }
        /// 항목 하나를 켜거나 끕니다(범위 밖이면 그대로). 끈 항목은 펼친 목록에서 고를 수 없습니다(이미 고른 것은 그대로 보임).
        void setOptionEnabled(size_t index, bool enabled);
        bool isOptionEnabled(size_t index) const noexcept { return index < optionOff_.size() && !optionOff_[index]; }
        bool isOpen() const noexcept { return list_ != nullptr; }
        void open();
        void close();

    protected:
        void onPropertiesResolved() override;
        bool onEvent(const Event& event) override;
#if YR_UI_DRIVE
        DriveResult onDrive(const DriveCommand& command, bool execute) override;
        bool onRecord(const Event& event, DriveCommand* command) const override;
#endif
        void click() override;

    private:
        /// 사용자 조작으로 고름: 펼쳐 있으면 닫고, 다르면 바꾸고 CHANGE.
        void choose(uint32_t index);
        Array<String> options_;
        Array<uint8_t> optionOff_;   // options_ 마다 1 = 끔(setOptionEnabled)
        bool codeOptions_ = false;
        uint32_t selected_ = 0;
        String selectedText_;
        Element* list_ = nullptr;
    };

    class Option : public Element {
    protected:
        void onPropertiesResolved() override;
    };

    class Input;

    /// 글을 받는 성분(input·textarea)의 공통 바탕(spec-48 ME 축 6). ui::Input 은 포커스가 이것이면 창의 소프트 키보드·조합·캐럿 자리·
    /// 클립보드를 잇습니다(yr_ui_input.h). 마크업 이름은 없습니다.
    class TextInput : public Text {
        friend class Input;
    public:
        /// 캐럿 사각형(대상 좌표 픽셀, 성분의 변환 전 — 조합 중이면 조합 안 커서 자리). update 뒤에 맞습니다.
        virtual Rect caretRect() const = 0;
        /// 늘 IBEAM.
        CursorShape cursorAt(vec2 pos) const override;

    protected:
        /// 붙이기(ui::Input 이 클립보드 글을 받아 부름).
        virtual void pasteText(StringView textu8) = 0;
        /// IME 버퍼에 줄 글과 선택(android R2 — 이미 있던 글을 소프트 키보드로 지울 수 있게). 글은 다음 편집까지 삽니다.
        virtual void textContext(const char32_t** chars, size_t* count, uint32_t* anchor, uint32_t* caret) const = 0;

        // 키 처리가 남기고 ui::Input 이 창에 잇는 것
        String clipboardOut_;
        bool hasClipboardOut_ = false, pasteWanted_ = false;
    };

    class TextField : public TextInput {
    public:
        /// 지금 글(UTF-8, 조합 중 글은 뺌). 요소의 글(Element::text)을 가립니다.
        StringView text() const noexcept { return value_; }
        Rect caretRect() const override;

    protected:
        void onPropertiesResolved() override;
        void drawContent(DrawList* list) const override;
        bool onEvent(const Event& event) override;
#if YR_UI_DRIVE
        DriveResult onDrive(const DriveCommand& command, bool execute) override;
        bool onRecord(const Event& event, DriveCommand* command) const override;
#endif
        void pasteText(StringView textu8) override;
        void textContext(const char32_t** chars, size_t* count, uint32_t* anchor, uint32_t* caret) const override;

    private:
        /// 사용자 조작으로 글을 넣음(붙이기 규칙으로 거름): 선택 자리에, all 이면 글 전체 대신(같은 글이면 아무 일 없음). 바뀌면 CHANGE.
        void change(StringView textu8, bool all);
        /// 선택을 지우고 캐럿 자리에 넣음(사용자 조작). 바뀌었으면 true.
        bool replaceSelection(const char32_t* chars, size_t count);
        /// 보이는 글(확정 + 캐럿 자리의 조합)을 다시 만들고 배치를 더럽힘.
        void rebuild();
        /// 배치(한 줄)하고 밀기를 캐럿이 보이게 맞춤. 내용 상자 왼쪽 위(x, y)와 너비를 냄. 배치 실패면 false.
        bool place(float* x, float* y, float* width) const;
        /// 보이는 글의 코드 포인트 경계 i 의 펜 x(배치 기준, place 뒤).
        float caretX(uint32_t i) const;

        Array<char32_t> chars_;     // 확정 글
        String value_;               // chars_ 의 UTF-8
        String valueText_;           // 마지막으로 따른 text 속성 글
        bool followed_ = false;           // text 속성을 한 번이라도 따랐는지
        uint32_t caret_ = 0, anchor_ = 0; // 코드 포인트 번호(선택 = 둘 사이)
        Array<char32_t> comp_;      // 조합 중 글(캐럿 자리에 보임)
        uint32_t compCursor_ = 0;
        bool shift_ = false, ctrl_ = false, pressing_ = false;
        int64_t pointer_ = 0;
        uint32_t caretColor_ = 0xFFFFFFFFu, selectionColor_ = 0x80CC6633u;
        bool hasCaretColor_ = false;
        mutable float scroll_ = 0;        // 가로 밀기(픽셀)
    };

    /// 여러 줄 글의 자리: 줄 번호와 그 줄 안 코드 포인트 번호(0 ~ 줄 길이).
    struct TextPosition {
        uint32_t line = 0;
        uint32_t column = 0;
    };

    /// 여백 표식(spec-48 ME5 — 오류 줄 등). 색은 RGBA8(R 이 낮은 바이트), 0 이면 그것은 안 칠함.
    struct TextMark {
        uint32_t line = 0;
        /// 여백 왼쪽 칸에 칠하는 막대 색(line-numbers 가 꺼져 여백이 없으면 안 보임).
        uint32_t gutterColor = 0;
        /// 그 줄 배경 색(선택·글자 뒤).
        uint32_t lineColor = 0;
        /// 앱이 markAt 으로 읽는 글(성분은 그리지 않음).
        StringView message;
    };

    class TextArea : public TextInput {
    public:
        /// 지금 글 전체(UTF-8, 줄은 '\n' 으로 이음, 조합 중 글은 뺌). 편집 뒤 처음 부를 때 만들고 다음 편집까지 유효합니다.
        StringView text() const;
        /// 줄 수(1 이상 — 빈 글도 빈 줄 하나).
        uint32_t lineCount() const noexcept { return uint32_t(lines_.size()); }
        /// 줄 i 의 코드 포인트(줄바꿈 없음). 범위 밖이면 빈 배열.
        const Array<char32_t>& line(uint32_t i) const noexcept;
        TextPosition caret() const noexcept { return caret_; }
        /// 선택의 다른 끝(선택이 없으면 caret 과 같음).
        TextPosition anchor() const noexcept { return anchor_; }
        /// 캐럿을 옮깁니다(범위로 자름). extend 면 anchor 는 그대로(선택 넓힘), 아니면 같이 옮김. 캐럿이 보이게 스크롤합니다.
        void setCaret(TextPosition pos, bool extend);
        /// 되돌리기·다시 하기. 기록이 없으면 false. 코드가 부른 것이라 CHANGE 는 내지 않습니다.
        bool undo();
        bool redo();
        bool canUndo() const noexcept { return !undo_.empty(); }
        bool canRedo() const noexcept { return !redo_.empty(); }
        /// 스크롤(내용 상자 기준 픽셀, 왼쪽 위가 0). 마지막 그리기 기준의 범위로 자릅니다.
        float scrollX() const noexcept { return scrollX_; }
        float scrollY() const noexcept { return scrollY_; }
        void setScroll(float x, float y);
        Rect caretRect() const override;
        /// 색칠 표(spec-48 ME4). nullptr 이면 색칠 없음. 표는 이 성분보다 오래 살아야 합니다(내장 표 SYNTAX_GLSL 꼴은 늘 삶).
        /// 코드가 정한 것이 syntax 속성보다 앞섭니다(속성 글이 바뀌면 다시 속성을 따름).
        void setSyntax(const SyntaxTable* table);
        const SyntaxTable* syntax() const noexcept { return syntax_; }
        /// 여백 표식(ME5)을 통째로 바꿉니다(message 글은 복사). 글을 고치면 표식 줄이 따라 움직이고, 표식 줄이 통째로 지워지면 표식도 지웁니다.
        /// text 속성으로 글을 통째로 바꾸면 표식을 비웁니다(그 뒤에 다시 다세요). 되돌리기는 지운 표식을 살리지 않습니다.
        void setMarks(const TextMark* marks, size_t count);
        /// 줄 line 의 첫 표식(없으면 nullptr). 돌려준 것과 그 message 는 다음 setMarks·편집까지 유효합니다.
        const TextMark* markAt(uint32_t line) const noexcept;
        const TextMark* marks() const noexcept { return marks_.data(); }
        uint32_t markCount() const noexcept { return uint32_t(marks_.size()); }

    protected:
        void onPropertiesResolved() override;
        void measureContent(float availWidth, float availHeight, float* width, float* height) override;
        void drawContent(DrawList* list) const override;
        bool onEvent(const Event& event) override;
#if YR_UI_DRIVE
        DriveResult onDrive(const DriveCommand& command, bool execute) override;
        bool onRecord(const Event& event, DriveCommand* command) const override;
#endif
        void pasteText(StringView textu8) override;
        void textContext(const char32_t** chars, size_t* count, uint32_t* anchor, uint32_t* caret) const override;

    private:
        /// 사용자 조작으로 글을 넣음(붙이기 규칙으로 거름, 되돌리기 하나): 선택 자리에, all 이면 글 전체 대신(같은 글이면 아무 일 없음). 바뀌면 CHANGE.
        void change(StringView textu8, bool all);
        /// 배치 셈(place 가 채움). 픽셀, 성분의 놓인 좌표.
        struct Place {
            /// 글 보기 상자(내용 상자에서 스크롤 막대를 뺀 것).
            float x = 0, y = 0, width = 0, height = 0;
            /// 여백(줄 번호 칸) 왼쪽 끝과 폭(line-numbers 가 꺼지면 0)·줄 번호 자릿수. x 는 여백 오른쪽에서 시작.
            float gutterX = 0, gutter = 0;
            uint32_t digits = 0;
            /// 칸 너비·줄 높이·줄 위에서 기준선까지·글자 크기.
            float cell = 0, lineHeight = 0, ascent = 0, size = 0;
            /// 글꼴마다 쓸 굽기(FONT_NO_STRIKE 면 그 글꼴은 안 씀).
            uint32_t strikes[MAX_FONTS] = {};
            /// 막대가 보이는지와 굵기.
            bool vbar = false, hbar = false;
            float bar = 0;
            /// 내용 전체 크기.
            float contentWidth = 0, contentHeight = 0;
        };
        /// 되돌리기 하나: at 에서 removed 를 지우고 inserted 를 넣은 편집(글은 '\n' 으로 줄을 나눔).
        struct Edit {
            TextPosition at;
            Array<char32_t> removed, inserted;
            TextPosition caretBefore, anchorBefore, caretAfter, anchorAfter;
            /// 이어 친 글자 묶음(다음 글자를 여기에 붙일 수 있음).
            bool typing = false;
        };
        enum class Record : uint8_t { EDIT, TYPING, NONE };

        /// [a, b) 를 지우고 chars 를 넣습니다('\n' 은 줄 나눔). 캐럿·anchor 는 넣은 글 끝. record 가 EDIT·TYPING 이면 되돌리기에 남기고
        /// (TYPING 은 앞 묶음에 붙일 수 있으면 붙임) 다시 하기를 비웁니다. 바뀌었으면 true.
        bool replace(TextPosition a, TextPosition b, const char32_t* chars, size_t count, Record record);
        /// 배치 셈. 글꼴이 없거나 루트가 없으면 false. 스크롤을 범위로 자릅니다.
        bool place(Place* out) const;
        /// 줄 line 의 열 column 앞까지의 칸 수(탭은 다음 멈춤까지, 넓은 글자 2칸).
        uint32_t cellOf(uint32_t line, uint32_t column) const;
        /// 줄 line 에서 칸 위치 cells(소수 — 칸 가운데를 넘으면 다음 경계)에 가장 가까운 열.
        uint32_t columnAt(uint32_t line, float cells) const;
        /// 캐럿(조합 중이면 조합 안 커서)이 보기 상자 안에 오게 스크롤합니다.
        void keepCaretVisible();

        Array<Array<char32_t>> lines_;
        TextPosition caret_, anchor_;
        Array<char32_t> comp_;            // 조합 중 글(캐럿 자리에 보임)
        uint32_t compCursor_ = 0;
        String valueText_;                // 마지막으로 따른 text 속성 글
        bool followed_ = false;
        mutable String text_;             // text() 캐시
        mutable bool textValid_ = false;
        mutable uint32_t maxCells_ = 0;   // 가장 긴 줄의 칸 수
        mutable bool maxCellsValid_ = false;
        Array<Edit> undo_, redo_;
        uint32_t undoLimit_ = 1000;
        uint32_t tabSize_ = 4;
        bool insertSpaces_ = true;
        uint32_t caretColor_ = 0xFFFFFFFFu, selectionColor_ = 0x80CC6633u, scrollbarColor_ = 0x60FFFFFFu;
        bool hasCaretColor_ = false;
        float scrollbarWidth_ = 6;        // UI 단위
        mutable float scrollX_ = 0, scrollY_ = 0;
        bool shift_ = false, ctrl_ = false, pressing_ = false;
        int64_t pointer_ = 0;
        uint8_t dragBar_ = 0;             // 0 없음, 1 세로 막대, 2 가로 막대
        float barGrab_ = 0;               // 막대 끌기: 누른 자리 − 엄지 시작(픽셀)
        uint8_t clicks_ = 0;              // 이어 누른 수(1 글자, 2 낱말, 3 줄)
        double lastClick_ = -1;
        TextPosition clickAt_, dragFrom_, dragTo_;   // 누른 자리와 그 단위(낱말·줄)의 처음·끝
        bool hasPreferred_ = false;       // 위·아래 이동의 칸 위치
        float preferredCell_ = 0;
        // 색칠(ME4): 줄마다 끝 상태(lexSyntaxLine), 다시 읽을 첫 줄과 그 편집이 닿은 마지막 줄(여기까지는 끝 상태가 같아도 계속 읽음).
        // 그리기가 보이는 줄까지만 읽고, 끝 상태가 같아지면 멈춥니다(같아지기 전에 보이는 줄이 끝나면 다음 줄부터 남겨 둠).
        const SyntaxTable* syntax_ = nullptr;
        String syntaxName_;               // 마지막으로 따른 syntax 속성 글
        mutable Array<uint8_t> lineStates_;
        mutable uint32_t syntaxFrom_ = 0, syntaxTo_ = 0;
        mutable bool syntaxDirty_ = false;
        mutable Array<SyntaxKind> kinds_; // 그리기 줄 하나의 종류(재사용)
        uint32_t syntaxColors_[SYNTAX_KIND_COUNT] = {};
        uint32_t hasSyntaxColor_ = 0;     // 종류마다 비트(없으면 text-color)
        // 여백(ME5): 줄 번호·표식. 표식 message 는 markText_ 안을 가리킴.
        bool lineNumbers_ = true;
        uint32_t gutterColor_ = 0, gutterBackground_ = 0;
        bool hasGutterColor_ = false;
        Array<TextMark> marks_;
        String markText_;
    };

    class Split : public Element {
    public:
        float ratio() const noexcept { return ratio_; }
        /// 0~1 로 자릅니다. CHANGE 는 내지 않습니다.
        void setRatio(float ratio);
        /// 손잡이(split 이 맞은 리프이거나 끄는 중): row 면 RESIZE_EW, column 이면 RESIZE_NS.
        CursorShape cursorAt(vec2 pos) const override;

    protected:
        void onPropertiesResolved() override;
        bool arrangeChildren(const Rect& content) override;
        void drawContent(DrawList* list) const override;
        bool onEvent(const Event& event) override;

    private:
        bool column_ = false;
        float ratio_ = 0.5f;
        String ratioText_;
        float minSize_ = 24, handleSize_ = 4;
        uint32_t handleColor_ = 0;
        bool hasHandleColor_ = false;
        /// 마지막 놓기의 내용 상자와 손잡이(UI 단위, 루트 대상 원점 기준).
        Rect content_, handle_;
        bool dragging_ = false;
        int64_t pointer_ = 0;
        /// 누른 자리와 손잡이 앞 끝의 거리(UI 단위).
        float grab_ = 0;
    };

    class TabGroup : public Element {
    public:
        uint32_t selected() const noexcept { return selected_; }
        /// 범위 밖이면 그대로. CHANGE 는 내지 않습니다.
        void setSelected(uint32_t index);
        /// 쪽(머리줄·미리보기를 뺀 자식) 수와 i 번째 쪽.
        size_t pageCount() const;
        Element* page(size_t i) const;

    protected:
        void onPropertiesResolved() override;
        void onChildrenChanged() override;
        void onArranged() override;
        bool onEvent(const Event& event) override;
#if YR_UI_DRIVE
        DriveResult onDrive(const DriveCommand& command, bool execute) override;
        bool onRecord(const Event& event, DriveCommand* command) const override;
#endif
    public:
        /// 탭을 끄는 동안 MOVE(놓을 자리 위) / NOT_ALLOWED, 아니면 cursor 속성.
        CursorShape cursorAt(vec2 pos) const override;

    private:
        /// 머리줄·쪽의 visible 을 쪽 목록에 맞춤.
        void sync();
        /// 사용자 조작으로 고름: 다르면 바꾸고 CHANGE.
        void choose(uint32_t index);
        Element* bar_ = nullptr;
        Element* preview_ = nullptr;
        /// 끄는 동안의 겹(스타일 없는 panel — 층): 유령(text.dock-ghost)과 안내 칸들(panel.dock-guide, 칸이 모자라면 늘림).
        Element* overlay_ = nullptr;
        Element* ghost_ = nullptr;
        Array<Element*> guides_;
        /// 마지막 움직임에 놓을 자리가 있었는지(커서 모양).
        bool dropOk_ = false;
        uint32_t selected_ = 0;
        String selectedText_;
        /// 고른 쪽(쪽 목록이 바뀌어도 같은 쪽을 고르게).
        const Element* selectedPage_ = nullptr;
        bool syncing_ = false;
        // ---- 탭 끌기 ----
        bool tracking_ = false, dragging_ = false;
        int64_t pointer_ = 0;
        vec2 start_{ 0, 0 };
        size_t dragPage_ = 0;
    };

    /// 떠 있는 창의 상태(UI 단위라 배율이 달라도 됨). 저장은 응용이 합니다. 기본값은 "배치대로".
    struct WindowState {
        /// placed 면 자리(부모 내용 상자 기준).
        bool placed = false;
        vec2 position{ 0, 0 };
        /// 정한 크기. 0 인 축은 배치대로.
        vec2 size{ 0, 0 };
        bool collapsed = false;
    };

    class FloatingWindow : public Element {
    public:
        /// 지금 자리: 부모 내용 상자의 왼쪽 위부터 창의 왼쪽 위까지(UI 단위, 마지막 update 기준).
        vec2 position() const;
        /// 자리를 정합니다(CHANGE 없음). 부모 밖이면 안으로 밀어 보이지만 준 값은 기억합니다.
        void setPosition(vec2 p);
        /// 창인 형제들 가운데 맨 앞으로.
        void bringToFront() { raise(); }
        /// 기억한 상태(부모가 좁아 밀리거나 줄어든 것은 넣지 않음).
        WindowState state() const;
        /// 상태를 넣습니다(CHANGE 없음). 크기·접힘은 다음 update 에 보입니다.
        void setState(const WindowState& state);
        bool collapsed() const noexcept { return collapsed_; }
        /// 접거나 폅니다(CHANGE 없음). 제목 줄이 없는 동안은 접히지 않은 것처럼 보입니다.
        void setCollapsed(bool collapsed);
        CursorShape cursorAt(vec2 pos) const override;

    protected:
        void onPropertiesResolved() override;
        void onChildrenChanged() override;
        void onArranged() override;
        bool onEvent(const Event& event) override;
#if YR_UI_DRIVE
        DriveResult onDrive(const DriveCommand& command, bool execute) override;
        bool onRecord(const Event& event, DriveCommand* command) const override;
#endif

    private:
        /// 기억한 자리(없으면 배치한 자리)를 부모 안으로 자르고 픽셀에 맞춰 offset 으로 옮깁니다.
        void settle();
        /// 사용자 조작으로 접거나 폄: 다르면 바꾸고 CHANGE.
        void change(bool collapsed);
        /// change 가 내는 CHANGE 인지(옮기기·크기의 것과 가름 — 녹화).
        bool collapsing_ = false;
        bool hitOverlay(vec2 local, int64_t pointer) const override { return resizeZone(local, pointer) != 0; }
        /// 놓인 좌표 local 의 크기 손잡이: 왼 1·위 2·오른 4·아래 8 의 합, 아니면 0.
        uint32_t resizeZone(vec2 local, int64_t pointer) const;
        Element* bar_ = nullptr;
        /// 제목 줄의 단추(bar_ 가 있을 때).
        Element *collapseButton_ = nullptr, *closeButton_ = nullptr;
        bool resizable_ = true, collapsible_ = true, closable_ = false;
        bool collapsed_ = false;
        float resizeWidth_ = 6, resizeWidthTouch_ = 16;
        /// 정한 크기(UI 단위, 0 인 축은 배치대로).
        float size_[2] = { 0, 0 };
        bool titled_ = false, movable_ = true;
        /// 사용자·코드가 정한 자리.
        bool placed_ = false;
        vec2 pos_{ 0, 0 };
        /// settle 이 낸 offset(다시 풀면 속성 값으로 돌아가므로 들고 있음).
        vec2 shift_{ 0, 0 };
        // ---- 옮기기 ----
        bool dragging_ = false, moved_ = false;
        int64_t pointer_ = 0;
        /// 누른 자리(부모의 놓인 좌표, 픽셀)와 그때의 자리(UI 단위).
        vec2 grabAt_{ 0, 0 }, grabPos_{ 0, 0 };
        // ---- 크기 조절(옮기기와 pointer_·moved_·grab* 를 함께 씀) ----
        uint32_t zone_ = 0;
        vec2 grabSize_{ 0, 0 };
    };

    class ContextMenu : public Element {
    public:
        /// 대상 좌표 pos 에 items 를 띄웁니다(열려 있으면 닫고 다시). 항목이 없으면 아무 일 없음.
        void open(vec2 pos, const Array<String>& items);
        void close();
        bool isOpen() const noexcept { return open_; }
        /// 열린 메뉴의 항목 하나를 켜고 끕니다(범위 밖이면 아무 일 없음).
        void setItemEnabled(size_t index, bool enabled);

    protected:
        void onPropertiesResolved() override;
        bool onEvent(const Event& event) override;
#if YR_UI_DRIVE
        DriveResult onDrive(const DriveCommand& command, bool execute) override;
        bool onRecord(const Event& event, DriveCommand* command) const override;
#endif
        void onArranged() override;

    private:
        /// 사용자 조작으로 고름: 닫고 CHANGE.
        void choose(uint32_t index);
        bool open_ = false;
        /// 띄운 자리(대상 좌표 픽셀). 놓인 뒤 대상 밖이면 안쪽으로 밂.
        vec2 at_{ 0, 0 };
    };

    class TreeView : public Text {
    public:
        static constexpr uint32_t NONE = 0xFFFFFFFFu;
        /// parent 의 마지막 자식으로 더하고 번호를 돌려줍니다(NONE 이면 맨 위). parent 가 없는 번호면 NONE.
        uint32_t addItem(uint32_t parent, StringView text);
        /// parent 의 position 번째 아이 자리에 넣습니다(넘으면 끝). 번호를 돌려주고, parent 가 없는 번호면 NONE.
        uint32_t insertItem(uint32_t parent, uint32_t position, StringView text);
        /// 항목(과 하위)을 parent 의 position 번째 아이 자리로 옮깁니다(position 은 옮긴 것을 뺀 차례, 넘으면 끝). 자기 하위로는 못 옮깁니다.
        bool moveItem(uint32_t item, uint32_t parent, uint32_t position);
        /// 흐린 글자로 그림(속성 dim-color, 없으면 글자색 반 투명도). 끌기는 그대로 됩니다(막는 것은 받는 쪽).
        void setItemDim(uint32_t item, bool dim);
        /// 항목과 그 하위를 뺍니다(번호는 다시 쓰일 수 있음). 고른 것이 그 안이면 고름이 없어집니다(CHANGE 없음).
        void removeItem(uint32_t item);
        void clear();
        void setItemText(uint32_t item, StringView text);
        bool expanded(uint32_t item) const;
        void setExpanded(uint32_t item, bool expanded);
        uint32_t selected() const noexcept { return selected_; }
        /// NONE 이면 고름을 뺌. 없는 번호면 그대로. 고른 행이 보이게 당기지는 않습니다. CHANGE 는 내지 않습니다.
        void setSelected(uint32_t item);
        /// 스크롤(UI 단위, 행 높이의 배수).
        float scroll() const noexcept { return scroll_; }
        /// 행 높이 배수로 내리고 0 ~ 가장 큰 위치로 자릅니다(마지막 update 의 놓기 기준).
        void setScroll(float y);

    protected:
        void onPropertiesResolved() override;
        void measureContent(float availWidth, float availHeight, float* width, float* height) override;
        void drawContent(DrawList* list) const override;
        bool onEvent(const Event& event) override;
#if YR_UI_DRIVE
        DriveResult onDrive(const DriveCommand& command, bool execute) override;
        bool onRecord(const Event& event, DriveCommand* command) const override;
#endif

    private:
        struct Item {
            String text;
            uint32_t parent = NONE, first = NONE, last = NONE, next = NONE, prev = NONE;
            bool expanded = false, alive = false, dim = false;
            /// 글 배치(그릴 때 채움, 크기가 바뀌면 다시).
            mutable TextLayout layout;
            mutable float laidSize = -1, laidHeight = -1;
            mutable bool laidOk = false;
        };
        /// 보이는 행 목록을 다시 셈(rowsDirty_ 일 때).
        void buildRows() const;
        /// 고른 항목이 before 에서 바뀌었으면 CHANGE.
        void emitChange(uint32_t before);
        Array<Item> items_;
        Array<uint32_t> free_;
        uint32_t firstRoot_ = NONE, lastRoot_ = NONE;
        uint32_t selected_ = NONE;
        mutable Array<uint32_t> rows_;
        mutable Array<uint32_t> depths_;
        mutable bool rowsDirty_ = true;
        float rowHeight_ = 20, indent_ = 16, scroll_ = 0;
        uint32_t selectionColor_ = 0x80CC6633u, arrowColor_ = 0xFFFFFFFFu;
        bool hasArrowColor_ = false;
        /// 두 번 누름 판정: 마지막으로 누른 행 항목과 시각(초).
        uint32_t lastPressItem_ = NONE;
        double lastPressTime_ = -1;
        /// 끌기(속성 draggable): 누른 항목·자리, 끄는 중 포인터가 트리 위면 놓일 자리(drop-color 로 그림).
        uint32_t dimColor_ = 0;
        bool hasDimColor_ = false, draggable_ = false;
        uint32_t dropColor_ = 0xFF3399FFu;
        uint32_t pressItem_ = NONE;
        int64_t pressPointer_ = 0;
        vec2 pressPos_{ 0, 0 };
        bool dragOut_ = false;
        uint32_t dropItem_ = NONE;
        DropPlace dropPlace_ = DropPlace::NONE;
    };

    class NumberField : public Text {
    public:
        float value() const noexcept { return value_; }
        /// min·max 로 자릅니다(유한하지 않으면 그대로). CHANGE 는 내지 않습니다.
        void setValue(float value);
        bool editing() const noexcept { return field_ != nullptr; }
        /// 끌어 바꾸는 칸이라 RESIZE_EW(입력 모드에서는 안의 input 이 맞음 — IBEAM).
        CursorShape cursorAt(vec2 pos) const override;

    protected:
        void onPropertiesResolved() override;
        bool onEvent(const Event& event) override;
#if YR_UI_DRIVE
        DriveResult onDrive(const DriveCommand& command, bool execute) override;
        bool onRecord(const Event& event, DriveCommand* command) const override;
#endif

    private:
        /// 입력 모드를 끝냄(commit 이면 글을 읽어 값으로).
        void finishEdit(bool commit, bool submit);
        /// 값이 old 에서 바뀌었으면 CHANGE, 이어서 submit 이면 SUBMIT.
        void emitChange(float old, bool submit);
        float value_ = 0, min_ = 0, max_ = 0, step_ = 0.01f, threshold_ = 3;
        /// scientific-above: |값| 이 이것을 넘으면 지수 표기(0 이면 늘).
        float scientificAbove_ = 1e7f;
        bool hasMin_ = false, hasMax_ = false;
        int precision_ = 3;
        String valueText_;
        /// 지금 값을 precision 자리로 쓴 글.
        String formatted_;
        bool pressing_ = false, dragging_ = false;
        int64_t pointer_ = 0;
        float startX_ = 0, lastX_ = 0;
        TextField* field_ = nullptr;
    };

    class Viewport : public Element {
    public:
        /// 그릴 텍스처(빈 핸들이면 그리지 않음). 목록이 핸들을 복사해 쥡니다.
        void setTexture(const Texture& texture);
        const Texture& texture() const noexcept { return texture_; }
        /// 마지막 update 의 내용 상자 픽셀 크기.
        uint32_t pixelWidth() const noexcept { return pixelWidth_; }
        uint32_t pixelHeight() const noexcept { return pixelHeight_; }

    protected:
        void onPropertiesResolved() override;
        void onArranged() override;
        void drawContent(DrawList* list) const override;

    private:
        Texture texture_;
        uint32_t pixelWidth_ = 0, pixelHeight_ = 0;
    };
}

#endif // YR_UI_COMPONENTS_H_
