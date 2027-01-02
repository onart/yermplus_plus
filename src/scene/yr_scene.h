#ifndef YR_SCENE_H_
#define YR_SCENE_H_

// 렌더 씬: 그릴 것의 목록과 그 월드 경계. 엔티티 수명·로드와는 무관한 렌더용 보기입니다.
//
//   소속    push. 렌더 항목(RenderItem3D)을 윗단이 씬에 등록(add)하고, 항목이 소멸하면 등록된 모든 씬에서 빠집니다.
//           씬이 먼저 소멸하면 남은 항목의 등록을 지웁니다. 한 항목을 씬 여럿에 등록할 수 있습니다(씬마다 한 번).
//   값      pull. 씬은 항목의 출처(source)에서 Transform 의 전역 행렬을 당겨 월드 경계를 만듭니다.
//   출처    항목·씬의 템플릿 인자(Source)로 고릅니다. 한 씬의 항목은 출처 타입이 모두 같습니다.
//             TransformTap<3>       말단(16B). 어떤 커버리지의 Transform 에도 붙고, 부모가 소멸하면 항등이 됩니다. 기본.
//             TransformRef<3, C>    커버리지를 C 하나로 약속한 쪽(8B). 계층에 끼지 않고(부모의 자식 칸·dirty 전파 없음)
//                                   당길 때 커버리지 분기도 없습니다. 가리키는 Transform 은 가리키는 동안 살아 있어야 합니다.
//           보기(컬링·공급)는 출처와 무관한 기반 Scene3DBase·RenderItem3DBase 만 봅니다.
//   움직임 구분 항목의 성질입니다(SceneMotion, 씬마다 다르지 않음). 윗단이 정하고 엔진은 추측하지 않습니다. 기본 DYNAMIC.
//             STATIC   첫 씬 갱신에서 한 번 당기고 다시 보지 않습니다. 등록 뒤 움직이면 계약 위반(디버그에서 알림).
//             DYNAMIC  매 씬 갱신마다 당겨 비교 없이 다시 씁니다.
//             SEMI     매 씬 갱신마다 당겨 그 씬이 직전에 쓴 행렬과 비교하고, 다를 때만 다시 씁니다.
//           등록된 동안에는 구분을 바꿀 수 없습니다(모든 씬에서 빼고 바꾼 뒤 다시 등록).
//           STATIC·SEMI 는 행렬만 보므로, 등록 뒤 지역 경계 값을 바꾸면 행렬이 바뀔 때까지 반영되지 않습니다(바로 반영하려면 빼고 다시 등록).
//           씬은 말단의 dirty 로 변경을 판정하지 않습니다(씬 여럿에 등록해도 서로 방해하지 않음). STATIC 검사(디버그)는
//           말단이면 dirty 를 읽기만 하고, TransformRef 면 매 갱신 당겨 첫 당김 때의 행렬과 비교합니다.
//   경계    씬마다 종류 하나를 고릅니다(SceneBounds). 항목도 지역 경계를 종류 하나로 들고, 종류가 같은 씬에만 등록됩니다.
//           등록된 동안에는 경계 종류를 바꿀 수 없습니다(같은 종류 안에서 값 바꾸기는 됨).
//   시간    씬은 실행 그래프(ExecGraph)의 노드이고 씬 갱신이 그 실행입니다. 보기가 addScene 으로 씬을 자기 선행에 겁니다(아래 "보기").
//           그래서 싱크에서 보기를 거쳐 닿는 씬만 돌고, 돌리는 쪽이 0 이 아닌 번호를 주면(프레임 트리거는 Context::frameSN) 보기 여럿이
//           봐도 프레임에 한 번입니다. 0 이면 닿는 경로마다 다시 갱신합니다. 어느 보기에서도 닿지 않는 씬은 쉬고, **그 동안 경계·세트 3 은
//           낡습니다**(쉬는 동안의 등록·해제·움직임은 다음에 닿을 때 따라잡음). 렌더 그래프는 수거 뒤(PRIORITY_RENDER)에 돌므로
//           이번 프레임에 죽은 항목은 이미 빠져 있습니다. 새로 등록한 항목은 다음 씬 갱신부터 경계 목록(bounds)에 들어갑니다.
//   스레드  전부 tick 스레드에서. 경계 목록은 다음 씬 갱신 전까지 읽기 전용이라, 그 사이에는 다른 스레드가 읽어도 됩니다.
//   세트 3  씬은 움직임 구분마다 물체 데이터(SceneInstanceData) 칸을 든 동적 UBO 와 그것 하나만 묶은 세트를 듭니다(instanceSet).
//           구획의 i 번 항목이 칸 i 입니다(그리기의 dynamicIndices). 셰이더는 세트 SCENE_INSTANCE_SET 에 동적 UBO 하나만 선언하고
//           블록 꼴을 SceneInstanceData 와 맞춥니다(std140). 다른 세트 구성이 달라도 같은 세트를 묶을 수 있습니다.
//             STATIC   고정 버퍼(링 없음). 등록·해제가 있던 씬 갱신에서 통째로 새로 만듭니다(세트 핸들이 바뀜).
//             DYNAMIC  갱신 가능 버퍼. 매 씬 갱신마다 모든 칸을 올립니다.
//             SEMI     갱신 가능 버퍼. 다시 쓴 칸(행렬·사용자 값이 바뀜, 구멍 메우기로 옮겨짐)만 올립니다.
//           DYNAMIC·SEMI 는 칸이 모자라면 두 배로 새로 만들고(세트 핸들이 바뀜) 모든 칸을 다시 올립니다. 처음 크기는 reserve 로.
//           그래서 세트는 그릴 때마다 씬에서 다시 읽습니다. 디바이스가 없거나 생성이 실패하면 세트는 빈 핸들이고 경계·목록은 그대로
//           돌며, 다음 씬 갱신에서 다시 시도합니다(원인은 Graphics::lastResult, 디바이스가 있는데 실패하면 디버그에서 알림).
//
// 보기(View3D): 카메라 하나로 씬 여럿을 보고, 공급할 패스 노드들에 맞춰 세트 1 을 만들고, (씬, 구분)마다 컬링합니다.
//   씬·보기  다대다. 보기에 씬을 더한 순서가 쌓기 순서입니다. 씬이 먼저 소멸하면 그것을 보던 보기에서 빠지고, 보기가 먼저 소멸하면
//           씬들에서 빠집니다.
//   시간    보기도 실행 그래프의 노드이고 보기 갱신(카메라를 당기고, 세트 1 칸을 쓰고, 컬링·정렬하고, 머티리얼을 prepare)이 그 실행입니다.
//           선행은 본 씬들뿐이고(키 = 씬 번호, 보기의 키 공간이라 윗단 키와 부딪히지 않음), addTarget 이 보기를 노드의 선행으로 겁니다.
//           그래서 노드가 기록하기 전에 보기와 그 씬들이 끝나 있습니다. 보기·씬은 ExecGraph 를 비공개로 이어 윗단이 직접 선행을 걸거나
//           얼리지 못합니다(freeze 는 setEnabled 가 목록과 함께 다룸). 그래프 구조를 바꾸므로 addScene·removeScene·addTarget·removeTarget·
//           precede·unprecede 는 그래프 실행 중(어떤 노드의 execute 안)에 부르지 않습니다(ExecGraph 의 규칙, 디버그 로그).
//           꺼진 보기(setEnabled(false))는 얼어서 돌지 않고(그 보기로만 닿던 씬도) 보이는 목록이 그 자리에서 빕니다. 노드는 돌지만
//           아무것도 그리지 않습니다. 켜면 다음 실행부터 다시 돕니다.
//   병렬    병렬 기록 노드(GfxGraph::setParallel)가 갈래 여럿에 있으면, 앞 갈래의 노드가 기록을 던진 뒤 뒤 갈래의 씬·보기 갱신이
//           버퍼를 고치느라 그 기록을 기다립니다(결과는 같고 느려짐). 그때는 윗단이 빈 합류 노드 J 를 싱크의 가장 작은 키 선행으로 두고
//           보기마다 precede(&J, k) 를 겁니다. 모든 씬·보기 갱신이 첫 기록을 던지기 전에 끝나 기다림이 없어집니다(addTarget 의 선행은
//           그대로 안전망이고, 번호가 0 이 아니면 두 번 돌지 않음). 보기 하나·갈래 하나면 필요 없습니다.
//   세트 1  공급할 노드(addTarget)의 패스마다 (클립 규약, 회전, 크기) 조합을 모으고, (씬, 조합)마다 칸 하나(3248B)를 씁니다. 칸은
//           SceneViewData(조합의 값) 바로 뒤에 SceneLightBlock(그 씬의 보이는 빛)이 오는 꼴이고, 번호는 씬 번호 × 조합 수 + 조합 번호
//           입니다(씬이 없어도 씬 0 자리 칸은 있고 빛 수는 0). record 는 viewSlot(pass, 씬 번호) 로 칸만 고릅니다. 화면 패스는 노드가
//           마지막으로 만든 값이라, 스왑체인을 다시 만든 프레임에는 맞는 조합이 없을 수 있고 그때는 같은 규약·회전의 조합을 씁니다
//           (한 프레임 비율이 어긋남). 세트는 동적 UBO 하나(바인딩 0) + 그림자 아틀라스 깊이 텍스처(1) + 비교 샘플러(2)이고, 셰이더는
//           세트 SCENE_VIEW_SET 에 블록 꼴을 SceneViewData(+ 빛을 쓰면 SceneLightBlock)와 맞춰(std140) 선언하고 텍스처·샘플러도 늘
//           선언합니다(레이아웃이 하나라야 같은 세트를 묶음). 빛을 쓰지 않는 셰이더는 블록의 앞 SceneViewData 만 선언해도 됩니다.
//           칸이 모자라면 두 배로 새로 만들어(세트 핸들이 바뀜) 그릴 때마다 다시 읽습니다. 실패는 세트 3 과 같게 다룹니다.
//   빛      빛(SceneLight)은 항목과 같은 꼴로 씬에 등록합니다(소속 push·값 pull·출처·움직임 구분·씬 여럿). 지역 경계는 없고, 씬 갱신이
//           출처의 위치·+Z 방향(크기는 보지 않음)과 빛의 값으로 월드 값(SceneLightData)과 컬링 구(점광은 범위 구, 스폿은 원뿔을 감싼 구)를
//           만듭니다. 빛의 값(종류·색·세기·범위·각)의 반영 시점은 항목의 사용자 값과 같습니다(DYNAMIC 은 다음 씬 갱신, SEMI 는 행렬이나
//           값이 바뀐 갱신, STATIC 은 첫 당김 때의 값). 보기 갱신이 (보기, 씬)마다 구를 컬링하고(방향광은 늘 보임), 상한
//           SCENE_LIGHT_MAX 를 넘으면 방향광 → 세기(세기 × 색의 가장 큰 성분) / 거리² 큰 순으로 자릅니다. 거리는 카메라에서 컬링 구의
//           겉까지이고(구 안이면 0.01 로 봄), 같으면 구분·번호 순입니다. 고른 빛은 그 순서대로 세트 1 칸의 빛 블록에 들어갑니다.
//           빛의 등록·해제는 씬의 revision 을 바꾸지 않습니다(빛 블록은 보기 갱신 때의 사본이라 컬링 결과를 무효로 하지 않음).
//           빛 블록을 읽지 않는 보기(그림자 보기 등)는 setLightsEnabled(false) 로 빛 고르기를 건너뜁니다(빛·그림자 칸 0, 환경광은 그대로).
//   가리개  CPU 가림의 가리개(SceneOccluder)도 항목과 같은 꼴로 씬에 등록합니다(소속 push·값 pull·출처·움직임 구분·씬 여럿).
//           모양은 지역 상자·사각형(지역 XY 면)·구 하나이고(OccluderShape, 메시는 자리만), 씬 갱신이 출처 행렬로 월드 모양
//           (SceneOccluderData: 상자는 평행육면체, 구는 행렬의 최소 배율(최소 특잇값)을 곱한 안쪽 반지름)과 그것을 감싸는 축 정렬
//           상자를 만듭니다. 가리개는 실제 물체 안쪽에 있다는 것을 윗단이 보장하는 데이터이고, 엔진은 받은 모양을 그대로 씁니다.
//           모양 값의 반영 시점은 빛의 값과 같습니다. 등록·해제는 씬의 revision 을 바꾸지 않습니다. GPU 로 올리지 않습니다.
//   그림자  그림자 보기는 보통 View3D 이고, 아틀라스 칸에 그리므로 투영을 행렬로 줍니다(setProjectionMatrix, 방향광 CSM 은 캐스케이드마다
//           보기 하나, 스폿은 칸 하나). 아틀라스는 깊이 타깃 하나(sampledAfter)를 칸으로 나눈 패스 노드이고, ShadowAtlas 가 그 노드의 기록
//           콜백으로서 보기마다 setViewport(칸) 뒤 보기의 record 를 부릅니다(보기는 addTarget(…, setRecorder = false)). 받는 쪽: 윗단이
//           빛에 칸(ShadowSlot: 같은 행렬 + 아틀라스 텍스처 좌표 + 캐스케이드 끝)을 주고(setShadow), 주 보기에 아틀라스를 줍니다
//           (setShadowAtlas). 보기 갱신이 고른 빛 순서로 칸을 빛 블록(shadows, 빛의 spot.z·w 가 가리킴)에 넣고, 셰이더가 세트 1 의 아틀라스를
//           비교 샘플러로 읽습니다(빌트인은 3×3 PCF, light_layout.glsl 의 yrShadow). 엔진은 그림자 보기·카메라를 만들지 않고 행렬은
//           윗단이 계산합니다(CSM 도우미 csmSplits·csmCascade, yr_lit.h). 연결은 그림자 보기 → 아틀라스 노드 → 주 패스 노드(윗단이
//           아틀라스 노드를 주 패스 노드의 선행으로)이고 보기 사이 순서는 필요 없습니다. 그림자 보기는 빛 블록을 읽지 않으므로
//           setLightsEnabled(false) 로 두면 빛 고르기 비용이 없습니다(엔진이 대신 끄지 않음).
//   가림    보기마다 윗단이 켭니다(setOcclusionEnabled, 기본 끔 — 엔진이 알아서 켜지 않음). 켜면 보기 갱신이 (보기, 씬)마다
//           절두체 컬링 바로 뒤에 그 씬의 가리개(머리말 "가리개")를 CPU 깊이 버퍼(OcclusionBuffer, 해상도 setOcclusionResolution)에 그리고
//           보이는 항목의 월드 경계를 시험해 다 가린 것을 뺍니다. 씬마다 버퍼를 지우므로 한 씬의 가리개는 그 씬의 항목만 가립니다.
//           가리개는 절두체에 걸린 것을 카메라에서 감싸는 상자까지의 거리가 가까운 순(같으면 구분·번호)으로 그리고, 그리기 전에 이미
//           그린 깊이로 자기 감싸는 상자를 먼저 시험해 다 가렸으면 건너뜁니다. 투영 크기(감싸는 상자를 담는 구의 지름 / 화면 높이)가
//           setOcclusionMinSize 보다 작은 가리개는 그리지 않고, setOcclusionBudget 이 0 이 아니면 그 수만큼 그린 뒤 멈춥니다(단위는
//           가리개 수 — 무거운 가리개를 고르는 것은 윗단 몫). 보수적입니다: 보이는 항목을 빼지 않고, 예산·최소 크기는 빼는 것을 줄이기만
//           합니다. 시점은 컬링 절두체와 같은 카메라·비율의 STANDARD 투영이라 패스 규약·회전과 무관합니다. 빼는 것은 보이는 번호(visible)
//           뿐이고 정렬·공급·prepare 는 그 결과를 씁니다.
//   forward+ 보기마다 윗단이 켭니다(setLightClustersEnabled, 기본 끔 — 끄면 위 "세트 1"·"빛" 그대로). 저장 버퍼가 없는 백엔드
//           (GLES3·WebGL2)에서는 켜기를 거절합니다. 켜면 빛 고르기가 방향광 + 점·스폿을 씬 상한(setLightClusterLimits)까지 같은 점수 순서로
//           고르고(빛 블록은 그 앞 SCENE_LIGHT_MAX 개 그대로, counts.z 는 그중 방향광 수), 조합마다 클러스터 격자(setLightClusterGrid:
//           타일 픽셀 크기로 열·행 = 올림(논리 크기 / 타일), 조각 수, 분포 near·far)와 그 조합의 STANDARD·회전 전 투영으로
//           (씬, 조합)마다 LightClusterBuilder(yr_cluster.h)가 클러스터 칸을 만듭니다(점·스폿만, 방향광은 블록에서). 클러스터 빛 배열의
//           빛 중 블록에도 든 것은 블록과 같은 그림자 칸 번호를 듭니다. 칸은 동적 저장 버퍼 하나에 세트 1 칸과 같은 번호로 들어갑니다
//           (칸 크기는 가장 큰 칸, 모자라면 두 배로 새로 만듦). 세트 1 은 두 벌입니다: 보통 판(viewSet)과 클러스터 판
//           (lightClusterViewSet: 동적 UBO 0 + 동적 저장 버퍼 1 + 아틀라스 2 + 비교 샘플러 3, 동적 번호는 UBO 칸·저장 버퍼 칸 순서이고
//           둘 다 viewSlot). record 는 항목 머티리얼의 그 종류에 클러스터 변형(Material::setLightClusterShaders)이 있으면 변형 파이프라인과
//           클러스터 판을, 없으면 보통 파이프라인과 보통 판을 씁니다. 빛 고르기를 껐거나(setLightsEnabled), 조합의 클러스터 수가
//           LightClusterBuilder::MAX_CLUSTERS 를 넘으면(디버그에서 한 번 알림) 그 조합은 보통 판으로 그립니다.
//   단계    보기 갱신은 (A) 보기의 값만 쓰는 단계(카메라·조합·절두체·빛 고르기·컬링·가림·정렬·클러스터 칸 만들기)와 (B) tick 전용 단계
//           (세트 1 버퍼·세트 만들기와 올리기, 머티리얼 prepare) 순서로 돕니다.
//   컬링    절두체는 보기마다 하나이고 클립 규약과 무관합니다. 비율은 조합들 중 가장 넓은 것이라 모든 패스를 덮습니다.
//           (씬, 구분)마다 보이는 번호(그 씬 bounds 의 번호, 오름차순)와 정렬 기준값을 만듭니다. 기준점은 월드 경계의 중심이고
//           재는 방식은 ViewSortMode 입니다. 결과는 다음 보기 갱신까지 유효하고, 그 사이 씬에 해제·갱신이 있으면 무효입니다
//           (visible 이 디버그에서 알리고 빈 목록을 줌).
//   수명    보기·씬·등록한 노드(addTarget)·precede 로 건 노드는 어느 것이 먼저 소멸해도 됩니다. 그래프 연결은 ExecGraph 가 끊고, 보기는
//           노드를 만지기 전에 자기가 아직 그 노드의 선행인지(hasSuccessor) 봅니다: 노드가 먼저 소멸하면 다음 보기 갱신에서 목록에서 빠지고,
//           보기가 먼저 소멸하면 살아 있는 노드의 기록 콜백(이 보기일 때)을 비웁니다. 윗단이 addTarget 의 키 자리를 다른 선행으로 덮어쓰면
//           보기는 그 노드를 먼저 소멸한 것과 같이 다룹니다(목록에서 빠지고 기록 콜백은 건드리지 않음 — 윗단이 정리).
//   공급    보기는 PassRecorder 입니다. addTarget 이 노드의 기록 콜백으로 붙이면 record 에서 씬 순서대로(쌓기), 씬마다 노드에 등록한 패스 종류
//           (ScenePass) 순서대로 그 씬의 보이는 항목을 (세 구분을 합쳐) 종류의 정렬 순서(ViewSortOrder)로 정렬해 DrawItem 으로
//           넘깁니다. 한 씬의 종류를 다 그린 뒤 다음 씬으로 갑니다. 정렬은 씬 안에서 끝납니다.
//           정렬 키는 (항목 우선순위 오름차순, 기준값 + 항목 보정의 앞→뒤 또는 뒤→앞, 구분·번호)이고 NONE 은 정렬하지 않습니다
//           (구분 STATIC·DYNAMIC·SEMI 순, 그 안에서 번호 순). 정렬은 보기 갱신에서 (씬, 등록된 노드의 종류들이 쓰는 순서)마다 한 번 하고
//           (그때의 우선순위·보정으로), record 는 그 결과를 훑기만 하므로 병렬 노드가 같은 보기를 동시에 불러도 됩니다. 보기 갱신 뒤
//           더한 노드의 순서가 그 프레임에 정렬되어 있지 않으면 그 프레임은 NONE 으로 그립니다. 정렬은 지난 프레임의 순서에서
//           삽입 정렬로 고치고, 많이 바뀌었으면 기수 정렬로 새로 합니다(detail::ViewSortCache). 꺼졌거나(목록이 빔) 세트 1 이 없으면
//           아무것도 그리지 않습니다.
//   세트 0  윗단이 만든 프레임 세트를 setFrameSet 으로 가리키면 record 가 모든 그리기의 세트 0 에 넣습니다(선언하지 않은 파이프라인은
//           기록기가 건너뜀). 내용·갱신·수명은 윗단 몫이고(가리키는 동안 살아 있음), 동적 UBO·동적 저장 버퍼가 없어야 합니다
//           (칸 번호를 넘기지 않음, 검사 안 함). 비었거나 nullptr 이면 묶지 않습니다.
//           종류마다 항목의 그 종류 머티리얼(passMaterial: 안 그림 → 덮어쓰기 → 기본)의 파이프라인을 패스의 타깃 배치로 찾아
//           그리고, 기하는 항목의 SceneGeometry 입니다. 세트 1 은 보기의 칸, 세트 2 는 그 머티리얼의 세트(동적 버퍼 없음, 비었으면
//           직전 바인딩 유지), 세트 3 은 씬의 구분별 세트이고 칸 번호는 (세트 1 칸, 항목 번호)입니다. 세트 0 은 묶지 않습니다(직전
//           바인딩 유지). 머티리얼이 없거나, 그 배치의 파이프라인이 없거나, 그 구분의 세트 3 이 없는 항목은 건너뜁니다.
//   파이프라인 보기 갱신(tick)이 노드마다 그 타깃 배치로, 노드의 종류마다 보이는 항목의 머티리얼에 Material::prepare 를 부릅니다
//           (바로 앞 항목과 같은 머티리얼은 다시 부르지 않음). record 는 찾기만 합니다. 화면 노드는 스왑체인이 아직 없으면(색 NONE)
//           건너뛰므로 첫 프레임, 그리고 표면을 다시 만들며 포맷이 바뀐 프레임에는 맞는 파이프라인이 없어 그리지 않습니다.
//   광선    가속 구조(spec-09a RT2, 준고급 GfxFeature::RAY_QUERY). 윗단이 씬마다 SceneAccelBuilder 하나를 두고(setScene, 엔진이 알아서
//           만들지 않음) 광선을 읽는 패스 노드의 선행으로 겁니다. 씬 갱신 끝(세트 3·인스턴스 저장 버퍼를 올린 뒤)이 빌더의 TLAS 인스턴스를
//           모읍니다: 구분 STATIC·DYNAMIC·SEMI 순서로 구획마다, 기하 종류 TRIANGLES 이고 메시가 있고 인스턴스 메시가 없고 count 가
//           0 이 아닌 항목 하나가 인스턴스 하나입니다(변환 = 인스턴스 저장 버퍼 칸의 world, 사용자 번호 = instanceRecordBase(구분) + 번호,
//           마스크 = 항목 기본 머티리얼이 반투명(Material::isTranslucent)이면 SCENE_RAY_MASK_TRANSLUCENT, 아니면 SCENE_RAY_MASK_OPAQUE —
//           spec-09d 축 6: 그림자 광선은 OPAQUE 만 보아 반투명은 그림자가 없고(그림자 맵 판과 같은 뜻), 프로브 GI 광선은 둘 다 봄).
//           안 그림·덮어쓰기는 보지 않습니다(광선은 머티리얼 종류와 무관). PROCEDURAL_AABB·인스턴스 메시 항목은 아직
//           넣지 않고, 갱신 가능 메시(BLAS 가 UNSUPPORTED)도 알리지 않고 뺍니다. BLAS 는 (메시, first, count)마다 하나를 빌더가 만들어 들고, 이번 갱신에 쓰지 않은 것은 놓습니다(TLAS 를 쓴
//           제출이 끝난 뒤 풀림). 인스턴스가 지난 갱신과 같으면 TLAS 를 고치지 않고(빌드 없음), 용량이 모자라면 두 배로 새로 만듭니다
//           (핸들이 바뀜). 빌더의 실행(컴퓨트 노드)이 새 BLAS 들 → memoryBarrier → TLAS 를 빌드합니다. RAY_QUERY 가 없는 백엔드에서는
//           모으지 않고 TLAS 는 빈 핸들입니다.
//           보기는 세트 1 의 광선 판(rayQueryViewSet: 보통 판 세 자리 + TLAS — 바인딩 3, 씬마다 한 벌)을 그 씬 빌더의 TLAS 로 만들고,
//           record 는 항목 머티리얼의 그 종류가 광선 판을 쓰면(Material::setRayQueryViewSet) 그 씬의 광선 판으로 그립니다(동적 번호는
//           보통 판과 같음). 광선 판이 없는 씬(빌더 없음·TLAS 없음·RAY_QUERY 없음)에서는 그 항목을 그리지 않습니다.
//   마스크  광선 그림자 마스크(spec-09d RTD, yr_ray_shadow_mask.h). 윗단이 보기에 마스크 노드를 줍니다(setRayShadowMask, 보기 하나에 하나,
//           엔진이 알아서 만들지 않음). 보기 갱신이 노드 빌더의 씬(없으면 씬 0)의 고른 빛에서 광선 그림자 표시(SceneLightBase::setRayShadow)를
//           빛 번호(빛 블록 번호)마다 비트로 모아 노드에 주고(세트 1 칸은 그 씬의 첫 조합), 세트 1 마스크 판(rayShadowMaskViewSet: 정적 UBO
//           마스크 값 0 + 보통 판 UBO 1 + 마스크 단어 2 + 그림자 아틀라스 3 + 안내 4 + 비교 5 + 점 6, 보기에 한 벌 — light_layout.glsl
//           YR_RAY_MASK)을 만듭니다. record 는 머티리얼의 그 종류가 마스크 판을 쓰면(Material::setRayShadowMaskViewSet) 그 판으로 그리고
//           (동적 번호는 보통 판과 같음), 노드 빌더의 씬이 아닌 씬의 항목과 판이 없을 때는 그 항목을 그리지 않습니다.
//           빛 클러스터를 켠 보기(spec-09d RTD-b)는 노드에 클러스터 칸을 함께 주어(노드 빌더 씬의 첫 조합 칸에 클러스터가 있을 때) 빛 번호가
//           블록 앞 방향광 수 + 클러스터 빛 배열 번호가 되고(블록 안 빛은 블록 번호와 같음), 표시 비트도 그 번호로 모읍니다. 그때 forward+ 마스크
//           판(rayShadowMaskClusterViewSet: 정적 UBO 0 + 보통 판 UBO 1 + 단어 2 + 클러스터 칸 3 + 아틀라스 4 + 안내 5 + 비교 6 + 점 7, 동적 번호는
//           UBO 칸·저장 버퍼 칸 순서이고 둘 다 viewSlot)도 만들고, record 는 마스크 판 항목의 그 종류에 클러스터 변형이 있고 그 조합에 클러스터
//           칸이 있으면 이 판으로 그립니다(없으면 보통 마스크 판 — 블록 밖 빛은 돌지 않음). 프로브 노드도 있으면 프로브 마스크 판
//           (probeRayShadowMaskViewSet: light_layout.glsl 표의 "프로브+마스크")을 만들고, 프로브 판과 마스크 판을 함께 쓰는 항목은 이 판으로 그립니다.
//   SSAO    화면 공간 가림(spec-09c RT4d, yr_ambient_occlusion.h). 윗단이 보기에 노드를 줍니다(setAmbientOcclusion, 보기 하나에 하나). 보기 갱신이
//           세트 1 버퍼와 칸(첫 씬의 첫 조합 — 노드 입력을 그린 패스의 조합)·끊긴 프레임(cutHistory)을 노드에 줍니다.
//   SSR     화면 공간 반사(spec-09c RT4e, yr_screen_reflection.h). 윗단이 보기에 노드를 줍니다(setScreenSpaceReflection, 보기 하나에 하나).
//           보기 갱신이 SSAO 와 같이 세트 1 버퍼·칸·끊긴 프레임을 노드에 줍니다.
//   접촉    접촉 그림자(spec-09c RT4f, yr_contact_shadow.h). 윗단이 보기에 노드를 줍니다(setContactShadow, 보기 하나에 하나). 노드가 붙어 있으면
//           보기 갱신이 고른 빛 순서(빛 번호)로 접촉 그림자를 받는 빛(SceneLightBase::setContactShadow — BY_TYPE 이면 그때의 종류가 방향광일 때)에
//           채널 0~3 을 주어 빛 블록 spot.w 에 칸 수 + 8 × (채널 + 1)로 담습니다(light_layout.glsl yrShadow 는 칸 수를 & 7 로 읽음). 다섯째부터는
//           채널 없이(접촉 그림자 없음) 보기마다 한 번 알립니다. 노드에는 SSAO 와 같이 세트 1 버퍼·칸을 줍니다(끊김은 보지 않음 — 시간 누적 없음).
//   화면 공간 판  보기 갱신이 노드 출력(가림·반사·접촉)으로 세트 1 화면 공간 판을 조합(비트 AO 1·SSR 2·접촉 4 의 일곱) × (보통·프로브)마다
//           만듭니다(screenSpaceViewSet — 보통 판 UBO 0 + 아틀라스 1 + [가림] + [반사] + [접촉] + 비교 + 점, 프로브 판이면 클립맵 뒤에 [가림] + [반사]
//           + [접촉] + 비교 + 선형 + 점 — light_layout.glsl 표). 점 샘플러는 AO 노드의 것(없으면 SSR, 그다음 접촉 노드의 것). record 는 머티리얼의 그 종류가 화면 공간 판을 쓰면
//           (Material::setScreenSpaceViewSet) 그 조합·프로브 여부의 판으로 그립니다(동적 번호는 보통 판과 같음). 판이 없으면 그 항목을 그리지
//           않습니다. 가림·반사는 픽셀 그대로 읽으므로 이 판으로 그리는 패스는 노드 입력과 같은 크기여야 합니다(감지하지 않음).
//   프로브  프로브 GI(spec-09b RT3, yr_probe_gi.h). 윗단이 보기에 프로브 노드를 줍니다(setProbeGI, 보기 하나에 하나, 엔진이 알아서 만들지
//           않음). 보기 갱신이 그 노드의 손잡이·카메라로 ProbeParams 를 쓰고 세트 1 프로브 판(probeViewSet: probe_layout.glsl 꼴 — 정적 UBO
//           ProbeParams 0 + 보통 판 UBO 1 + 기록 2 + 그림자 아틀라스 3 + irradiance 4 + 클립맵 5(계단 4 × 3, 없는 계단은 첫 계단) + 비교 6 +
//           선형 7, 보기에 한 벌)을 만들고, record 는 머티리얼의 그 종류가 프로브 판을 쓰면(Material::setProbeViewSet) 그 판으로 그립니다
//           (동적 번호는 보통 판과 같음). 판이 없으면(노드 없음·자원 없음) 그 항목을 그리지 않습니다. 노드의 추적 컴퓨트(RT3b)에는 보기의
//           세트 1 버퍼와 칸(노드 빌더의 씬 — 없으면 씬 0 — 의 첫 조합)·끊긴 프레임(cutHistory)을 줍니다.

#include "../core/yr_bitflags.h"
#include "../core/yr_exec_graph.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"
#include "../core/yr_vertex_layout.h"
#include "../core/yr_transform.h"
#include "../math/yr_projection.h"
#include "../math/yr_volume.h"
#include "yr_occlusion.h"

#include <atomic>
#include <cstdint>
#include "../core/yr_unique_ptr.h"
#include <type_traits>
#include "../core/yr_array.h"
#include "../core/yr_hash_map.h"

namespace yr {

    class Scene3DBase;
    template<class Source> class Scene3D;
    class View3D;
    class GfxGraph;
    class PresentGraph;
    class Material;
    class LightClusterBuilder;
    class SceneAccelBuilder;
    class ProbeGI;
    class RayShadowMask;
    class AmbientOcclusion;
    class ContactShadow;
    class ScreenSpaceReflection;
    enum class LitScreenSpace : uint32_t;   // yr_lit.h

    /// TLAS 인스턴스 마스크(머리말 "광선", spec-09d 축 6). 그림자 광선(마스크 패스·ray query 인라인 판)은 OPAQUE 만, 프로브 GI 광선은 0xFF.
    constexpr uint8_t SCENE_RAY_MASK_OPAQUE = 0x01;
    constexpr uint8_t SCENE_RAY_MASK_TRANSLUCENT = 0x02;

    /// 등록 구분. 위 머리말의 "등록 구분".
    enum class SceneMotion : uint8_t {
        STATIC,
        DYNAMIC,
        SEMI,
    };
    /// 등록 구분 수(구획 수).
    constexpr uint32_t SCENE_MOTION_COUNT = 3;

    /// 씬이 컬링에 쓰는 월드 경계의 종류.
    enum class SceneBounds : uint8_t {
        /// 지역 AABB 를 행렬로 감싼 AABB(bound(AABB, m)).
        AABB,
        /// 지역 구를 행렬로 감싼 구(bound(Sphere, m)).
        SPHERE,
    };

    /// 세트 3 칸 하나(176B). 셰이더의 동적 UBO 블록과 std140 으로 같은 꼴입니다. 지난 model(spec-09c RT4a)은 끝에 있어 앞부분만 선언한
    /// 셰이더는 그대로 돕니다.
    struct alignas(16) SceneInstanceData {
        /// 지역 → 월드(말단이 당긴 부모의 전역 행렬).
        cmat4 model;
        /// 법선 행렬: model 왼쪽 위 3×3 의 역전치(열 우선, 열마다 채움 1칸 — std140 mat3). 특이하면 0.
        cmat3 normal;
        /// 항목의 사용자 값(RenderItem3D::setUserData).
        vec4 user;
        /// 지난 씬 갱신의 model 3×4, 행 우선(prevModel[r] = 행렬의 r 행 — 셰이더는 점 (p, 1) 과 행마다 dot). 물체 모션 벡터가 읽습니다
        /// (spec-09c RT4a). 규칙은 인스턴스 저장 버퍼의 SceneInstanceRecord::prevWorld 와 같습니다(STATIC 은 늘 이번 값, DYNAMIC 은 지난 갱신의
        /// 값, SEMI 는 다시 쓸 때만 옮김, 새 항목의 첫 갱신은 이번 값).
        vec4 prevModel[3];
    };
    static_assert(sizeof(SceneInstanceData) == 176, "SceneInstanceData 는 176B");
    /// 빌트인 규약에서 물체 데이터가 들어가는 세트 번호.
    constexpr uint32_t SCENE_INSTANCE_SET = 3;

    /// 톤 매핑 곡선(선형 HDR → 0~1). 노출을 곱한 뒤 씁니다. 빌트인 ToneMapper(yr_lit.h)와, 셰이더 끝에서 톤 매핑하는 빌트인
    /// 셰이더(LitOutput::TONEMAPPED, 보기 값 View3D::setToneMapCurve)가 씁니다.
    enum class ToneMapCurve : uint8_t {
        /// ACES 근사(Narkowicz 2015): x(2.51x + 0.03) / (x(2.43x + 0.59) + 0.14), 0~1 로 자름.
        ACES,
        /// Reinhard: x / (1 + x).
        REINHARD,
        /// 곡선 없음(0~1 로 자르기만).
        NONE,
    };

    /// 세트 1 칸의 앞부분(400B). 셰이더의 동적 UBO 블록과 std140 으로 같은 꼴입니다. 패스 조합(클립 규약·회전·크기)마다 하나.
    /// 광선 기법 칸(invViewProj·prevViewProj·pixelToNdc, spec-09a RT1)·지터(spec-09c RT4a)는 끝에 있어 앞부분만 선언한 셰이더는 그대로 돕니다
    /// (뒤에 빛 블록이 붙으므로 빛까지 선언한 셰이더는 jitter 까지 선언합니다 — light_layout.glsl).
    struct alignas(16) SceneViewData {
        /// 월드 → 뷰(카메라 전역 행렬의 역).
        cmat4 view;
        /// 뷰 → 클립. 그 조합의 클립 규약·비율로 만들고 화면 회전을 곱한 것.
        cmat4 proj;
        /// proj × view.
        cmat4 viewProj;
        /// 카메라의 월드 위치(w = 1).
        vec4 cameraPosition;
        /// 패스의 논리(회전 전) 크기: (너비, 높이, 1/너비, 1/높이).
        vec4 targetSize;
        /// 보기의 톤 매핑 값: x = 노출(View3D::setExposure), y = 곡선(ToneMapCurve 의 값을 float 로), z·w = 0.
        /// 셰이더 끝에서 톤 매핑하는 셰이더만 읽습니다.
        vec4 toneMap;
        /// viewProj 의 역(클립 → 월드). 카메라 전역 행렬 × proj 의 역으로 만듭니다.
        cmat4 invViewProj;
        /// 지난 보기 갱신의 같은 조합(크기·규약·회전)의 viewProj. 첫 갱신, 그 조합이 지난 갱신에 없었음, 끊김(View3D::cutHistory)이면
        /// 이번 값과 같습니다.
        cmat4 prevViewProj;
        /// 조각 셰이더의 픽셀 좌표(FragCoord.xy, 회전 뒤 물리 타깃)·저장 깊이 → NDC: x = 2 / 물리 너비, y = ±2 / 물리 높이,
        /// z = 깊이 배율(1 또는 2), w = 0. ndc.x = px·x − 1, ndc.y = py·y − sign(y), ndc.z = d·z + (1 − z).
        /// y 는 STANDARD 가 음수(픽셀 y 가 아래로 +, NDC y 위)이고 나머지 규약은 양수입니다. z 는 Z_MINUS1 계열이 2 입니다.
        /// 뷰포트가 타깃 전체라고 봅니다(아틀라스 칸에 그리는 그림자 보기에서는 맞지 않음). 공용 조각은 view_ray.glsl.
        vec4 pixelToNdc;
        /// 투영 지터(spec-09c RT4a, View3D::setJitter): xy = 이번, zw = 지난 보기 갱신의 오프셋, 물리 픽셀 단위(FragCoord 와 같은 좌표 —
        /// 회전 뒤). proj·viewProj·invViewProj 에 이번 지터가 들고(NDC xy 를 jitter.xy × pixelToNdc.xy 만큼 옮김), prevViewProj 에는 지난
        /// 지터가 듭니다. 지터를 끄면 0, 지난 값은 prevViewProj 와 같은 규칙(첫 갱신·새 조합·끊김이면 이번 값). 모션 벡터는 이것을 빼고
        /// 셉니다(lit_motion.glsl).
        vec4 jitter;
    };
    static_assert(sizeof(SceneViewData) == 400, "SceneViewData 는 400B");

    /// 빛 종류(SceneLight). 빛이 나아가는 방향은 출처 전역 행렬의 +Z 축입니다(카메라가 보는 쪽과 같음).
    enum class LightType : uint8_t {
        /// 방향광. 위치·범위를 보지 않고 늘 보입니다.
        DIRECTIONAL,
        /// 점광. 출처 위치에서 범위(range)까지.
        POINT,
        /// 스폿광. 출처 위치에서 +Z 쪽으로 범위까지, 바깥 각(setSpotAngles) 안.
        SPOT,
    };

    /// 빛이 접촉 그림자(spec-09c RT4f, yr_contact_shadow.h)를 받는가(SceneLightBase::setContactShadow, 머리말 "접촉").
    enum class LightContactShadow : uint8_t {
        /// 보기 갱신 때의 종류로: 방향광이면 받고 점광·스폿은 받지 않음(기본).
        BY_TYPE,
        /// 늘 받음.
        ON,
        /// 받지 않음.
        OFF,
    };

    /// (보기, 씬)마다 세트 1 칸에 넣는 빛의 상한. 보이는 빛이 이보다 많으면 방향광을 먼저 넣고, 나머지를 세기 / 거리² 가 큰
    /// 순서로 넣어 넘치는 것은 버립니다(알리지 않음). 머리말 "빛".
    constexpr uint32_t SCENE_LIGHT_MAX = 32;

    /// 빛 하나(64B). 셰이더의 빛 배열 원소와 std140 으로 같은 꼴입니다. 값은 월드 공간입니다.
    struct alignas(16) SceneLightData {
        /// 월드 위치(방향광은 출처 위치 그대로, 셰이더는 보지 않음)와 범위.
        vec4 positionRange;
        /// 빛이 나아가는 월드 방향(정규화)과 종류(LightType 의 값을 float 로).
        vec4 directionType;
        /// 선형 RGB 색과 세기.
        vec4 colorIntensity;
        /// 스폿의 cos(안쪽 각)·cos(바깥 각). z = 이 빛의 첫 그림자 칸 번호(SceneLightBlock::shadows, 없으면 -1), w = 칸 수.
        /// z·w 는 보기 갱신이 블록을 채울 때 정합니다(씬의 빛 구획 값은 -1·0).
        vec4 spot;
    };
    static_assert(sizeof(SceneLightData) == 64, "SceneLightData 는 64B");

    /// (보기, 씬)마다 빛 블록에 넣는 그림자 칸의 상한(예: 방향광 캐스케이드 4 + 스폿 4). 고른 빛 순서(방향광 먼저)로 채우고, 빛 하나의
    /// 칸이 다 들어가지 않으면 그 빛은 그림자 없이 넣습니다(알리지 않음). 머리말 "그림자".
    constexpr uint32_t SCENE_SHADOW_MAX = 8;

    /// 윗단이 빛에 주는 그림자 칸 하나(SceneLightBase::setShadow). 머리말 "그림자".
    struct ShadowSlot {
        /// 월드 → 그림자 클립(엔진 규약 ClipConvention::STANDARD, 역 Z). 그 칸을 그린 그림자 보기의 투영(setProjectionMatrix) × 카메라
        /// 전역 행렬의 역과 같아야 합니다(CSM 도우미 csmCascade 가 둘 다 냄).
        cmat4 viewProj;
        /// 아틀라스 안 칸의 텍스처 좌표(x, y, 너비, 높이, 0~1, 0 행이 위). ShadowAtlas::addView 의 픽셀 사각형 / 아틀라스 크기입니다.
        vec4 rect;
        /// 방향광 캐스케이드가 맡는 카메라 뷰 공간 깊이의 끝(> 0, 캐스케이드마다 오름차순). 스폿은 보지 않습니다.
        float splitFar = 0.0f;
    };

    /// 빛 블록의 그림자 칸 하나(96B). 셰이더와 std140 으로 같은 꼴입니다.
    struct alignas(16) SceneShadowData {
        /// ShadowSlot::viewProj.
        cmat4 viewProj;
        /// ShadowSlot::rect.
        vec4 rect;
        /// x = splitFar, y = 법선 오프셋, z = 캐스케이드 섞기 폭(setShadow), w = 0.
        vec4 params;
    };
    static_assert(sizeof(SceneShadowData) == 96, "SceneShadowData 는 96B");

    /// (보기, 씬)의 빛 블록. 세트 1 칸에서 SceneViewData 바로 뒤에 놓입니다(머리말 "세트 1"). std140 으로 셰이더와 같은 꼴입니다.
    struct alignas(16) SceneLightBlock {
        /// 씬의 반구 환경광(Scene3DBase::setAmbient): 위(+Y)·아래 색, w = 0.
        vec4 ambientSky;
        vec4 ambientGround;
        /// x = 빛 수(SCENE_LIGHT_MAX 이하), y = 그림자 칸 수(SCENE_SHADOW_MAX 이하), z = 앞의 방향광 수(x 이하), w = 0.
        uvec4 counts;
        /// 앞 counts.x 개만 유효합니다. 방향광이 앞에 옵니다.
        SceneLightData lights[SCENE_LIGHT_MAX];
        /// 앞 counts.y 개만 유효합니다. 빛의 spot.z·w 가 가리킵니다.
        SceneShadowData shadows[SCENE_SHADOW_MAX];
    };
    static_assert(sizeof(SceneLightBlock) == 48 + 64 * SCENE_LIGHT_MAX + 96 * SCENE_SHADOW_MAX, "SceneLightBlock 은 머리 48B + 빛 64B × 상한 + 그림자 96B × 상한");

    /// 가리개 모양(SceneOccluder). 머리말 "가리개".
    enum class OccluderShape : uint8_t {
        /// 상자: 지역 중심 ± 반 크기(축 정렬). 월드에서는 출처 행렬을 받은 평행육면체.
        BOX,
        /// 사각형: 지역 XY 면 위의 중심 ± 반 크기(두께 없음, 양쪽에서 가림).
        QUAD,
        /// 구: 지역 중심·반지름.
        SPHERE,
        /// 메시. 자리만 있고 아직 설정 함수가 없습니다.
        MESH,
    };

    /// 씬 갱신이 만든 가리개 하나의 월드 모양. 값은 OcclusionBuffer 의 drawBox·drawQuad·drawSphere 인자 그대로입니다.
    struct alignas(16) SceneOccluderData {
        /// 중심. w 는 구의 반지름(안쪽 값)이고 상자·사각형은 0.
        vec4 center;
        /// 반 축(w = 0). 상자는 셋, 사각형은 둘(axisZ = 0), 구는 모두 0.
        vec4 axisX, axisY, axisZ;
        OccluderShape shape;
    };

    /// 빌트인 규약에서 프레임 데이터가 들어가는 세트 번호(View3D::setFrameSet).
    constexpr uint32_t SCENE_FRAME_SET = 0;
    /// 빌트인 규약에서 패스·보기 데이터가 들어가는 세트 번호.
    constexpr uint32_t SCENE_VIEW_SET = 1;

    /// 노드별 정렬 순서(View3D::addTarget). 머리말의 "공급".
    enum class ViewSortOrder : uint8_t {
        /// 정렬하지 않음(우선순위·보정도 보지 않음).
        NONE,
        /// 우선순위 → 기준값 + 보정 오름차순(가까운 것 먼저, 불투명).
        FRONT_TO_BACK,
        /// 우선순위 → 기준값 + 보정 내림차순(먼 것 먼저, 반투명).
        BACK_TO_FRONT,
    };

    /// 패스 종류의 상한(ScenePass::create).
    constexpr uint32_t SCENE_PASS_MAX = 32;

    /// 패스 종류(깊이 선행·불투명·반투명·사용자 정의 등). 빌트인과 사용자 정의가 같은 경로로 등록하고, 종류가 정렬 순서를 정합니다.
    /// 보기의 addTarget 이 노드마다 그릴 종류들을 받습니다. 번호는 전역이고 해제하지 않습니다(프로그램 내내 씀).
    class ScenePass {
    public:
        /// 빈 값(isValid 거짓). addTarget 이 받지 않습니다.
        constexpr ScenePass() noexcept = default;
        /// 새 종류를 등록합니다. 번호는 0 부터 등록 순서대로입니다. 상한(SCENE_PASS_MAX)을 넘으면 알린 뒤 빈 값. tick 스레드 전용.
        static ScenePass create(ViewSortOrder order);
        /// 이름 있는 종류(spec-70). 그 이름이 이미 있으면 새로 등록하지 않고 그것을 돌려줍니다(정렬 순서가 다르면 알린 뒤 빈 값). 머티리얼의 기술
        /// (.yrpipe)과 패스 구성(RenderPlan)이 이 이름으로 같은 종류를 찾습니다. 빈 이름은 알린 뒤 빈 값.
        static ScenePass create(const char* name, ViewSortOrder order);
        /// 그 이름으로 등록된 종류. 없으면(nullptr·빈 글도) 조용히 빈 값.
        static ScenePass find(const char* name) noexcept;
        /// 이미 있는 종류에 이름을 붙입니다(빌트인처럼 이름 없이 등록한 것). 같은 이름을 다시 붙이면 true. 빈 종류·빈 이름, 다른 종류가 쓰는 이름,
        /// 이미 다른 이름이 있음은 알린 뒤 false. 이름은 떼지 못합니다.
        bool registerName(const char* name) const;
        /// 붙은 이름. 없으면 빈 글(nullptr 아님).
        const char* name() const noexcept;

        bool isValid() const noexcept { return id != INVALID; }
        uint32_t index() const noexcept { return id; }
        ViewSortOrder sortOrder() const noexcept { return order; }
        bool operator==(const ScenePass& o) const noexcept { return id == o.id; }
        bool operator!=(const ScenePass& o) const noexcept { return id != o.id; }

    private:
        static constexpr uint8_t INVALID = 0xff;
        constexpr ScenePass(uint8_t id, ViewSortOrder order) noexcept : id(id), order(order) {}
        uint8_t id = INVALID;
        ViewSortOrder order = ViewSortOrder::NONE;
    };

    /// 항목의 기하 종류(SceneGeometry::kind, spec-09a RT1). 래스터는 종류와 무관하게 mesh 를 그리고(NONE 만 그리지 않음), 광선 기법은
    /// 종류로 가속 구조의 기하를 고릅니다(RT2).
    enum class SceneGeometryKind : uint8_t {
        /// 삼각형 메시(지금까지의 항목).
        TRIANGLES,
        /// 절차적 항목. 광선 기법의 기하는 항목의 지역 AABB 이고(지역 경계가 구인 항목은 상자가 없음), 래스터는 윗단이 준 대리 상자
        /// 메시를 그 머티리얼로 그립니다(보통 보수적 깊이를 쓰는 조각 셰이더가 표면 깊이를 씀). 엔진이 상자 메시를 만들지 않습니다.
        PROCEDURAL_AABB,
        /// 기하 없음. 래스터에서 그리지 않고(record 가 건너뜀) 광선 기법에도 넣지 않습니다. 인스턴스 저장 버퍼에는 칸이 있습니다.
        NONE,
    };

    /// 항목의 기하 칸(setGeometry). 모든 종류에 같은 것을 그립니다. 핸들은 항목이 쥡니다(소유 참조).
    struct SceneGeometry {
        /// 비어 있으면 널 메시.
        Mesh mesh;
        Mesh instances;
        /// DrawItem 의 같은 이름.
        uint32_t first = 0;
        uint32_t count = 0;
        uint32_t firstInstance = 0;
        uint32_t instanceCount = 1;
        /// 기하 종류. 기본 TRIANGLES.
        SceneGeometryKind kind = SceneGeometryKind::TRIANGLES;
        /// mesh 의 정점 꼴(spec-07b Q2, 애셋 메시면 MeshAsset::vertexLayout()). 비어 있지 않으면 디버그 빌드에서 보기가 종류마다 파이프라인을
        /// 준비할 때 그 종류 머티리얼 조리법의 정점 꼴(Material::passOptions)과 대조하고, 읽히지 않으면 알립니다(YR_DEBUG_ALERT). 릴리스는
        /// 보지 않습니다. 기본 빔(대조 안 함 — 손으로 만든 메시).
        MeshVertexLayout vertexLayout;
        /// mesh 가 프레임마다 GPU 로 다시 쓰이는 메시(gpuWritable — 스키닝 출력, spec-58 AN4)인가. 켜면 SceneAccelBuilder 가 이 항목의 BLAS 를
        /// 갱신 허용으로 만들어 실행마다 refit 합니다(SCENE_DEFORM_REBUILD_FRAMES 번째마다 처음부터). 기본 false(한 번만 빌드).
        bool deforming = false;
    };

    /// 모양이 바뀌는 항목(SceneGeometry::deforming)의 BLAS 를 refit 대신 처음부터 다시 빌드하는 실행 간격.
    constexpr uint32_t SCENE_DEFORM_REBUILD_FRAMES = 60;

    /// 씬 전체 인스턴스 저장 버퍼의 칸 하나(144B, Scene3DBase::instanceRecords, spec-09a RT1). 셰이더의 저장 버퍼 원소와 std430 으로
    /// 같은 꼴입니다. 광선 기법(가속 구조 인스턴스의 사용자 번호 = 이 버퍼의 칸 번호)과 프로브 GI 의 맞은 점 셰이딩이 읽습니다.
    struct alignas(16) SceneInstanceRecord {
        /// 지역 → 월드 3×4, 행 우선(world[r] = 행렬의 r 행). Vulkan·D3D12 가속 구조 인스턴스 변환과 같은 꼴입니다.
        vec4 world[3];
        /// 지난 씬 갱신의 world. STATIC 은 늘 world, DYNAMIC 은 지난 갱신의 값, SEMI 는 다시 쓸 때만 옮깁니다(spec-09a Q9). 새로 등록한
        /// 항목의 첫 갱신은 world 와 같습니다.
        vec4 prevWorld[3];
        /// x = 움직임 구분(SceneMotion 의 값), y = 그 구분 구획 안 번호(세트 3 칸 번호와 같음), z = 기하 종류(SceneGeometryKind 의 값), w = 0.
        uvec4 ids;
        /// 대표 알베도(선형 RGB, w = 1)와 방출(선형 RGB, w = 0). RenderItem3DBase::setRepresentativeColor, 없으면 머티리얼의 값.
        vec4 albedo;
        vec4 emissive;
    };
    static_assert(sizeof(SceneInstanceRecord) == 144, "SceneInstanceRecord 는 144B");

    /// 정렬 기준값을 재는 방식(기준점은 월드 경계의 중심).
    enum class ViewSortMode : uint8_t {
        /// 카메라 위치까지의 거리.
        DISTANCE,
        /// 시선 깊이(뷰 공간 z, 카메라 앞이 +).
        DEPTH,
        /// 지정 축과의 내적(setSortMode 의 axis).
        AXIS,
    };

    /// 커버리지를 C 하나로 약속한 쪽의 출처. Transform<D, C> 를 가리키기만 합니다(포인터 하나). 말단(TransformTap)과 달리
    /// 계층에 끼지 않아 부모의 자식 칸을 쓰지 않고 dirty 전파도 닿지 않으며, 당길 때 커버리지 분기가 없습니다.
    /// 가리키는 Transform 은 가리키는 동안 살아 있어야 합니다(소멸 전에 detach). 감지하지 않습니다. tick 스레드 전용.
    template<int D, Affine C>
    class TransformRef {
        static_assert(D == 2 || D == 3, "차원은 2 또는 3 입니다");
    public:
        using Mat = typename detail::TransformSpace<D>::Mat;

        /// 가리키는 것 없음(항등).
        TransformRef() = default;
        TransformRef(const TransformRef&) = delete;
        TransformRef& operator=(const TransformRef&) = delete;

        void attachTo(Transform<D, C>* p) noexcept { parent = p; }
        void detach() noexcept { parent = nullptr; }
        bool hasParent() const noexcept { return parent != nullptr; }
        /// 가리키는 Transform 의 전역 행렬(3D cmat4, 2D cmat3). 없으면 단위행렬.
        Mat getGlobalTransform() const { return parent ? parent->getGlobalTransform() : Mat(); }

    private:
        Transform<D, C>* parent = nullptr;
    };

    namespace detail {
        /// 씬 출처로 쓸 수 있는 타입(D 차원의 TransformTap·TransformRef).
        template<class S, int D> struct IsSceneSource : std::false_type {};
        template<int D> struct IsSceneSource<TransformTap<D>, D> : std::true_type {};
        template<int D, Affine C> struct IsSceneSource<TransformRef<D, C>, D> : std::true_type {};

        /// 16바이트 정렬 float 배열. 용량은 늘 4 의 배수이고 크기 밖의 칸은 0 이라, 묶음 컬링 커널(cullAABBs 등)에 그대로 넘깁니다.
        class AlignedFloatArray {
        public:
            AlignedFloatArray() = default;
            ~AlignedFloatArray();
            AlignedFloatArray(const AlignedFloatArray&) = delete;
            AlignedFloatArray& operator=(const AlignedFloatArray&) = delete;

            const float* data() const noexcept { return p; }
            float& operator[](uint32_t i) noexcept { return p[i]; }
            float operator[](uint32_t i) const noexcept { return p[i]; }
            void push(float v);
            /// 마지막 칸을 i 로 옮기고 크기를 하나 줄입니다(비운 칸은 0).
            void swapRemove(uint32_t i);
            void clear();

        private:
            float* p = nullptr;
            uint32_t size = 0;
            uint32_t capacity = 0;
        };

        /// 보기의 정렬 결과 하나((씬, 정렬 순서)마다, View3D·View2D 공용). 순서는 (우선순위 오름차순, 키의 앞→뒤 또는 뒤→앞,
        /// 구분·번호 오름차순)이라 전순서이고, 어느 길로 정렬해도 결과가 같습니다.
        ///   1. 지난 결과 중 이번에도 보이는 것(같은 구분·번호 자리에 같은 항목)을 지난 순서대로 모아 새 키로 삽입 정렬합니다.
        ///      옮김이 4n + 64 번을 넘으면 그만두고 이번 항목 전부를 기수 정렬합니다.
        ///   2. 새로 보이거나 자리가 바뀐 것은 따로(32 개 이하는 삽입, 넘으면 기수) 정렬해 1 과 병합합니다.
        /// 기수 정렬은 (우선순위, 키) 64비트 LSD 8비트 × 6 이고 안정이라, 모은 순서(구분·번호)로 넣으면 동률이 그 순서로 남습니다.
        /// 항목 포인터는 같은지 비교만 하고 따라가지 않으므로 그 사이 소멸한 항목이 있어도 됩니다. 키의 -0 은 +0 으로 봅니다.
        /// NaN 키는 순서를 보장하지 않습니다. tick 스레드 전용.
        class ViewSortCache {
        public:
            struct Entry {
                float key;              // 기준값 + 보정
                int16_t priority;
                uint8_t motion;
                uint32_t index;         // 그 구분 구획 안 번호
                const void* item;       // 같은 항목인지 보는 데만 씀
            };
            /// entries: 이번 보이는 항목, 모은 순서(구분 오름차순, 그 안에서 번호 오름차순). order 는 FRONT_TO_BACK 또는 BACK_TO_FRONT.
            void sort(const Array<Entry>& entries, ViewSortOrder order);
            /// 정렬 결과(sort 를 부른 뒤 다음 sort·clear 까지).
            const Array<Entry>& result() const noexcept { return sorted; }
            /// 이번 프레임에 이 순서가 정렬되었는지.
            bool isValid() const noexcept { return valid; }
            /// 결과를 이번 프레임에는 무효로 둡니다(지난 순서는 다음 sort 를 위해 남김).
            void invalidate() noexcept { valid = false; }
            /// 결과와 지난 순서를 버립니다(이번 프레임에 이 순서를 쓰는 노드가 없음).
            void clear();

        private:
            bool less(const Entry& a, const Entry& b) const;
            /// v 를 (우선순위, 키) 로 안정 기수 정렬합니다.
            void radixSort(Array<Entry>& v);

            Array<Entry> sorted, old, fresh, tmp;
            Array<uint64_t> keys, tmpKeys;
            Array<uint32_t> mark[SCENE_MOTION_COUNT];   // (구분, 번호) → entries 안 자리 + 1, 쓰고 나면 0
            ViewSortOrder direction = ViewSortOrder::FRONT_TO_BACK;
            bool valid = false;
        };
    }

    /// 렌더 항목의 출처와 무관한 부분(지역 경계·구분·사용자 값·등록 기록). 직접 만들지 않고 RenderItem3D<Source> 로 만듭니다.
    /// 복사·이동하지 않습니다(씬이 주소를 들고, 말단은 Transform 계층의 노드라 주소가 고정되어야 함).
    /// 엔티티 컴포넌트로 쓰려면 윗단 컴포넌트가 멤버로 들고, 그 Manager 는 MarkOnly 정책이어야 합니다.
    /// 소멸하면 등록된 모든 씬에서 빠집니다.
    class RenderItem3DBase {
        friend class Scene3DBase;
        template<class> friend class Scene3D;
    public:
        /// 등록 기록을 힙 없이 담는 칸 수. 넘으면 힙 배열로 옮깁니다.
        static constexpr uint32_t INLINE_REGISTRATIONS = 1;

        RenderItem3DBase(const RenderItem3DBase&) = delete;
        RenderItem3DBase& operator=(const RenderItem3DBase&) = delete;

        /// 지역 경계를 AABB 로 정합니다. 등록된 동안 종류가 바뀌거나(지금 구) 빈 AABB 면 알린 뒤 false(그대로 둠).
        bool setLocalAABB(const AABB3D& b);
        /// 지역 경계를 구로 정합니다. 등록된 동안 종류가 바뀌면(지금 AABB) 알린 뒤 false(그대로 둠).
        bool setLocalSphere(const Sphere& s);
        SceneBounds getLocalBoundsKind() const noexcept { return boundsKind; }
        /// 종류가 다르면 알린 뒤 빈 AABB·기본 구를 돌려줍니다.
        AABB3D getLocalAABB() const;
        Sphere getLocalSphere() const;

        /// 움직임 구분을 정합니다. 등록된 동안에는 알린 뒤 false(그대로 둠).
        bool setMotion(SceneMotion m);
        SceneMotion getMotion() const noexcept { return motion; }

        /// 세트 3 칸의 사용자 값(SceneInstanceData::user). 기본 0. 등록된 동안에도 바꿀 수 있고, DYNAMIC·SEMI 는 다음 씬 갱신에
        /// 반영됩니다. STATIC 은 첫 당김 때의 값으로 남습니다(바꾸려면 빼고 다시 등록).
        void setUserData(const vec4& v) noexcept { userData = v; }
        const vec4& getUserData() const noexcept { return userData; }
        /// 인스턴스 저장 버퍼 칸의 대표 알베도·방출(선형 RGB)을 정합니다(spec-09a Q5). 정하지 않으면 씬 갱신이 그때의 머티리얼에서
        /// 얻습니다(Material::getRepresentativeColor — LitMaterial 은 기본색·방출 인자이고 텍스처 평균이 아님, 머티리얼이 없거나 값을
        /// 내지 않으면 0). 반영 시점은 사용자 값과 같고, SEMI 는 행렬·사용자 값이 바뀌어 다시 쓸 때 읽습니다. 성분이 음수이거나 유한하지
        /// 않으면 알린 뒤 false(그대로 둠).
        bool setRepresentativeColor(const vec3& albedo, const vec3& emissive);
        /// 정한 값을 out 에 주고 true. 정하지 않았으면 false(out 은 그대로).
        bool getRepresentativeColor(vec3* albedo, vec3* emissive) const;

        /// 기하 칸. tick 스레드에서 바꿉니다(핸들 복사). 기본은 널 메시·개수 0.
        void setGeometry(const SceneGeometry& g) { geometry = g; }
        const SceneGeometry& getGeometry() const noexcept { return geometry; }
        /// 기본 머티리얼(종류 표의 빈 칸). nullptr 이면 빈 칸인 종류에서 그리지 않습니다. 기본 nullptr.
        /// 머티리얼은 항목이 가리키는 동안 살아 있어야 합니다(감지하지 않음). 아래 셋과 함께 tick 스레드에서 바꿉니다.
        void setMaterial(Material* m) noexcept { material = m; }
        Material* getMaterial() const noexcept { return material; }
        /// 종류 kind 만 다른 머티리얼로 그립니다(덮어쓰기). nullptr 이면 빈 칸(기본 머티리얼)으로 되돌립니다. 빈 종류는 알린 뒤 false.
        bool setPassMaterial(ScenePass kind, Material* m);
        /// kind 의 덮어쓰기. 없으면 nullptr(빈 종류는 알린 뒤 nullptr).
        Material* getPassMaterial(ScenePass kind) const;
        /// 종류 kind 에서 그리지 않습니다(명시 값, 덮어쓰기보다 먼저 봄). 빈 종류는 알린 뒤 false.
        bool setPassHidden(ScenePass kind, bool hidden);
        bool getPassHidden(ScenePass kind) const noexcept { return kind.isValid() && ((hiddenPasses >> kind.index()) & 1u) != 0; }
        /// 종류 kind 에서 그릴 머티리얼: 안 그림이면 nullptr, 덮어쓰기가 있으면 그것, 아니면 기본(빈 종류는 알린 뒤 nullptr).
        /// 기록 콜백에서 읽어도 됩니다.
        Material* passMaterial(ScenePass kind) const;
        /// 정렬 우선순위(작을수록 먼저, 기준값보다 먼저 비교). 기본 0.
        void setSortPriority(int16_t p) noexcept { sortPriority = p; }
        int16_t getSortPriority() const noexcept { return sortPriority; }
        /// 정렬 기준값에 더하는 보정. 기본 0.
        void setSortBias(float b) noexcept { sortBias = b; }
        float getSortBias() const noexcept { return sortBias; }

    protected:
        /// 지역 경계는 빈 AABB, 구분은 DYNAMIC.
        RenderItem3DBase();
        ~RenderItem3DBase();

    private:
        struct Registration {
            Scene3DBase* scene;
            uint32_t index;        // 씬의 구획(대기 중이면 대기 목록) 안 번호
            bool pending;          // 아직 첫 당김 전(대기 목록에 있음)
        };
        void pushRegistration(const Registration& r);
        /// i 번 기록을 맨 끝 기록으로 메웁니다. 옮겨진 기록이 가리키는 씬의 역참조도 고칩니다.
        void dropRegistration(uint32_t i);

        alignas(16) float localBounds[8];   // AABB: min(0~3)·max(4~7), 구: 중심(0~3)·반지름(4)
        vec4 userData{ 0, 0, 0, 0 };
        vec4 representativeAlbedo{ 0, 0, 0, 0 };     // setRepresentativeColor(hasRepresentative 일 때)
        vec4 representativeEmissive{ 0, 0, 0, 0 };
        bool hasRepresentative = false;
        struct PassOverride {
            Material* material;
            uint8_t kind;
        };
        UniquePtr<PassOverride[]> overrides;   // 종류가 겹치지 않음(많아야 SCENE_PASS_MAX)
        Material* material = nullptr;
        SceneGeometry geometry;
        uint16_t hiddenPasses = 0;                   // 종류 번호 비트
        uint8_t overrideCount = 0;
        float sortBias = 0.0f;
        int16_t sortPriority = 0;
        Registration inlineRegistrations[INLINE_REGISTRATIONS];
        Registration* registrations = inlineRegistrations;
        uint16_t registrationCount = 0;
        uint16_t registrationCapacity = INLINE_REGISTRATIONS;
        SceneBounds boundsKind = SceneBounds::AABB;
        SceneMotion motion = SceneMotion::DYNAMIC;
    };

    /// 씬에 등록하는 그릴 것 하나(합친 묶음도 하나). Source 는 머리말의 "출처". 나머지는 RenderItem3DBase.
    template<class Source = TransformTap<3>>
    class RenderItem3D final : public RenderItem3DBase {
        static_assert(detail::IsSceneSource<Source, 3>::value, "출처는 TransformTap<3> 또는 TransformRef<3, C> 입니다");
    public:
        RenderItem3D() = default;

        /// 행렬을 가져올 곳. 원하는 Transform 에 attachTo 로 붙입니다(없으면 항등).
        Source source;
    };

    /// 빛의 출처와 무관한 부분(종류·값·구분·등록 기록). 직접 만들지 않고 SceneLight<Source> 로 만듭니다. 머리말 "빛".
    /// 복사·이동하지 않습니다. 소멸하면 등록된 모든 씬에서 빠집니다. tick 스레드 전용.
    class SceneLightBase {
        friend class Scene3DBase;
        friend class View3D;
        template<class> friend class Scene3D;
    public:
        /// 등록 기록을 힙 없이 담는 칸 수. 넘으면 힙 배열로 옮깁니다.
        static constexpr uint32_t INLINE_REGISTRATIONS = 1;

        SceneLightBase(const SceneLightBase&) = delete;
        SceneLightBase& operator=(const SceneLightBase&) = delete;

        /// 종류. 열거형 밖이면 알린 뒤 false(그대로 둠).
        bool setType(LightType t);
        LightType getType() const noexcept { return static_cast<LightType>(params.type); }
        /// 선형 RGB 색. 성분이 음수이거나 유한하지 않으면 알린 뒤 false(그대로 둠). 기본 (1, 1, 1).
        bool setColor(const vec3& c);
        vec3 getColor() const noexcept { return vec3(params.color[0], params.color[1], params.color[2]); }
        /// 세기(색에 곱함). 음수이거나 유한하지 않으면 알린 뒤 false(그대로 둠). 기본 1.
        bool setIntensity(float i);
        float getIntensity() const noexcept { return params.intensity; }
        /// 범위(월드 단위, 점광·스폿). 0 이하이거나 유한하지 않으면 알린 뒤 false(그대로 둠). 기본 10.
        bool setRange(float r);
        float getRange() const noexcept { return params.range; }
        /// 스폿의 안쪽·바깥 반각(라디안). 0 ≤ inner ≤ outer < π/2 가 아니면 알린 뒤 false(그대로 둠). 기본 0·π/4.
        bool setSpotAngles(float inner, float outer);
        float getInnerAngle() const noexcept { return params.inner; }
        float getOuterAngle() const noexcept { return params.outer; }

        /// 움직임 구분을 정합니다. 등록된 동안에는 알린 뒤 false(그대로 둠). 기본 DYNAMIC.
        bool setMotion(SceneMotion m);
        SceneMotion getMotion() const noexcept { return motion; }

        /// 빛 하나의 그림자 칸 상한(방향광 캐스케이드 수).
        static constexpr uint32_t MAX_SHADOW_SLOTS = 4;
        /// 그림자 칸(머리말 "그림자", 복사함). 방향광은 캐스케이드 1~MAX_SHADOW_SLOTS 개(splitFar 오름차순), 스폿은 1 개이고 점광은 받지
        /// 않습니다(지금 종류로 봄). normalOffset(월드 단위)은 받는 점을 법선 쪽으로 미는 거리, blendWidth 는 캐스케이드 끝 앞에서 다음
        /// 캐스케이드와 섞는 뷰 공간 깊이 폭이고 둘 다 ≥ 0. 값이 잘못되면(개수·유한하지 않음·rect 가 0~1 밖이거나 크기 0·splitFar)
        /// 알린 뒤 false(그대로 둠). 보기 갱신이 그때의 값을 읽으므로(씬 갱신의 반영 시점과 무관) 매 프레임 바꿔도 됩니다.
        /// 나중에 종류가 점광으로 바뀌면 보기가 그림자를 넣지 않습니다.
        bool setShadow(const ShadowSlot* slots, uint32_t count, float normalOffset, float blendWidth);
        /// 그림자를 뺍니다.
        void clearShadow() noexcept { shadowCount = 0; }
        /// 광선 그림자(spec-09d 축 2, 머리말 "마스크"): 켜면 광선 그림자 마스크(LitShadowMode::RAY_MASK)가 이 빛의 가시성을 광선으로 구합니다
        /// (종류 무관 — 방향광은 빛 반대쪽, 점·스폿은 빛 위치까지). 끄면 그 판에서 그림자 없음. 그림자 맵 판·ray query 인라인 판은 보지 않고
        /// 그림자 칸(setShadow)을 봅니다. 보기 갱신이 그때의 값을 읽습니다. 기본 끔.
        void setRayShadow(bool on) noexcept { rayShadow = on; }
        bool hasRayShadow() const noexcept { return rayShadow; }
        /// 접촉 그림자(spec-09c RT4f, 머리말 "접촉"): 보기에 접촉 그림자 노드가 있으면 이 빛이 마스크 채널을 받는가(고른 빛 순서로 넷까지).
        /// 그림자 맵 판(LitScreenSpace::CONTACT_SHADOW)만 읽습니다. 열거형 밖이면 알린 뒤 false(그대로 둠). 보기 갱신이 그때의 값을 읽습니다. 기본 BY_TYPE.
        bool setContactShadow(LightContactShadow mode);
        LightContactShadow getContactShadow() const noexcept { return contactShadow; }
        uint32_t getShadowCount() const noexcept { return shadowCount; }
        const ShadowSlot& getShadowSlot(uint32_t i) const { return shadowSlots[i]; }

    protected:
        /// 점광, 흰색, 세기 1, 범위 10, 스폿 각 0·π/4, 구분 DYNAMIC.
        SceneLightBase() = default;
        ~SceneLightBase();

    private:
        /// 빛의 값. 씬이 SEMI 비교에 사본을 들고 memcmp 하므로 채움 칸이 없게 4바이트 칸만 둡니다.
        struct Params {
            float color[3];
            float intensity;
            float range;
            float inner;
            float outer;
            uint32_t type;
        };
        struct Registration {
            Scene3DBase* scene;
            uint32_t index;        // 씬의 빛 구획(대기 중이면 대기 목록) 안 번호
            bool pending;          // 아직 첫 당김 전(대기 목록에 있음)
        };
        void pushRegistration(const Registration& r);
        /// i 번 기록을 맨 끝 기록으로 메웁니다. 옮겨진 기록이 가리키는 씬의 역참조도 고칩니다.
        void dropRegistration(uint32_t i);

        Params params{ { 1.0f, 1.0f, 1.0f }, 1.0f, 10.0f, 0.0f, 0.785398163f, static_cast<uint32_t>(LightType::POINT) };
        Registration inlineRegistrations[INLINE_REGISTRATIONS];
        Registration* registrations = inlineRegistrations;
        uint16_t registrationCount = 0;
        uint16_t registrationCapacity = INLINE_REGISTRATIONS;
        SceneMotion motion = SceneMotion::DYNAMIC;
        ShadowSlot shadowSlots[MAX_SHADOW_SLOTS];
        uint32_t shadowCount = 0;
        float shadowNormalOffset = 0.0f;
        float shadowBlendWidth = 0.0f;
        bool rayShadow = false;    // setRayShadow
        LightContactShadow contactShadow = LightContactShadow::BY_TYPE;   // setContactShadow
    };

    /// 씬에 등록하는 빛 하나. Source 는 머리말의 "출처"(위치와 +Z 방향을 당김). 나머지는 SceneLightBase.
    template<class Source = TransformTap<3>>
    class SceneLight final : public SceneLightBase {
        static_assert(detail::IsSceneSource<Source, 3>::value, "출처는 TransformTap<3> 또는 TransformRef<3, C> 입니다");
    public:
        SceneLight() = default;

        /// 위치·방향을 가져올 곳. 원하는 Transform 에 attachTo 로 붙입니다(없으면 원점에서 +Z).
        Source source;
    };

    /// 가리개의 출처와 무관한 부분(모양·구분·등록 기록). 직접 만들지 않고 SceneOccluder<Source> 로 만듭니다. 머리말 "가리개".
    /// 복사·이동하지 않습니다. 소멸하면 등록된 모든 씬에서 빠집니다. tick 스레드 전용.
    class SceneOccluderBase {
        friend class Scene3DBase;
        friend class View3D;
        template<class> friend class Scene3D;
    public:
        /// 등록 기록을 힙 없이 담는 칸 수. 넘으면 힙 배열로 옮깁니다.
        static constexpr uint32_t INLINE_REGISTRATIONS = 1;

        SceneOccluderBase(const SceneOccluderBase&) = delete;
        SceneOccluderBase& operator=(const SceneOccluderBase&) = delete;

        /// 상자(지역 중심 ± 반 크기, 구성품 xyz). 유한하지 않거나 반 크기 성분이 0 이하이면 알린 뒤 false(그대로 둠).
        bool setBox(const vec4& center, const vec4& halfExtent);
        /// 사각형(지역 XY 면 위의 중심 ± 반 크기). 유한하지 않거나 반 크기 성분이 0 이하이면 알린 뒤 false(그대로 둠).
        bool setQuad(const vec4& center, const vec2& halfSize);
        /// 구. 유한하지 않거나 반지름이 0 이하이면 알린 뒤 false(그대로 둠).
        bool setSphere(const vec4& center, float radius);
        OccluderShape getShape() const noexcept { return static_cast<OccluderShape>(params.shape); }
        /// 지역 중심(w = 0).
        vec4 getCenter() const noexcept { return vec4(params.center[0], params.center[1], params.center[2], 0.0f); }
        /// 반 크기(w = 0): 상자는 xyz, 사각형은 xy(z = 0), 구는 x = 반지름(나머지 0).
        vec4 getHalfExtent() const noexcept { return vec4(params.extent[0], params.extent[1], params.extent[2], 0.0f); }
        /// 구의 반지름(다른 모양은 반 크기 x).
        float getRadius() const noexcept { return params.extent[0]; }

        /// 움직임 구분을 정합니다. 등록된 동안에는 알린 뒤 false(그대로 둠). 기본 DYNAMIC.
        bool setMotion(SceneMotion m);
        SceneMotion getMotion() const noexcept { return motion; }

    protected:
        /// 상자(중심 0, 반 크기 0.5), 구분 DYNAMIC.
        SceneOccluderBase() = default;
        ~SceneOccluderBase();

    private:
        /// 모양 값. 씬이 SEMI 비교에 사본을 들고 memcmp 하므로 채움 칸이 없게 4바이트 칸만 둡니다.
        struct Params {
            float center[3];
            float extent[3];
            uint32_t shape;
        };
        struct Registration {
            Scene3DBase* scene;
            uint32_t index;        // 씬의 가리개 구획(대기 중이면 대기 목록) 안 번호
            bool pending;          // 아직 첫 당김 전(대기 목록에 있음)
        };
        void pushRegistration(const Registration& r);
        /// i 번 기록을 맨 끝 기록으로 메웁니다. 옮겨진 기록이 가리키는 씬의 역참조도 고칩니다.
        void dropRegistration(uint32_t i);

        Params params{ { 0.0f, 0.0f, 0.0f }, { 0.5f, 0.5f, 0.5f }, static_cast<uint32_t>(OccluderShape::BOX) };
        Registration inlineRegistrations[INLINE_REGISTRATIONS];
        Registration* registrations = inlineRegistrations;
        uint16_t registrationCount = 0;
        uint16_t registrationCapacity = INLINE_REGISTRATIONS;
        SceneMotion motion = SceneMotion::DYNAMIC;
    };

    /// 씬에 등록하는 가리개 하나. Source 는 머리말의 "출처". 나머지는 SceneOccluderBase.
    template<class Source = TransformTap<3>>
    class SceneOccluder final : public SceneOccluderBase {
        static_assert(detail::IsSceneSource<Source, 3>::value, "출처는 TransformTap<3> 또는 TransformRef<3, C> 입니다");
    public:
        SceneOccluder() = default;

        /// 행렬을 가져올 곳. 원하는 Transform 에 attachTo 로 붙입니다(없으면 항등).
        Source source;
    };

    /// 3D 렌더 씬의 출처와 무관한 부분(구획·경계 목록·세트 3). 직접 만들지 않고 Scene3D<Source> 로 만듭니다. 머리말 참고.
    /// 복사·이동하지 않습니다. 실행 그래프 노드이고(머리말 "시간"), 보기만 선행으로 겁니다.
    class Scene3DBase : ExecGraph {
        friend class RenderItem3DBase;
        friend class SceneLightBase;
        friend class SceneOccluderBase;
        friend class View3D;
        friend class SceneAccelBuilder;
    public:
        Scene3DBase(const Scene3DBase&) = delete;
        Scene3DBase& operator=(const Scene3DBase&) = delete;

        SceneBounds boundsKind() const noexcept { return boundsType; }

        /// 한 구획의 월드 경계(SoA, 읽기 전용). 마지막 씬 갱신 때의 값이고, 그 뒤 등록한 것은 아직 없습니다.
        /// AABB 씬은 중심 cx·cy·cz 와 반 크기 ex·ey·ez, 구 씬은 중심과 반지름 r 이 있고 나머지는 nullptr 입니다.
        /// 배열은 16바이트 정렬이고 4 의 배수까지 읽을 수 있어 cullAABBs·cullSpheres 에 그대로 넘깁니다.
        /// items[i] 가 i 번 경계의 항목입니다. 등록·해제·씬 갱신이 있으면 무효입니다.
        struct BoundsView {
            const float* cx;
            const float* cy;
            const float* cz;
            const float* ex;
            const float* ey;
            const float* ez;
            const float* r;
            RenderItem3DBase* const* items;
            uint32_t count;
        };
        BoundsView bounds(SceneMotion motion) const;

        /// 한 구획의 세트 3(동적 UBO 하나, 칸 i = bounds 의 i 번). 마지막 씬 갱신 때의 것이고, 없으면(비었음·디바이스 없음·생성 실패) 빈 핸들.
        /// 칸을 늘리거나 STATIC 을 다시 만들면 핸들이 바뀌므로 그릴 때마다 다시 읽습니다.
        const ShaderResourceSet& instanceSet(SceneMotion motion) const { return blocks[static_cast<uint32_t>(motion)].set; }
        /// DYNAMIC·SEMI 구획의 칸을 적어도 count 개로 잡아 둡니다(다음 씬 갱신에서 만듦). 늘리기만 하고 줄이지 않습니다.
        /// STATIC 은 등록 수에 꼭 맞춰 다시 만들므로 무시합니다.
        void reserve(SceneMotion motion, uint32_t count);

        /// 씬 전체 인스턴스 저장 버퍼(칸 SceneInstanceRecord, spec-09a RT1). 저장 버퍼가 있는 백엔드(Graphics::supports(STORAGE_BUFFER))
        /// 에서만 만들고 없으면 빈 핸들입니다. 세트에 묶지 않으므로 읽는 쪽(광선 기법 노드 등)이 묶습니다. 버퍼 하나를 구분마다 구획으로
        /// 나누고(instanceRecordBase), 구획의 i 번 칸이 세트 3 의 칸 i 와 같은 항목입니다. 씬 갱신이 세트 3 과 같은 차례로 같은 원본에서
        /// 채웁니다(STATIC 은 등록·해제가 있던 갱신, DYNAMIC 은 매 갱신 전부, SEMI 는 다시 쓴 칸). 구획이 모자라면 두 배로 새로 만들어
        /// (핸들이 바뀜) 통째로 올리므로 쓸 때마다 다시 읽습니다. 실패는 세트 3 과 같게 다룹니다. 정적 저장 버퍼 하나(칸 크기 = 144B ×
        /// 전체 칸 수, 칸 수 1)라 셰이더는 STATIC_STORAGE 자리에 readonly 원소 배열로 선언합니다.
        const StorageBuffer& instanceRecords() const noexcept { return recordBuffer; }
        /// 구분 motion 구획의 첫 칸 번호(instanceRecords 안). 버퍼를 새로 만들면 바뀝니다.
        uint32_t instanceRecordBase(SceneMotion motion) const noexcept { return recordBase[static_cast<uint32_t>(motion)]; }

        /// 한 구획의 빛(SoA, 읽기 전용). 마지막 씬 갱신 때의 값이고, 그 뒤 등록한 것은 아직 없습니다. 컬링 구는 중심 cx·cy·cz 와
        /// 반지름 r(16바이트 정렬, 4 의 배수까지 읽힘)이고 방향광은 (0, 0, 0)·0 입니다(보기는 종류로 걸러 늘 넣음).
        /// data[i]·lights[i] 가 i 번 빛의 월드 값과 빛입니다. 빛의 등록·해제·씬 갱신이 있으면 무효입니다.
        struct LightView {
            const float* cx;
            const float* cy;
            const float* cz;
            const float* r;
            const SceneLightData* data;
            SceneLightBase* const* lights;
            uint32_t count;
        };
        LightView lights(SceneMotion motion) const;
        /// 한 구획의 가리개(읽기 전용). 마지막 씬 갱신 때의 값이고, 그 뒤 등록한 것은 아직 없습니다. data[i] 가 i 번 가리개의 월드 모양,
        /// cx·cy·cz·ex·ey·ez 가 그것을 감싸는 축 정렬 상자의 중심·반 크기(16바이트 정렬, 4 의 배수까지 읽힘)라 cullAABBs 에 그대로
        /// 넘깁니다. occluders[i] 가 i 번 가리개입니다. 가리개의 등록·해제·씬 갱신이 있으면 무효입니다.
        struct OccluderView {
            const float* cx;
            const float* cy;
            const float* cz;
            const float* ex;
            const float* ey;
            const float* ez;
            const SceneOccluderData* data;
            SceneOccluderBase* const* occluders;
            uint32_t count;
        };
        OccluderView occluders(SceneMotion motion) const;
        /// 반구 환경광: 위(+Y)·아래 선형 RGB(셰이더가 법선 y 로 섞음). 성분이 음수이거나 유한하지 않으면 알린 뒤 그대로 둠. 기본 0.
        /// 다음 보기 갱신부터 빛 블록에 들어갑니다.
        void setAmbient(const vec3& sky, const vec3& ground);
        vec3 getAmbientSky() const noexcept { return vec3(ambientSky.x, ambientSky.y, ambientSky.z); }
        vec3 getAmbientGround() const noexcept { return vec3(ambientGround.x, ambientGround.y, ambientGround.z); }

    protected:
        explicit Scene3DBase(SceneBounds bounds);
        /// 남은 항목·빛·가리개의 등록을 지웁니다(항목·빛·가리개는 그대로 삶).
        ~Scene3DBase() override;

        /// Scene3D::add·remove 의 몸통(출처 타입은 Scene3D 가 이미 맞춤).
        bool addItem(RenderItem3DBase* item);
        void removeItem(RenderItem3DBase* item);
        /// Scene3D::addLight·removeLight 의 몸통.
        bool addLightItem(SceneLightBase* light);
        void removeLightItem(SceneLightBase* light);
        /// Scene3D::addOccluder·removeOccluder 의 몸통.
        bool addOccluderItem(SceneOccluderBase* occluder);
        void removeOccluderItem(SceneOccluderBase* occluder);

        /// 구분 하나의 구획. 번호 i 의 항목·역참조·경계·칸이 같은 자리에 있습니다.
        struct Block {
            Array<RenderItem3DBase*> items;
            Array<uint32_t> registrationSlot;   // items[i]->registrations 안 번호
            detail::AlignedFloatArray cx, cy, cz, ex, ey, ez, r;
            Array<SceneInstanceData> instances;  // 마지막으로 쓴 칸(GPU 로 올린 것의 CPU 사본). SEMI 는 이것과 비교
            Array<SceneInstanceRecord> records;  // 인스턴스 저장 버퍼 칸(instances 와 같은 자리, 저장 버퍼가 없어도 채움)
            uint32_t recordCapacity = 0;               // 저장 버퍼의 이 구획 칸 수
            bool recordStale = false;                  // STATIC: 저장 버퍼 구획을 다시 올려야 함
            UniformBuffer buffer;
            ShaderResourceSet set;
            uint32_t capacity = 0;                     // buffer 의 칸 수(DYNAMIC·SEMI)
            uint32_t reserved = 0;
            bool stale = false;                        // STATIC: 다시 만들어야 함
            bool alerted = false;                      // 생성 실패 알림을 한 번만
            Array<uint32_t> dirtySlots;          // SEMI: 올릴 칸(중복 없음)
            Array<uint8_t> slotDirty;
        };
        /// 아직 첫 당김 전인 등록.
        struct Pending {
            Array<RenderItem3DBase*> items;
            Array<uint32_t> registrationSlot;
        };

        /// 구획(또는 대기 목록)의 i 번을 맨 끝 것으로 메웁니다. 옮겨진 항목의 기록 번호를 고칩니다.
        void removeAt(SceneMotion motion, bool pending, uint32_t i);
        /// 항목 기록이 옮겨졌을 때(dropRegistration) 이 씬 쪽 역참조를 고칩니다.
        void setRegistrationSlot(SceneMotion motion, bool pending, uint32_t i, uint32_t slot);
        /// 행렬 m 으로 i 번 경계와 칸 사본(세트 3·인스턴스 저장 버퍼)을 씁니다. fresh 면 저장 버퍼 칸의 지난 행렬도 m 입니다.
        void writeInstance(Block& b, uint32_t i, const RenderItem3DBase& item, const cmat4& m, bool fresh);
        /// 인스턴스 저장 버퍼를 만들거나 늘리고 바뀐 칸을 올립니다(upload 끝, 저장 버퍼가 있는 백엔드만).
        void uploadRecords();
        /// SEMI 의 칸 i 를 올릴 목록에 넣습니다.
        static void markSlot(Block& b, uint32_t i);
        /// 구획마다 버퍼·세트를 만들거나 늘리고 바뀐 칸을 올립니다(씬 갱신 끝).
        void upload();

        /// 구분 하나의 빛 구획. 번호 i 의 빛·역참조·구·월드 값·당긴 행렬·값 사본이 같은 자리에 있습니다.
        struct LightBlock {
            Array<SceneLightBase*> lights;
            Array<uint32_t> registrationSlot;    // lights[i]->registrations 안 번호
            detail::AlignedFloatArray cx, cy, cz, r;
            Array<SceneLightData> data;
            Array<cmat4> models;                 // 마지막으로 당긴 행렬(SEMI 비교·TransformRef STATIC 검사)
            Array<SceneLightBase::Params> params; // 마지막으로 쓴 값(SEMI 비교)
        };
        struct LightPending {
            Array<SceneLightBase*> lights;
            Array<uint32_t> registrationSlot;
        };
        /// 빛 구획(또는 대기 목록)의 i 번을 맨 끝 것으로 메웁니다. 옮겨진 빛의 기록 번호를 고칩니다.
        void removeLightAt(SceneMotion motion, bool pending, uint32_t i);
        void setLightRegistrationSlot(SceneMotion motion, bool pending, uint32_t i, uint32_t slot);
        /// 행렬 m 으로 i 번 빛의 월드 값·구·사본을 씁니다.
        static void writeLight(LightBlock& b, uint32_t i, const SceneLightBase& light, const cmat4& m);

        /// 구분 하나의 가리개 구획. 번호 i 의 가리개·역참조·감싸는 상자·월드 모양·당긴 행렬·값 사본이 같은 자리에 있습니다.
        struct OccluderBlock {
            Array<SceneOccluderBase*> occluders;
            Array<uint32_t> registrationSlot;    // occluders[i]->registrations 안 번호
            detail::AlignedFloatArray cx, cy, cz, ex, ey, ez;
            Array<SceneOccluderData> data;
            Array<cmat4> models;                 // 마지막으로 당긴 행렬(SEMI 비교·TransformRef STATIC 검사)
            Array<SceneOccluderBase::Params> params; // 마지막으로 쓴 값(SEMI 비교)
        };
        struct OccluderPending {
            Array<SceneOccluderBase*> occluders;
            Array<uint32_t> registrationSlot;
        };
        /// 가리개 구획(또는 대기 목록)의 i 번을 맨 끝 것으로 메웁니다. 옮겨진 가리개의 기록 번호를 고칩니다.
        void removeOccluderAt(SceneMotion motion, bool pending, uint32_t i);
        void setOccluderRegistrationSlot(SceneMotion motion, bool pending, uint32_t i, uint32_t slot);
        /// 행렬 m 으로 i 번 가리개의 월드 모양·감싸는 상자·사본을 씁니다.
        static void writeOccluder(OccluderBlock& b, uint32_t i, const SceneOccluderBase& occluder, const cmat4& m);

        Block blocks[SCENE_MOTION_COUNT];
        Pending pending;
        LightBlock lightBlocks[SCENE_MOTION_COUNT];
        LightPending lightPending;
        OccluderBlock occluderBlocks[SCENE_MOTION_COUNT];
        OccluderPending occluderPending;
        vec4 ambientSky{ 0, 0, 0, 0 };
        vec4 ambientGround{ 0, 0, 0, 0 };
        StorageBuffer recordBuffer;                    // instanceRecords
        uint32_t recordBase[SCENE_MOTION_COUNT] = {};
        Array<uint32_t> recordDirty;             // 이번 upload 의 SEMI 칸(정렬, 저장 버퍼용 사본)
        bool recordAlerted = false;                    // 생성 실패 알림을 한 번만
        Array<View3D*> views;   // 이 씬을 보는 보기
        SceneAccelBuilder* accel = nullptr;   // 이 씬의 가속 구조 빌더(머리말 "광선", setScene)
        uint32_t revision = 0;        // 구획을 바꿀 때마다(해제·씬 갱신) +1. 보기의 컬링 결과가 아직 맞는지 봄
        SceneBounds boundsType;
    };

    /// 3D 렌더 씬. 출처가 Source 인 항목만 받습니다. 나머지는 Scene3DBase.
    /// 출처 12가지(TransformTap<3>, TransformRef<3, C> 11가지)를 명시적으로 인스턴스화합니다.
    template<class Source = TransformTap<3>>
    class Scene3D final : public Scene3DBase {
        static_assert(detail::IsSceneSource<Source, 3>::value, "출처는 TransformTap<3> 또는 TransformRef<3, C> 입니다");
    public:
        explicit Scene3D(SceneBounds bounds = SceneBounds::AABB) : Scene3DBase(bounds) {}

        /// 등록합니다. 항목의 움직임 구분에 맞는 구획으로, 다음 씬 갱신에서 첫 당김을 하고 경계 목록에 들어갑니다.
        /// nullptr·이미 이 씬에 있음·지역 경계 종류가 씬과 다름·지역 AABB 가 빔은 알린 뒤 false(등록 안 함).
        bool add(RenderItem3D<Source>* item) { return addItem(item); }
        /// 이 씬에서 뺍니다. 등록되어 있지 않으면 알린 뒤 아무것도 하지 않습니다.
        void remove(RenderItem3D<Source>* item) { removeItem(item); }
        /// 빛을 등록합니다. 빛의 움직임 구분에 맞는 구획으로, 다음 씬 갱신에서 첫 당김을 합니다.
        /// nullptr·이미 이 씬에 있음은 알린 뒤 false(등록 안 함).
        bool addLight(SceneLight<Source>* light) { return addLightItem(light); }
        /// 이 씬에서 뺍니다. 등록되어 있지 않으면 알린 뒤 아무것도 하지 않습니다.
        void removeLight(SceneLight<Source>* light) { removeLightItem(light); }
        /// 가리개를 등록합니다. 가리개의 움직임 구분에 맞는 구획으로, 다음 씬 갱신에서 첫 당김을 합니다.
        /// nullptr·이미 이 씬에 있음은 알린 뒤 false(등록 안 함).
        bool addOccluder(SceneOccluder<Source>* occluder) { return addOccluderItem(occluder); }
        /// 이 씬에서 뺍니다. 등록되어 있지 않으면 알린 뒤 아무것도 하지 않습니다.
        void removeOccluder(SceneOccluder<Source>* occluder) { removeOccluderItem(occluder); }

    private:
        /// 씬 갱신.
        void execute() override;
    };

    /// 3D 보기. 머리말의 "보기". 복사·이동하지 않습니다. tick 스레드 전용(viewSet·viewSlot·visible 은 record 에서 읽기만).
    /// 실행 그래프 노드이고(머리말 "시간"), ExecGraph 를 비공개로 잇습니다.
    class View3D final : ExecGraph, public PassRecorder {
        friend class Scene3DBase;
        friend class ShadowAtlas;
    public:
        /// 켜짐, 원근(fovY 60°, near 0.1, far 무한), 정렬 DISTANCE.
        View3D();
        /// 보던 씬들에서 빠지고, 노드들의 기록 콜백이 이 보기면 비웁니다.
        ~View3D() override;
        View3D(const View3D&) = delete;
        View3D& operator=(const View3D&) = delete;

        /// 카메라. 원하는 Transform 에 attachTo 로 붙입니다(없으면 원점에서 +Z 를 봄). 뷰 행렬은 그 전역 행렬의 역입니다.
        TransformTap<3> camera;

        /// 원근 투영. 0 < fovY < π, 0 < zNear < zFar(zFar 가 +무한이면 무한 원근). 잘못되면 알린 뒤 그대로 둠.
        void setPerspective(float fovY, float zNear, float zFar);
        /// 직교 투영. 세로 높이 height(> 0, 너비는 height × 비율), zNear < zFar. 잘못되면 알린 뒤 그대로 둠.
        void setOrthographic(float height, float zNear, float zFar);
        /// 투영 행렬을 그대로(엔진 규약 ClipConvention::STANDARD, 역 Z). 타깃 비율은 보지 않고, 패스마다 클립 규약·화면 회전만 맞춥니다.
        /// 그림자 보기처럼 아틀라스 칸에 그리는 보기에 씁니다(머리말 "그림자"). 컬링 절두체도 이 행렬에서 냅니다. 성분이 유한하지
        /// 않으면 알린 뒤 그대로 둠. setPerspective·setOrthographic 을 부르면 그쪽으로 돌아갑니다.
        void setProjectionMatrix(const cmat4& m);

        /// 끄면 얼리고(freeze) 보이는 목록을 그 자리에서 비웁니다. 켜면 녹입니다. 머리말 "시간".
        void setEnabled(bool on);
        bool isEnabled() const noexcept { return enabled; }
        /// 정렬 기준값을 재는 방식. AXIS 의 axis 는 정규화해 씁니다(0 이거나 유한하지 않으면 알린 뒤 그대로 둠).
        void setSortMode(ViewSortMode mode, const vec3& axis = vec3(0, 0, 1));
        ViewSortMode getSortMode() const noexcept { return sortMode; }
        /// 셰이더 끝에서 톤 매핑하는 셰이더가 쓸 노출(> 0, 유한)과 곡선. 세트 1 칸(SceneViewData::toneMap)에 다음 보기 갱신부터 들어갑니다.
        /// 잘못되면 알린 뒤 그대로 둠. 기본 1·ACES. 톤 매핑 패스(ToneMapper)는 자기 값을 따로 씁니다.
        void setExposure(float e);
        float getExposure() const noexcept { return exposure; }
        void setToneMapCurve(ToneMapCurve c);
        ToneMapCurve getToneMapCurve() const noexcept { return toneMapCurve; }
        /// 카메라를 끊어 옮겼다고 알립니다(장면 전환·순간 이동). 다음 보기 갱신에서 세트 1 칸의 prevViewProj 가 이번 값과 같아집니다.
        /// 엔진은 끊김을 추측하지 않습니다(spec-09a Q9). 한 번 쓰이고 지워집니다.
        void cutHistory() noexcept { historyCut = true; }
        /// 투영 지터(spec-09c RT4a, Q2): 켜면 보기 갱신마다 Halton(2, 3) 수열의 다음 표본(samples 개를 돌고 처음으로)을 하위 픽셀 오프셋
        /// (−0.5 ~ 0.5 물리 픽셀)으로 proj 에 넣습니다(SceneViewData::jitter). samples 는 1 ~ 64(밖이면 알린 뒤 그대로 둠). 기본 끔. 켜고 끄는
        /// 것은 윗단 몫입니다(TAA 없이 켜면 화면이 흔들림). 켤 때마다 수열은 처음부터입니다.
        /// 표본 수 > 1(MSAA) 타깃이 있는데 켜면 조합 거절(spec-09c Q13): 조용히 false, INVALID_ARGUMENT·TEMPORAL_MULTISAMPLE(Graphics::lastReason),
        /// 아무것도 안 바꿈. 켠 뒤 타깃 패스를 MSAA 로 갈아 끼우면 보기 갱신이 한 번 알리고 그 조합만 지터 0 으로 그립니다.
        bool setJitter(bool on, uint32_t samples = 8);
        bool isJitterOn() const noexcept { return jitterOn; }
        uint32_t jitterSamples() const noexcept { return jitterCount; }
        /// 지난 보기 갱신이 끊긴 프레임(cutHistory)이었나. 시간 기반 노드(TemporalAA)가 기록을 버릴지 읽습니다.
        bool isHistoryCut() const noexcept { return probeCut; }
        /// 등록한 노드(addTarget) 패스의 표본 수 중 가장 큰 것(노드가 없거나 패스가 아직 없으면 1). 시간 기반 노드의 MSAA 조합 거절이 씁니다.
        uint32_t maxTargetSamples() const;

        /// 받는 쪽이 그림자를 읽을 깊이 아틀라스(ShadowAtlas 노드 패스의 depthTarget, sampledAfter). 세트 1 에 비교 샘플러와 함께
        /// 들어가고(머리말 "세트 1") 다음 보기 갱신부터 씁니다. nullptr 이면 1×1 빈 깊이를 넣고, 그동안 빛 블록에 그림자 칸을 넣지
        /// 않습니다. 아틀라스를 다시 만들면(크기) 새 텍스처로 다시 부릅니다. 핸들을 쥡니다.
        void setShadowAtlas(const Texture* depth);
        const Texture& getShadowAtlas() const noexcept { return shadowAtlas; }
        /// 빛 고르기(머리말 "빛"). 끄면 보기 갱신이 빛을 컬링·고르지 않고 빛 블록의 빛·그림자 칸 수를 0 으로 둡니다(환경광은 넣음,
        /// visibleLights 도 같음). 빛 블록을 읽지 않는 보기(그림자 보기 등)에 씁니다. 다음 보기 갱신부터. 기본 켬.
        void setLightsEnabled(bool on) noexcept { lightsEnabled = on; }
        bool areLightsEnabled() const noexcept { return lightsEnabled; }
        /// 가림(머리말 "가림"). 다음 보기 갱신부터. 기본 끔. 버퍼는 처음 켜진 갱신에서 만듭니다.
        void setOcclusionEnabled(bool on) noexcept { occlusionEnabled = on; }
        bool isOcclusionEnabled() const noexcept { return occlusionEnabled; }
        /// 가림 버퍼 크기(픽셀). 0 이거나 OcclusionBuffer::MAX_SIZE 를 넘으면 알린 뒤 false(그대로 둠). 기본 320×180.
        bool setOcclusionResolution(uint32_t width, uint32_t height);
        uint32_t getOcclusionWidth() const noexcept { return occlusionWidth; }
        uint32_t getOcclusionHeight() const noexcept { return occlusionHeight; }
        /// 씬마다 그릴 가리개 수의 상한. 0 이면 상한 없음(기본).
        void setOcclusionBudget(uint32_t count) noexcept { occlusionBudget = count; }
        uint32_t getOcclusionBudget() const noexcept { return occlusionBudget; }
        /// 그릴 가리개의 최소 투영 크기(화면 높이 비율). 음수이거나 유한하지 않으면 알린 뒤 false(그대로 둠). 0 이면 다 그림(기본).
        bool setOcclusionMinSize(float ratio);
        float getOcclusionMinSize() const noexcept { return occlusionMinSize; }
        /// 빛 클러스터(머리말 "forward+"). 다음 보기 갱신부터. 기본 끔. 켜기는 저장 버퍼가 없는 백엔드(Graphics::supports(STORAGE_BUFFER)
        /// 가 거짓, 디바이스를 만들기 전 포함)에서 로그 한 줄을 남기고 false(꺼진 그대로, Debug 에서도 멈추지 않음). 끄기는 늘 true.
        bool setLightClustersEnabled(bool on);
        bool areLightClustersEnabled() const noexcept { return lightClustersEnabled; }
        /// 클러스터 격자: 타일 한 변 픽셀(패스 논리 크기 기준, ≥ 1), 깊이 조각 수(≥ 1), 조각 분포 0 < near < far(유한). 잘못되면 알린 뒤
        /// false(그대로 둠). 기본 64·24·0.1·1000(S6d 측정으로 정함).
        bool setLightClusterGrid(uint32_t tilePixels, uint32_t slices, float depthNear, float depthFar);
        uint32_t getLightClusterTileSize() const noexcept { return clusterTile; }
        uint32_t getLightClusterSlices() const noexcept { return clusterSlices; }
        float getLightClusterNear() const noexcept { return clusterNear; }
        float getLightClusterFar() const noexcept { return clusterFar; }
        /// 클러스터 상한: 씬마다 클러스터 빛 배열에 넣는 점·스폿 수(SCENE_LIGHT_MAX 이상 — 빛 블록의 점·스폿이 늘 들어감)와 클러스터마다
        /// 빛 수(≥ 1). 넘치면 빛 고르기 점수 순서로 자르고 알리지 않습니다. 잘못되면 알린 뒤 false(그대로 둠). 기본 1024·256(S6d: 64 는 빛이 빽빽한 장면에서 많이 잘리고, 256 의 추가 비용은 작음).
        bool setLightClusterLimits(uint32_t sceneLights, uint32_t perCluster);
        uint32_t getLightClusterSceneLimit() const noexcept { return clusterSceneLimit; }
        uint32_t getLightClusterMax() const noexcept { return clusterMax; }

        /// 볼 씬을 뒤에 더합니다(쌓기 순서). 씬을 이 보기의 선행(키 = 씬 번호)에 겁니다. nullptr·이미 있음은 알린 뒤 false.
        bool addScene(Scene3DBase* scene);
        /// 뺍니다. 없으면 알린 뒤 아무것도 하지 않습니다. 뒤 씬들의 번호(선행 키)가 하나씩 당겨집니다.
        void removeScene(Scene3DBase* scene);
        uint32_t sceneCount() const noexcept { return static_cast<uint32_t>(links.size()); }
        Scene3DBase* scene(uint32_t i) const { return links[i].scene; }

        /// 이 보기가 공급할 노드와 그 노드에서 차례로 그릴 패스 종류들(passes[0..count), 복사함). 세트 1 조합을 모으고 record 에서
        /// 종류를 고르는 데 씁니다. count 가 0 이면 세트 1 조합에만 들고 그리지 않습니다.
        /// 노드의 기록 콜백을 이 보기로 하고(setRecorder, count 0 이면 콜백은 건드리지 않음 — 세트 1 을 읽는 윗단 콜백을 둘 수 있음),
        /// 노드의 key 자리 선행에 이 보기를 겁니다(setPredecessor 의 규칙대로 그 자리에 있던 것은 대체됨). 엔진이 예약하는 키는
        /// 없습니다. 노드보다 먼저 돌아야 할 다른 선행보다 작은 키를 고르면 됩니다.
        /// nullptr 노드·이미 있음·노드에 다른 기록 콜백이 있음(count > 0)·빈 종류·겹친 종류·count > SCENE_PASS_MAX 는 알린 뒤 false(아무것도 안 바꿈).
        /// 지터를 켠 채(setJitter) 표본 수 > 1 패스의 노드는 조합 거절(조용히 false, INVALID_ARGUMENT·TEMPORAL_MULTISAMPLE, 아무것도 안 바꿈).
        /// record 는 패스 노드를 패스 핸들로 찾고, 못 찾으면 첫 화면 노드의 종류들을, 그것도 없으면 디버그에서 알린 뒤 그리지 않습니다.
        /// setRecorder 가 false 면 기록 콜백은 건드리지 않고(다른 콜백이 있어도 됨) 종류만 준비합니다. 그 콜백이 이 보기의 record 를
        /// 부릅니다(ShadowAtlas).
        bool addTarget(PassGraph* node, int key, const ScenePass* passes, uint32_t count, bool setRecorder = true);
        bool addTarget(PresentGraph* node, int key, const ScenePass* passes, uint32_t count, bool setRecorder = true);
        /// 사슬의 서브패스 노드(spec-06f S7c). 패스는 chain.pass(subpass) 이고 record 가 그 핸들로 찾습니다(규칙은 패스 노드와 같음).
        /// 사슬을 갈아 끼우면(setChain) 다음 보기 갱신부터 새 패스를 씁니다.
        bool addTarget(SubpassGraph* node, int key, const ScenePass* passes, uint32_t count, bool setRecorder = true);
        /// addTarget 이 한 것을 모두 풉니다: 기록 콜백이 이 보기면 비우고, 그 키 자리에 아직 이 보기가 있으면 비웁니다(노드가 이미
        /// 소멸했으면 목록에서만 뺌). 없으면 알린 뒤 아무것도 하지 않습니다.
        void removeTarget(GfxGraph* node);

        /// 이 보기를 node 의 key 자리 선행에 겁니다(머리말 "병렬"의 합류 노드 J). 그 자리에 있던 것은 대체되고, nullptr 은 알린 뒤 무시.
        /// gfx 노드는 GfxGraph 판으로 넘깁니다(gfx 연결 정리를 거침).
        void precede(ExecGraph* node, int key);
        void precede(GfxGraph* node, int key);
        /// node 의 key 자리에 이 보기가 있으면 비웁니다(다른 선행이거나 node 가 이미 소멸했으면 아무것도 안 함). nullptr 은 알린 뒤 무시.
        void unprecede(ExecGraph* node, int key);
        void unprecede(GfxGraph* node, int key);

        /// 마지막 보기 갱신 때의 컬링 결과. sceneIndex 번째 씬의 구분 motion 구획에서 보이는 번호(그 씬 bounds(motion) 의 번호,
        /// 오름차순)와 같은 자리의 정렬 기준값. 그 뒤 씬에 해제·갱신이 있었으면 디버그에서 알리고 빈 목록.
        struct VisibleList {
            const uint32_t* indices;
            const float* keys;
            uint32_t count;
        };
        VisibleList visible(uint32_t sceneIndex, SceneMotion motion) const;
        /// 마지막 보기 갱신 때의 컬링 절두체(규약 무관).
        const Frustum& cullingFrustum() const noexcept { return frustum; }

        /// 세트 0(머리말의 "세트 0"). nullptr 이면 묶지 않습니다. 세트는 가리키는 동안 살아 있어야 합니다.
        void setFrameSet(const ShaderResourceSet* s) noexcept { frameSet = s; }
        const ShaderResourceSet* getFrameSet() const noexcept { return frameSet; }

        /// 마지막 보기 갱신 때 sceneIndex 번째 씬에서 고른 빛(세트 1 칸의 빛 블록과 같은 것, 머리말 "빛"). 다음 보기 갱신까지 유효하고
        /// 그 사이 빛이 해제되어도 사본이라 그대로입니다. 범위 밖 번호는 디버그에서 알린 뒤 빈 블록(빛 0).
        const SceneLightBlock& visibleLights(uint32_t sceneIndex) const;

        /// 세트 1(동적 UBO 하나, 칸은 viewSlot). 없으면(조합 없음·디바이스 없음·생성 실패) 빈 핸들. 그릴 때마다 다시 읽습니다.
        const ShaderResourceSet& viewSet() const noexcept { return set; }
        /// 세트 1 의 클러스터 판(머리말 "forward+", 동적 번호 둘 다 viewSlot). 빛 클러스터를 껐거나 만들지 못했으면 빈 핸들.
        const ShaderResourceSet& lightClusterViewSet() const noexcept { return clusterSet; }
        /// 마지막 보기 갱신 때 세트 1 칸 slot(viewSlot 번호)의 클러스터 칸(SceneClusterHeader + words, yr_cluster.h). 클러스터가 없는
        /// 칸·범위 밖은 빈 배열. 다음 보기 갱신까지 유효합니다(올린 것의 CPU 사본).
        const Array<uint32_t>& lightClusterSlot(uint32_t slot) const;
        /// sceneIndex 번째 씬의 세트 1 광선 판(머리말 "광선": 동적 UBO 0 + 아틀라스 1 + 비교 샘플러 2 + TLAS 3, 동적 번호는 viewSlot).
        /// 그 씬에 빌더·TLAS 가 없거나 RAY_QUERY 가 없거나 만들지 못했으면 빈 핸들. 범위 밖 번호는 디버그에서 알린 뒤 빈 핸들.
        const ShaderResourceSet& rayQueryViewSet(uint32_t sceneIndex) const;
        /// 프로브 노드(머리말 "프로브"). nullptr 이면 뗍니다. 다른 보기에 붙은 노드는 그 보기에서 떼어 옵니다. 노드가 먼저 소멸하면
        /// 스스로 뗍니다. 다음 보기 갱신부터 판을 만듭니다.
        void setProbeGI(ProbeGI* probe);
        ProbeGI* getProbeGI() const noexcept { return probeGI; }
        /// 세트 1 프로브 판(머리말 "프로브"). 노드가 없거나 자원이 없거나 만들지 못했으면 빈 핸들.
        const ShaderResourceSet& probeViewSet() const noexcept { return probeSet; }
        /// 광선 그림자 마스크 노드(머리말 "마스크"). nullptr 이면 뗍니다. 다른 보기에 붙은 노드는 그 보기에서 떼어 옵니다. 노드가 먼저 소멸하면
        /// 스스로 뗍니다. 다음 보기 갱신부터 판을 만듭니다. 노드의 실행은 이 보기 갱신 뒤여야 합니다(이 보기가 그린 깊이·법선 선행 노드를
        /// 노드의 선행으로 걸면 됨 — yr_ray_shadow_mask.h 머리말 "노드").
        void setRayShadowMask(RayShadowMask* mask);
        RayShadowMask* getRayShadowMask() const noexcept { return rayShadowMask; }
        /// SSAO 노드(머리말 "SSAO", yr_ambient_occlusion.h). nullptr 이면 뗍니다. 다른 보기에 붙은 노드는 그 보기에서 떼어 옵니다. 노드가 먼저
        /// 소멸하면 스스로 뗍니다. 다음 보기 갱신부터 노드에 세트 1 버퍼를 줍니다.
        void setAmbientOcclusion(AmbientOcclusion* ao);
        AmbientOcclusion* getAmbientOcclusion() const noexcept { return ambientOcclusion; }
        /// SSR 노드(머리말 "SSR", yr_screen_reflection.h). nullptr 이면 뗍니다. 다른 보기에 붙은 노드는 그 보기에서 떼어 옵니다. 노드가 먼저
        /// 소멸하면 스스로 뗍니다. 다음 보기 갱신부터 노드에 세트 1 버퍼를 줍니다.
        void setScreenSpaceReflection(ScreenSpaceReflection* ssr);
        ScreenSpaceReflection* getScreenSpaceReflection() const noexcept { return screenSpaceReflection; }
        /// 접촉 그림자 노드(머리말 "접촉", yr_contact_shadow.h). nullptr 이면 뗍니다. 다른 보기에 붙은 노드는 그 보기에서 떼어 옵니다. 노드가 먼저
        /// 소멸하면 스스로 뗍니다. 다음 보기 갱신부터 빛에 채널을 주고 노드에 세트 1 버퍼를 줍니다.
        void setContactShadow(ContactShadow* contact);
        ContactShadow* getContactShadow() const noexcept { return contactShadow; }
        /// 세트 1 화면 공간 판(머리말 "화면 공간 판"): effects 조합(AMBIENT_OCCLUSION·REFLECTION·CONTACT_SHADOW 하나 이상), probes 면 프로브 판 꼴. 켠 효과의 노드가
        /// 없거나 출력이 없거나(probes 면 프로브 판이 없거나) 만들지 못했으면 빈 핸들. 모르는 조합도 빈 핸들.
        const ShaderResourceSet& screenSpaceViewSet(BitFlags<LitScreenSpace> effects, bool probes) const noexcept;
        /// 세트 1 마스크 판(머리말 "마스크"). 노드가 없거나 자원이 없거나 만들지 못했으면 빈 핸들.
        const ShaderResourceSet& rayShadowMaskViewSet() const noexcept { return rayMaskSet; }
        /// 세트 1 forward+ 마스크 판(머리말 "마스크", 동적 번호 둘 다 viewSlot). 마스크 판이나 클러스터 판이 없으면 빈 핸들.
        const ShaderResourceSet& rayShadowMaskClusterViewSet() const noexcept { return rayMaskClusterSet; }
        /// 세트 1 프로브 마스크 판(머리말 "마스크"). 마스크 판이나 프로브 판이 없으면 빈 핸들.
        const ShaderResourceSet& probeRayShadowMaskViewSet() const noexcept { return probeRayMaskSet; }
        /// record 안에서 pass 와 sceneIndex 번째 씬에 맞는 세트 1 칸 번호(씬 번호 × 조합 수 + 조합 번호). 맞는 조합이 없으면 같은
        /// 규약·회전, 그다음 같은 규약의 첫 조합, 없으면 조합 0. 씬 번호가 범위 밖이면(씬이 없으면 0 만 됨) 디버그에서 알린 뒤 씬 0 자리.
        uint32_t viewSlot(const RenderPass& pass, uint32_t sceneIndex) const;

        /// 공급(머리말 "공급"). 노드가 부릅니다.
        void record(RenderPass& pass) override;

    private:
        struct Link {
            Scene3DBase* scene;
            uint32_t revision;                               // 컬링했을 때 씬의 revision
            Array<uint32_t> indices[SCENE_MOTION_COUNT];
            Array<float> keys[SCENE_MOTION_COUNT];
            uint32_t count[SCENE_MOTION_COUNT];
            detail::ViewSortCache sorted[2];                 // FRONT_TO_BACK, BACK_TO_FRONT
            SceneLightBlock lights;                          // 이번 보기 갱신에서 고른 빛
            Array<SceneLightData> clusterLights;       // forward+: 클러스터 빛 배열(점·스폿, 점수 순)
            Array<uint32_t> rayShadowBits;             // 빛 번호마다 광선 그림자 표시(머리말 "마스크", 32 개씩 단어)
            ShaderResourceSet rayQuerySet;                   // 세트 1 광선 판(rayQueryViewSet)
            const detail::GfxObject* rayQueryTlas = nullptr; // 광선 판에 든 TLAS·세트 1 UBO·아틀라스(바뀌면 다시 만듦)
            const detail::GfxObject* rayQueryBuffer = nullptr;
            const detail::GfxObject* rayQueryAtlas = nullptr;
        };
        /// 세트 1 칸 하나((씬, 조합)마다).
        struct Slot {
            SceneViewData view;
            SceneLightBlock lights;
        };
        /// 가림의 가리개 후보.
        struct OccluderCandidate {
            float distance;       // 카메라에서 감싸는 상자까지(안이면 0)
            uint8_t motion;
            uint32_t index;       // 그 구분 가리개 구획 안 번호
        };
        /// 빛 고르기의 후보.
        struct LightCandidate {
            float score;          // 방향광은 +무한
            uint8_t motion;
            uint32_t index;       // 그 구분 빛 구획 안 번호
        };
        struct Target {
            PassGraph* pass;
            PresentGraph* present;
            ScenePass passes[SCENE_PASS_MAX];
            uint32_t passCount;
            uint32_t combo;                                  // 이번 보기 갱신의 조합 번호(없으면 UINT32_MAX)
            int key;                                         // 노드 쪽 선행 키
            const ExecGraph* graph;                          // pass·present·subpass 중 하나(살았는지 hasSuccessor 로 봄)
            SubpassGraph* subpass = nullptr;                 // 사슬의 서브패스 노드(pass·present 는 nullptr)
        };
        struct Combo {
            uint32_t width, height;
            ClipConvention clip;
            uint8_t rotation;
            bool multisample;   // 이 조합의 타깃 중 표본 수 > 1 이 있음(지터 0, 조합 비교에는 넣지 않음)
        };

        /// 보기 갱신.
        void execute() override;
        /// 씬이 소멸할 때(Scene3DBase 소멸자) 그 씬을 목록과 선행에서만 뺍니다(뒤 씬들의 키를 당김).
        void dropScene(Scene3DBase* scene);
        /// pass 에 맞는 조합 번호(viewSlot 의 조합 고르기).
        uint32_t comboSlot(const RenderPass& pass) const;

        Array<Link> links;
        Array<Target> targets;
        Array<Combo> combos;
        Array<SceneViewData> comboViews;   // 조합마다의 값(combos 와 같은 자리, 갱신 중에만)
        Array<Combo> prevCombos;           // 지난 보기 갱신의 조합과 그 viewProj(prevViewProj 를 찾음)
        Array<cmat4> prevViewProjs;
        bool historyCut = false;                 // cutHistory
        bool jitterOn = false;                   // setJitter
        uint32_t jitterCount = 8;
        uint32_t jitterIndex = 0;                // 다음 보기 갱신의 Halton 번호(0 부터, jitterCount 로 돎)
        vec2 prevJitter = vec2(0.0f, 0.0f);      // 지난 보기 갱신의 지터(물리 픽셀)
        bool jitterMsaaAlerted = false;          // 지터 + MSAA 조합 알림을 한 번만
        Array<Slot> slots;                 // 칸 사본(씬 번호 × 조합 수 + 조합 번호)
        Array<detail::ViewSortCache::Entry> gathered;   // 정렬에 넘길 이번 보이는 항목(갱신 중에만)
        Array<LightCandidate> lightCandidates;          // 빛 고르기(갱신 중에만)
        Array<uint32_t> lightIndices;                   // 빛 컬링 출력(갱신 중에만)
        Array<OccluderCandidate> occluderCandidates;    // 가림의 가리개(갱신 중에만)
        Array<uint32_t> occluderIndices;                // 가리개 컬링 출력(갱신 중에만)
        OcclusionBuffer occlusion;                            // 가림 버퍼(씬마다 지움)
        UniformBuffer buffer;
        ShaderResourceSet set;
        // forward+(머리말 "forward+"). 빌더·격자 값은 조합과 같은 자리, 칸은 세트 1 칸과 같은 자리.
        struct ClusterGrid {
            uint32_t columns, rows, slices;
            float scaleX, scaleY, depthNear, depthFar;
            cmat4 projection;
            bool ok;                                         // 빌더 준비됨(클러스터 수 상한 안)
        };
        Array<LightClusterBuilder> clusterBuilders;
        Array<ClusterGrid> clusterGrids;
        Array<Array<uint32_t>> clusterWords;
        Array<uint32_t> clusterStaging;                // 올릴 칸(칸 크기 간격)
        StorageBuffer clusterBuffer;
        ShaderResourceSet clusterSet;
        uint32_t clusterCapacity = 0, clusterStride = 0;     // 칸 수, 칸 바이트
        const detail::GfxObject* clusterSetBuffer = nullptr; // 클러스터 판에 든 세트 1 UBO·아틀라스(바뀌면 다시 만듦)
        const detail::GfxObject* clusterSetAtlas = nullptr;
        bool clusterFrame = false;                           // 이번 보기 갱신이 클러스터 칸을 만들었는가
        const ShaderResourceSet* frameSet = nullptr;
        Frustum frustum;
        vec4 sortAxis{ 0, 0, 1, 0 };
        float fovY = 1.04719755f;            // 60°
        float zNear = 0.1f;
        float zFar;                          // 생성자에서 +무한
        float orthoHeight = 1.0f;
        float exposure = 1.0f;
        uint32_t capacity = 0;
        cmat4 projectionMatrix;              // matrixMode 일 때(STANDARD)
        Texture shadowAtlas;                 // setShadowAtlas(빈 핸들이면 emptyAtlas)
        RenderPass emptyAtlasPass;           // 1×1 깊이(sampledAfter, 돌지 않음 — 처음부터 셰이더 읽기 상태, 내용은 읽지 않음)
        Sampler shadowSampler;               // 비교(GTE)·선형·가장자리
        const detail::GfxObject* setAtlas = nullptr;   // 지금 세트 1 에 든 아틀라스(바뀌면 세트를 다시 만듦)
        bool matrixMode = false;
        bool perspectiveMode = true;
        bool enabled = true;
        bool lightsEnabled = true;          // setLightsEnabled
        bool occlusionEnabled = false;      // setOcclusionEnabled
        uint32_t occlusionWidth = 320, occlusionHeight = 180;
        uint32_t occlusionBudget = 0;
        float occlusionMinSize = 0.0f;
        bool lightClustersEnabled = false;  // setLightClustersEnabled
        uint32_t clusterTile = 64, clusterSlices = 24;
        float clusterNear = 0.1f, clusterFar = 1000.0f;
        uint32_t clusterSceneLimit = 1024, clusterMax = 256;
        bool clusterAlerted = false;        // 클러스터 수 상한·생성 실패 알림을 한 번만
        bool rayQueryAlerted = false;       // 광선 판 생성 실패 알림을 한 번만
        ProbeGI* probeGI = nullptr;          // setProbeGI
        bool probeCut = false;               // 이번 보기 갱신이 끊긴 프레임(cutHistory, 프로브 재투영에 줌)
        ShaderResourceSet probeSet;          // 세트 1 프로브 판(probeViewSet)
        const detail::GfxObject* probeHandles[17]{};   // 프로브 판에 든 핸들(바뀌면 다시 만듦)
        bool probeAlerted = false;          // 프로브 판 생성 실패 알림을 한 번만
        RayShadowMask* rayShadowMask = nullptr;   // setRayShadowMask
        AmbientOcclusion* ambientOcclusion = nullptr;   // setAmbientOcclusion
        ShaderResourceSet screenSets[2][7];  // 세트 1 화면 공간 판[보통·프로브][효과 비트 − 1](screenSpaceViewSet)
        const detail::GfxObject* screenHandles[2][7][21]{};   // 판에 든 핸들(바뀌면 다시 만듦)
        bool screenAlerted = false;         // 화면 공간 판 생성 실패 알림을 한 번만
        ScreenSpaceReflection* screenSpaceReflection = nullptr;   // setScreenSpaceReflection
        ContactShadow* contactShadow = nullptr;   // setContactShadow
        bool contactAlerted = false;        // 접촉 채널 넷을 넘는 빛 알림을 한 번만
        ShaderResourceSet rayMaskSet;        // 세트 1 마스크 판(rayShadowMaskViewSet)
        const detail::GfxObject* rayMaskHandles[6]{};   // 마스크 판에 든 핸들(바뀌면 다시 만듦)
        ShaderResourceSet rayMaskClusterSet; // 세트 1 forward+ 마스크 판(rayShadowMaskClusterViewSet)
        const detail::GfxObject* rayMaskClusterHandles[7]{};
        ShaderResourceSet probeRayMaskSet;   // 세트 1 프로브 마스크 판(probeRayShadowMaskViewSet)
        UniformBuffer probeMaskParams;       // 프로브 마스크 판의 값(ProbeParams + 마스크 값, 두 노드의 CPU 사본을 이어 씀)
        const detail::GfxObject* probeRayMaskHandles[20]{};
        uint32_t rayMaskScene = 0;           // 마스크 판이 맡는 씬 번호(노드 빌더의 씬)
        bool rayMaskAlerted = false;        // 마스크 판 생성 실패 알림을 한 번만
        bool alerted = false;               // 생성 실패·특이 카메라 알림을 한 번만
        ViewSortMode sortMode = ViewSortMode::DISTANCE;
        ToneMapCurve toneMapCurve = ToneMapCurve::ACES;
    };

    /// 광선 기법의 맞은 점이 삼각형 기하(위치·인덱스)를 읽는 길(SceneAccelBuilder::setGeometryAccess, spec-09b RT3b). 셰이더 쪽은
    /// scene_geometry.glsl 의 yrSceneTriangle 하나이고, 길이 늘면 그 몸만 갈아 끼웁니다.
    enum class SceneGeometryAccess : uint8_t {
        /// 읽지 않음(기하 풀을 만들지 않음, 기본).
        NONE,
        /// 기하 풀: 빌더가 BLAS 를 만든 메시의 버퍼 한 벌(MeshByteLayout 배치)을 저장 버퍼 하나(geometryPool, 메시마다 16 바이트 정렬)에
        /// GPU 로 복사해 두고(ComputePass::copyMesh), 인스턴스 저장 버퍼 칸마다 표 칸(geometryTable, 32B — scene_geometry.glsl
        /// YrSceneGeometry)을 둡니다. 광선 기법에 쓰는 메시의 메모리가 두 배입니다. 메시 모음이 바뀐 씬 갱신에 풀을 새로 만들어 통째로 다시
        /// 복사합니다(핸들이 바뀜). 정점 간격·위치 오프셋이 4 의 배수가 아닌 메시는 그 칸을 무효로 둡니다.
        POOL,
        // 바인드리스가 들어오면 BINDLESS(메시 버퍼를 그대로 읽음)를 여기에 더합니다(사용자 2026-11-09 — 다시 볼 자리).
    };

    /// 씬 하나의 가속 구조 빌더(머리말 "광선", spec-09a RT2). 컴퓨트 노드이고(기록 콜백은 자기), 광선을 읽는 패스 노드의 선행으로
    /// 윗단이 겁니다. 빌드는 직렬 노드에서만 되므로 setParallel 을 켜지 않습니다. 복사·이동하지 않습니다. tick 스레드 전용.
    /// 빌더와 씬은 어느 것이 먼저 소멸해도 됩니다(씬이 먼저면 빌더는 씬 없음, TLAS 는 마지막 것 그대로).
    class SceneAccelBuilder final : public ComputeGraph, ComputeRecorder {
        friend class Scene3DBase;
    public:
        SceneAccelBuilder();
        /// 씬에서 떼어냅니다.
        ~SceneAccelBuilder() override;
        SceneAccelBuilder(const SceneAccelBuilder&) = delete;
        SceneAccelBuilder& operator=(const SceneAccelBuilder&) = delete;

        /// 모을 씬. 씬을 이 노드의 선행(키 0)에 겁니다. nullptr 이면 떼어냅니다(TLAS·BLAS 는 그대로 둠). 씬에 이미 다른 빌더가 있으면
        /// 알린 뒤 false(아무것도 안 바꿈). 다음 씬 갱신부터 모읍니다. 그래프 구조를 바꾸므로 그래프 실행 중에 부르지 않습니다.
        bool setScene(Scene3DBase* scene);
        Scene3DBase* getScene() const noexcept { return scene; }
        /// 마지막 씬 갱신이 모은 TLAS(셰이더 세트의 ACCELERATION_STRUCTURE 자리). 없으면 빈 핸들. 용량을 늘리면 핸들이 바뀝니다.
        const AccelerationStructure& topLevel() const noexcept { return tlas; }
        /// 들고 있는 BLAS 와 TLAS 결과 버퍼의 바이트 합(측정용, AccelerationStructure::memorySize). 기하 풀·표는 geometryMemorySize.
        uint64_t memorySize() const;

        /// 맞은 점의 기하 접근(SceneGeometryAccess). 다음 씬 갱신부터 따릅니다(NONE 이면 풀·표를 놓음). 기본 NONE.
        void setGeometryAccess(SceneGeometryAccess access);
        SceneGeometryAccess getGeometryAccess() const noexcept { return geometryAccess; }
        /// 기하 풀(POOL, 읽기 전용 저장 버퍼 — uint 단어 배열)과 표(인스턴스 저장 버퍼 칸 번호 자리, 32B 칸). 없으면 빈 핸들. 핸들이 바뀔 수
        /// 있어 쓸 때마다 다시 읽습니다. 풀은 빌더 노드의 실행이 채우므로 읽는 노드는 빌더의 뒤입니다.
        const StorageBuffer& geometryPool() const noexcept { return pool; }
        const StorageBuffer& geometryTable() const noexcept { return table; }
        /// 풀·표의 바이트 합(측정용).
        uint64_t geometryMemorySize() const noexcept { return poolBytes + tableBytes; }

    private:
        struct BottomKey {
            const detail::GfxObject* mesh;
            uint32_t first, count;
            bool operator==(const BottomKey& o) const noexcept { return mesh == o.mesh && first == o.first && count == o.count; }
        };
        struct BottomKeyHash {
            size_t operator()(const BottomKey& k) const noexcept;
        };
        struct Bottom {
            Mesh mesh;                     // 키의 메시를 쥠(주소가 다른 메시에 다시 쓰이지 않게)
            AccelerationStructure blas;    // 비었으면 만들지 못함(다시 시도하지 않음)
            bool used = false;
            bool deforming = false;        // 갱신 허용 BLAS(SceneGeometry::deforming) — 실행마다 refit
            uint32_t refits = 0;           // refit 횟수(SCENE_DEFORM_REBUILD_FRAMES 마다 처음부터)
        };
        /// 씬 갱신 끝(Scene3DBase::upload)에서 부름.
        void gather();
        void record(ComputePass& pass) override;

        /// 칸은 힙에(다시 배치돼도 instances 가 가리키는 blas·mesh 자리가 그대로).
        HashMap<BottomKey, UniquePtr<Bottom>, BottomKeyHash> bottoms;
        Array<AccelerationStructure> fresh;           // 다음 실행에서 빌드할 새 BLAS
        Array<Bottom*> deformingBottoms;              // 다음 실행에서 refit 할 BLAS(이번 갱신이 쓴 것, bottoms 칸)
        Array<AccelerationInstance> instances;        // 모으는 중(갱신 중에만)
        Array<const detail::GfxObject*> instanceBlas; // instances 의 BLAS(같은 자리)
        Array<AccelerationInstance> lastInstances;    // TLAS 에 준 것(bottomLevel 은 따라가지 않음)
        Array<const detail::GfxObject*> lastBlas;     // lastInstances 의 BLAS(TLAS 가 쥐고 있어 주소가 다시 쓰이지 않음)
        AccelerationStructure tlas;
        Scene3DBase* scene = nullptr;
        bool alerted = false;                               // 생성 실패 알림을 한 번만
        // ---- 기하 풀(SceneGeometryAccess::POOL, spec-09b RT3b) ----
        struct PoolMesh {
            Mesh mesh;
            MeshByteLayout layout;
            uint32_t offset;        // 풀 안 바이트 자리
            bool dirty = true;      // 다음 실행에서 복사
        };
        SceneGeometryAccess geometryAccess = SceneGeometryAccess::NONE;
        Array<PoolMesh> poolMeshes;                   // 풀에 든 메시(자리 순)
        Array<uint32_t> tableWords;                   // 표 칸(지난 것 — 같으면 올리지 않음)
        Array<uint32_t> instanceFirst;                // 모으는 중: instances 의 첫 인덱스(같은 자리)
        Array<const Mesh*> instanceMesh;              // 모으는 중: instances 의 메시(bottoms 칸의 것)
        StorageBuffer pool, table;
        uint64_t poolBytes = 0, tableBytes = 0;
        bool poolDirty = false;                             // 복사할 메시가 있음(PoolMesh::dirty)
        uint32_t restores = 0;                              // 지난 실행 때의 detail::deviceRestoreCount
        uint32_t refills = 0;                               // 지난 실행 때의 detail::lostRefillCount
        bool poolAlerted = false;
    };

    // ================================================================ 2D
    // 2D 씬·보기는 3D 와 타입이 따로이고(spec-06 축 8) 꼴은 같습니다: 머리말의 소속·값·출처·움직임 구분·시간·스레드·세트 3·보기·공급이
    // 그대로이고 차원에 따라 다른 것만 아래에 씁니다.
    //   출처    TransformTap<2>(기본) 또는 TransformRef<2, C>. 행렬은 2D 동차 cmat3.
    //   경계    SceneBounds2D(AABB2D 또는 원).
    //   세트    세트 3 칸은 SceneInstanceData2D, 세트 1 칸은 SceneViewData2D. 세트 번호는 3D 와 같습니다(SCENE_INSTANCE_SET·SCENE_VIEW_SET).
    //   투영    픽셀 단위. 카메라 공간의 (0, 0) 이 패스의 왼쪽 위, y 가 아래로 +, 1 단위가 패스의 논리 픽셀 하나입니다
    //           (projectionPixels). 그래서 패스 크기가 다르면 보이는 영역도 다릅니다. 카메라 Transform 의 위치가 화면 왼쪽 위입니다.
    //   컬링    보기 사각형은 카메라 공간 [0, 가장 넓은 너비] × [0, 가장 높은 높이] 를 카메라 전역 행렬로 감싼 Rect 입니다(모든 패스를 덮음).
    //           공급할 패스가 하나도 없으면 컬링하지 않습니다(보이는 것 없음).

    class Scene2DBase;
    template<class Source> class Scene2D;
    class View2D;
    class SceneLight2DBase;
    template<class Source> class SceneLight2D;
    class Lighting2D;

    namespace detail {
        /// 보기가 여유 띠(View2D::setHeightMargin)로 넓혀 그릴 종류로 표시합니다(SpritePipeline::gbuffer — spec-32 HLa). 전역, 풀지 않음.
        void markHeightMarginPass(ScenePass kind);
        bool isHeightMarginPass(ScenePass kind) noexcept;
        /// 여유 띠 노드 크기 size 에서 화면 원점까지의 픽셀(scene/yr_light2d.h 머리말 "G 버퍼"): round(size × margin / (1 + 2 × margin)).
        inline uint32_t heightMarginOffset(uint32_t size, float margin) {
            if (!(margin > 0.0f)) { return 0; }
            return uint32_t(double(size) * double(margin) / (1.0 + 2.0 * double(margin)) + 0.5);
        }
    }

    /// 2D 씬이 컬링에 쓰는 월드 경계의 종류.
    enum class SceneBounds2D : uint8_t {
        /// 지역 AABB2D 를 행렬로 감싼 AABB2D(bound(AABB2D, m)).
        AABB,
        /// 지역 원을 행렬로 감싼 원(bound(Circle, m)).
        CIRCLE,
    };

    /// 2D 세트 3 칸 하나(64B). 셰이더의 동적 UBO 블록과 std140 으로 같은 꼴입니다.
    struct alignas(16) SceneInstanceData2D {
        /// 지역 → 월드(출처가 당긴 부모의 전역 행렬, 2D 동차).
        cmat3 model;
        /// 항목의 사용자 값(RenderItem2D::setUserData).
        vec4 user;
    };
    static_assert(sizeof(SceneInstanceData2D) == 64, "SceneInstanceData2D 는 64B");

    /// 2D 세트 1 칸 하나(176B). 셰이더의 동적 UBO 블록과 std140 으로 같은 꼴입니다. 패스 조합(클립 규약·회전·크기)마다 하나.
    struct alignas(16) SceneViewData2D {
        /// 월드 → 카메라(카메라 전역 행렬의 역).
        cmat3 view;
        /// 카메라 → 클립 (x, y, w = 1). 그 조합의 규약·크기로 만든 픽셀 투영에 화면 회전을 곱한 것. 깊이는 셰이더가 정합니다
        /// (projectionPixels 의 규약은 1 = near).
        cmat3 proj;
        /// proj × view.
        cmat3 viewProj;
        /// 카메라의 월드 위치(x, y, 0, 1).
        vec4 cameraPosition;
        /// 패스의 논리(회전 전) 크기: (너비, 높이, 1/너비, 1/높이).
        vec4 targetSize;
    };
    static_assert(sizeof(SceneViewData2D) == 176, "SceneViewData2D 는 176B");

    /// 2D 광원 하나(64B, spec-32 HLa — scene/yr_light2d.h). 조명 셰이더의 빛 원소와 std140·std430 으로 같은 꼴입니다. 값은 월드 공간입니다.
    struct alignas(16) SceneLightData2D {
        /// 월드 자리 x·y, 높이, 범위(xy 거리).
        vec4 positionRange;
        /// 빛이 나아가는 방향(정규화, 3D — 방향광은 고도각으로 z < 0, 스폿은 xy 평면 z = 0)과 종류(LightType 의 값을 float 로).
        vec4 directionType;
        /// 선형 RGB 색과 세기.
        vec4 colorIntensity;
        /// 스폿의 cos(안쪽 각)·cos(바깥 각), 그림자를 드리우는가(1·0), 광원 크기(점·스폿 반지름 / 방향광 각반지름, HLb).
        vec4 spot;
    };
    static_assert(sizeof(SceneLightData2D) == 64, "SceneLightData2D 는 64B");

    /// 2D 광원의 출처와 무관한 부분(종류·값·등록 기록). 직접 만들지 않고 SceneLight2D<Source> 로 만듭니다. scene/yr_light2d.h 머리말 "광원".
    /// 복사·이동하지 않습니다. 소멸하면 등록된 모든 씬에서 빠집니다. tick 스레드 전용.
    class SceneLight2DBase {
        friend class Scene2DBase;
        template<class> friend class Scene2D;
    public:
        SceneLight2DBase(const SceneLight2DBase&) = delete;
        SceneLight2DBase& operator=(const SceneLight2DBase&) = delete;

        /// 종류(3D 와 같은 LightType). 열거형 밖이면 알린 뒤 false(그대로 둠). 기본 POINT.
        bool setType(LightType t);
        LightType getType() const noexcept { return type; }
        /// 선형 RGB 색. 성분이 음수이거나 유한하지 않으면 알린 뒤 false(그대로 둠). 기본 (1, 1, 1).
        bool setColor(const vec3& c);
        const vec3& getColor() const noexcept { return color; }
        /// 세기(색에 곱함, 광원 자리의 밝기). 음수이거나 유한하지 않으면 알린 뒤 false(그대로 둠). 기본 1.
        bool setIntensity(float i);
        float getIntensity() const noexcept { return intensity; }
        /// 범위(xy 거리, 점광·스폿). 0 이하이거나 유한하지 않으면 알린 뒤 false(그대로 둠). 기본 256.
        bool setRange(float r);
        float getRange() const noexcept { return range; }
        /// 높이(월드 단위, 점광·스폿). 유한하지 않으면 알린 뒤 false(그대로 둠). 기본 64.
        bool setHeight(float h);
        float getHeight() const noexcept { return height; }
        /// 스폿의 안쪽·바깥 반각(라디안, xy 평면). 0 ≤ inner ≤ outer < π 가 아니면 알린 뒤 false(그대로 둠). 기본 0·π/4.
        bool setSpotAngles(float inner, float outer);
        float getInnerAngle() const noexcept { return inner; }
        float getOuterAngle() const noexcept { return outer; }
        /// 방향광의 고도각(라디안, 바닥에서 잰 각). 0 < e ≤ π/2 가 아니면 알린 뒤 false(그대로 둠). 기본 π/4.
        bool setElevation(float e);
        float getElevation() const noexcept { return elevation; }
        /// 그림자를 드리우는가(spec-32 축 5, 그림자 단계 HLc~ 에서 읽음). 기본 켬.
        void setCastShadow(bool on) noexcept { castShadow = on; }
        /// 광원 크기(반그림자, spec-32 HLb): 점광·스폿은 구의 반지름(월드 단위), 방향광은 각반지름(라디안). 0 이면 점(또렷한 그림자).
        /// 음수이거나 유한하지 않으면 알린 뒤 false, 방향광 각반지름은 π/4 미만이어야 합니다(지금 종류로 봄). 기본 0.
        bool setSourceRadius(float r);
        float getSourceRadius() const noexcept { return sourceRadius; }
        bool getCastShadow() const noexcept { return castShadow; }

    protected:
        SceneLight2DBase() = default;
        ~SceneLight2DBase();
        /// 출처의 전역 행렬(씬 갱신이 광원마다 한 번 부름).
        virtual cmat3 globalTransform() const = 0;

    private:
        Array<Scene2DBase*> scenes;   // 등록된 씬(중복 없음)
        vec3 color{ 1.0f, 1.0f, 1.0f };
        float intensity = 1.0f;
        float range = 256.0f;
        float height = 64.0f;
        float inner = 0.0f;
        float outer = 0.785398163f;
        float elevation = 0.785398163f;
        float sourceRadius = 0.0f;
        LightType type = LightType::POINT;
        bool castShadow = true;
    };

    /// 2D 씬에 등록하는 광원 하나. Source 는 TransformTap<2> 또는 TransformRef<2, C>(씬과 같은 것).
    template<class Source = TransformTap<2>>
    class SceneLight2D final : public SceneLight2DBase {
        static_assert(detail::IsSceneSource<Source, 2>::value, "출처는 TransformTap<2> 또는 TransformRef<2, C> 입니다");
    public:
        SceneLight2D() = default;

        /// 자리·방향을 가져올 곳. 원하는 Transform 에 attachTo 로 붙입니다(없으면 원점에서 +X).
        Source source;

    private:
        cmat3 globalTransform() const override { return source.getGlobalTransform(); }
    };


    /// 2D 정렬 기준값을 재는 방식(기준점은 월드 경계의 중심).
    enum class ViewSortMode2D : uint8_t {
        /// 카메라 위치까지의 거리.
        DISTANCE,
        /// 지정 축과의 내적(setSortMode 의 axis). 기본 축 (0, -1) 은 y 가 작을수록(화면 위일수록) 큰 값이라,
        /// BACK_TO_FRONT 노드에서 화면 위의 것부터 그립니다(탑뷰 y 정렬).
        AXIS,
    };

    /// 2D 항목의 가위 사각(패스의 논리 — 회전 전 — 픽셀). 카메라와 무관하게 화면에 붙습니다(spec-31 OS3b).
    struct ScissorRect2D {
        int32_t x = 0;
        int32_t y = 0;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    /// 2D 렌더 항목의 출처와 무관한 부분. RenderItem3DBase 와 같고 경계만 2D 입니다. 직접 만들지 않고 RenderItem2D<Source> 로 만듭니다.
    class RenderItem2DBase {
        friend class Scene2DBase;
        template<class> friend class Scene2D;
    public:
        /// 등록 기록을 힙 없이 담는 칸 수. 넘으면 힙 배열로 옮깁니다.
        static constexpr uint32_t INLINE_REGISTRATIONS = 1;

        RenderItem2DBase(const RenderItem2DBase&) = delete;
        RenderItem2DBase& operator=(const RenderItem2DBase&) = delete;

        /// 지역 경계를 AABB2D 로 정합니다. 등록된 동안 종류가 바뀌거나(지금 원) 빈 AABB 면 알린 뒤 false(그대로 둠).
        bool setLocalAABB(const AABB2D& b);
        /// 지역 경계를 원으로 정합니다. 등록된 동안 종류가 바뀌면(지금 AABB) 알린 뒤 false(그대로 둠).
        bool setLocalCircle(const Circle& c);
        SceneBounds2D getLocalBoundsKind() const noexcept { return boundsKind; }
        /// 종류가 다르면 알린 뒤 빈 AABB·기본 원을 돌려줍니다.
        AABB2D getLocalAABB() const;
        Circle getLocalCircle() const;

        /// 움직임 구분을 정합니다. 등록된 동안에는 알린 뒤 false(그대로 둠).
        bool setMotion(SceneMotion m);
        SceneMotion getMotion() const noexcept { return motion; }

        /// 세트 3 칸의 사용자 값(SceneInstanceData2D::user). 반영 시점은 RenderItem3DBase::setUserData 와 같습니다.
        void setUserData(const vec4& v) noexcept { userData = v; }
        const vec4& getUserData() const noexcept { return userData; }

        /// 기하 칸. tick 스레드에서 바꿉니다(핸들 복사). 기본은 널 메시·개수 0.
        void setGeometry(const SceneGeometry& g) { geometry = g; }
        const SceneGeometry& getGeometry() const noexcept { return geometry; }
        /// 기본 머티리얼(종류 표의 빈 칸). nullptr 이면 빈 칸인 종류에서 그리지 않습니다. 기본 nullptr.
        /// 머티리얼은 항목이 가리키는 동안 살아 있어야 합니다(감지하지 않음). 아래 셋과 함께 tick 스레드에서 바꿉니다.
        void setMaterial(Material* m) noexcept { material = m; }
        Material* getMaterial() const noexcept { return material; }
        /// 종류 kind 만 다른 머티리얼로 그립니다(덮어쓰기). nullptr 이면 빈 칸(기본 머티리얼)으로 되돌립니다. 빈 종류는 알린 뒤 false.
        bool setPassMaterial(ScenePass kind, Material* m);
        /// kind 의 덮어쓰기. 없으면 nullptr(빈 종류는 알린 뒤 nullptr).
        Material* getPassMaterial(ScenePass kind) const;
        /// 종류 kind 에서 그리지 않습니다(명시 값, 덮어쓰기보다 먼저 봄). 빈 종류는 알린 뒤 false.
        bool setPassHidden(ScenePass kind, bool hidden);
        bool getPassHidden(ScenePass kind) const noexcept { return kind.isValid() && ((hiddenPasses >> kind.index()) & 1u) != 0; }
        /// 종류 kind 에서 그릴 머티리얼: 안 그림이면 nullptr, 덮어쓰기가 있으면 그것, 아니면 기본(빈 종류는 알린 뒤 nullptr).
        /// 기록 콜백에서 읽어도 됩니다.
        Material* passMaterial(ScenePass kind) const;
        /// 정렬 우선순위(작을수록 먼저, 기준값보다 먼저 비교). 기본 0. 2D 의 층 나누기에 씁니다.
        void setSortPriority(int16_t p) noexcept { sortPriority = p; }
        int16_t getSortPriority() const noexcept { return sortPriority; }
        /// 정렬 기준값에 더하는 보정. 기본 0.
        void setSortBias(float b) noexcept { sortBias = b; }
        float getSortBias() const noexcept { return sortBias; }
        /// 가위 사각(spec-31 OS3b): 이 항목은 사각 안만 그립니다. 패스의 논리 픽셀이고 화면 밖 부분은 잘립니다(화면 회전은 패스가 돌림).
        /// View2D::record 가 사각이 바뀔 때만 패스의 가위를 바꾸고, 월드 경계를 카메라 공간으로 감싼 사각이 이 사각과 겹치지 않으면
        /// 그리지 않습니다(넓이 0 이면 늘 그리지 않음). 기본은 없음(패스 전체). 언제든 바꿔도 되고 다음 기록부터 반영됩니다.
        void setScissorRect(int32_t x, int32_t y, uint32_t width, uint32_t height) noexcept { scissor = ScissorRect2D{ x, y, width, height }; scissorOn = true; }
        void clearScissorRect() noexcept { scissorOn = false; }
        bool hasScissorRect() const noexcept { return scissorOn; }
        /// 가위 사각(없으면 넓이 0 인 기본값).
        ScissorRect2D getScissorRect() const noexcept { return scissorOn ? scissor : ScissorRect2D(); }

    protected:
        /// 지역 경계는 빈 AABB, 구분은 DYNAMIC.
        RenderItem2DBase();
        ~RenderItem2DBase();

    private:
        struct Registration {
            Scene2DBase* scene;
            uint32_t index;        // 씬의 구획(대기 중이면 대기 목록) 안 번호
            bool pending;          // 아직 첫 당김 전(대기 목록에 있음)
        };
        void pushRegistration(const Registration& r);
        /// i 번 기록을 맨 끝 기록으로 메웁니다. 옮겨진 기록이 가리키는 씬의 역참조도 고칩니다.
        void dropRegistration(uint32_t i);

        float localBounds[4];   // AABB: min x·y, max x·y / 원: 중심 x·y, 반지름, 0
        vec4 userData{ 0, 0, 0, 0 };
        struct PassOverride {
            Material* material;
            uint8_t kind;
        };
        UniquePtr<PassOverride[]> overrides;   // 종류가 겹치지 않음(많아야 SCENE_PASS_MAX)
        Material* material = nullptr;
        SceneGeometry geometry;
        uint16_t hiddenPasses = 0;                   // 종류 번호 비트
        uint8_t overrideCount = 0;
        float sortBias = 0.0f;
        int16_t sortPriority = 0;
        Registration inlineRegistrations[INLINE_REGISTRATIONS];
        Registration* registrations = inlineRegistrations;
        uint16_t registrationCount = 0;
        uint16_t registrationCapacity = INLINE_REGISTRATIONS;
        ScissorRect2D scissor;
        bool scissorOn = false;
        SceneBounds2D boundsKind = SceneBounds2D::AABB;
        SceneMotion motion = SceneMotion::DYNAMIC;
    };

    /// 2D 씬에 등록하는 그릴 것 하나. Source 는 TransformTap<2> 또는 TransformRef<2, C>. 나머지는 RenderItem2DBase.
    template<class Source = TransformTap<2>>
    class RenderItem2D final : public RenderItem2DBase {
        static_assert(detail::IsSceneSource<Source, 2>::value, "출처는 TransformTap<2> 또는 TransformRef<2, C> 입니다");
    public:
        RenderItem2D() = default;

        /// 행렬을 가져올 곳. 원하는 Transform 에 attachTo 로 붙입니다(없으면 항등).
        Source source;
    };

    /// 2D 렌더 씬의 출처와 무관한 부분. Scene3DBase 와 같고 경계·칸만 2D 입니다. 직접 만들지 않고 Scene2D<Source> 로 만듭니다.
    class Scene2DBase : ExecGraph {
        friend class RenderItem2DBase;
        friend class View2D;
        friend class SceneLight2DBase;
        friend class Lighting2D;
    public:
        Scene2DBase(const Scene2DBase&) = delete;
        Scene2DBase& operator=(const Scene2DBase&) = delete;

        SceneBounds2D boundsKind() const noexcept { return boundsType; }

        /// 한 구획의 월드 경계(SoA, 읽기 전용). AABB 씬은 중심 cx·cy 와 반 크기 ex·ey, 원 씬은 중심과 반지름 r 이 있고
        /// 나머지는 nullptr 입니다. 배열은 cullAABBs2D·cullCircles 에 그대로 넘깁니다. 무효 조건은 Scene3DBase::bounds 와 같습니다.
        struct BoundsView {
            const float* cx;
            const float* cy;
            const float* ex;
            const float* ey;
            const float* r;
            RenderItem2DBase* const* items;
            uint32_t count;
        };
        BoundsView bounds(SceneMotion motion) const;

        /// 한 구획의 세트 3(칸 SceneInstanceData2D). 나머지는 Scene3DBase::instanceSet 과 같습니다.
        const ShaderResourceSet& instanceSet(SceneMotion motion) const { return blocks[static_cast<uint32_t>(motion)].set; }
        /// Scene3DBase::reserve 와 같습니다.
        void reserve(SceneMotion motion, uint32_t count);

    protected:
        explicit Scene2DBase(SceneBounds2D bounds);
        /// 남은 항목의 등록을 지웁니다(항목은 그대로 삶).
        ~Scene2DBase() override;

        /// Scene2D::add·remove 의 몸통.
        bool addItem(RenderItem2DBase* item);
        void removeItem(RenderItem2DBase* item);
        /// Scene2D::addLight·removeLight 의 몸통(spec-32 HLa). 광원은 다음 씬 갱신부터 보입니다.
        bool addLightItem(SceneLight2DBase* light);
        void removeLightItem(SceneLight2DBase* light);
        /// 광원 목록에서만 뺍니다(광원 쪽 기록은 부른 쪽이 고침).
        void dropLight(SceneLight2DBase* light);
        /// 소멸 때 남은 광원 쪽 기록에서 이 씬을 지웁니다.
        void forgetLights();
        /// 광원 대기 목록을 붙이고 자리·방향을 당겨 lightData 를 씁니다(씬 갱신 안, 몸통은 yr_light2d.cpp).
        void pullLights();

        /// 구분 하나의 구획. 번호 i 의 항목·역참조·경계·칸이 같은 자리에 있습니다.
        struct Block {
            Array<RenderItem2DBase*> items;
            Array<uint32_t> registrationSlot;    // items[i]->registrations 안 번호
            detail::AlignedFloatArray cx, cy, ex, ey, r;
            Array<SceneInstanceData2D> instances; // 마지막으로 쓴 칸(CPU 사본). SEMI 는 이것과 비교
            UniformBuffer buffer;
            ShaderResourceSet set;
            uint32_t capacity = 0;                      // buffer 의 칸 수(DYNAMIC·SEMI)
            uint32_t reserved = 0;
            bool stale = false;                         // STATIC: 다시 만들어야 함
            bool alerted = false;                       // 생성 실패 알림을 한 번만
            Array<uint32_t> dirtySlots;           // SEMI: 올릴 칸(중복 없음)
            Array<uint8_t> slotDirty;
        };
        /// 아직 첫 당김 전인 등록.
        struct Pending {
            Array<RenderItem2DBase*> items;
            Array<uint32_t> registrationSlot;
        };

        /// 구획(또는 대기 목록)의 i 번을 맨 끝 것으로 메웁니다. 옮겨진 항목의 기록 번호를 고칩니다.
        void removeAt(SceneMotion motion, bool pending, uint32_t i);
        /// 항목 기록이 옮겨졌을 때(dropRegistration) 이 씬 쪽 역참조를 고칩니다.
        void setRegistrationSlot(SceneMotion motion, bool pending, uint32_t i, uint32_t slot);
        /// 행렬 m 으로 i 번 경계와 칸 사본을 씁니다.
        void writeInstance(Block& b, uint32_t i, const RenderItem2DBase& item, const cmat3& m);
        /// SEMI 의 칸 i 를 올릴 목록에 넣습니다.
        static void markSlot(Block& b, uint32_t i);
        /// 구획마다 버퍼·세트를 만들거나 늘리고 바뀐 칸을 올립니다(씬 갱신 끝).
        void upload();

        Block blocks[SCENE_MOTION_COUNT];
        Pending pending;
        Array<View2D*> views;   // 이 씬을 보는 보기
        Array<SceneLight2DBase*> lights;          // 등록된 광원(spec-32 HLa)
        Array<SceneLight2DBase*> pendingLights;   // 아직 첫 당김 전
        Array<SceneLightData2D> lightData;        // lights 와 같은 자리, 씬 갱신이 씀
        uint32_t revision = 0;        // 구획을 바꿀 때마다(해제·씬 갱신) +1
        SceneBounds2D boundsType;
    };

    /// 2D 렌더 씬. 출처가 Source 인 항목만 받습니다. 출처 12가지(TransformTap<2>, TransformRef<2, C> 11가지)를 명시적으로 인스턴스화합니다.
    template<class Source = TransformTap<2>>
    class Scene2D final : public Scene2DBase {
        static_assert(detail::IsSceneSource<Source, 2>::value, "출처는 TransformTap<2> 또는 TransformRef<2, C> 입니다");
    public:
        explicit Scene2D(SceneBounds2D bounds = SceneBounds2D::AABB) : Scene2DBase(bounds) {}

        /// Scene3D::add 와 같습니다.
        bool add(RenderItem2D<Source>* item) { return addItem(item); }
        /// Scene3D::remove 와 같습니다.
        void remove(RenderItem2D<Source>* item) { removeItem(item); }
        /// 2D 광원을 등록합니다(scene/yr_light2d.h, spec-32 HLa). nullptr·이미 있음은 알린 뒤 false. 다음 씬 갱신부터 보입니다.
        bool addLight(SceneLight2D<Source>* light) { return addLightItem(light); }
        /// 광원을 뺍니다. 없으면 알린 뒤 아무것도 하지 않습니다.
        void removeLight(SceneLight2D<Source>* light) { removeLightItem(light); }

    private:
        /// 씬 갱신.
        void execute() override;
    };

    /// 그림자 아틀라스의 기록 콜백(머리말 "그림자"). 깊이 아틀라스 패스 노드 하나에 보기 여럿을 칸마다(setViewport) 그립니다.
    /// 실행 그래프 노드이고(ExecGraph 를 비공개로 이음) 노드의 key 자리 선행이 되어, 어느 쪽이 먼저 소멸해도 됩니다(ToneMapper 와 같은 꼴).
    /// 복사·이동하지 않습니다. tick 스레드 전용(record 는 기록 콜백).
    class ShadowAtlas final : ExecGraph, public PassRecorder {
    public:
        ShadowAtlas() = default;
        /// 노드의 기록 콜백이 이것이면 비우고, 살아 있는 보기의 노드 등록을 풉니다(그래프 연결은 ExecGraph 가 끊음).
        ~ShadowAtlas() override;
        ShadowAtlas(const ShadowAtlas&) = delete;
        ShadowAtlas& operator=(const ShadowAtlas&) = delete;

        /// 아틀라스 패스 노드. 노드의 기록 콜백을 이것으로 하고 key 자리 선행에 이것을 겁니다. passes[0..count) 는 보기들이 그 노드에
        /// 그릴 종류(예: LitPipeline::shadow(), 복사함). 있던 타깃은 먼저 풉니다(등록한 보기는 빠짐). nullptr·노드에 다른 기록 콜백이
        /// 있음·count 0 이거나 SCENE_PASS_MAX 초과·빈 종류는 알린 뒤 false(아무것도 안 바꿈).
        bool setTarget(PassGraph* node, int key, const ScenePass* passes, uint32_t count);
        /// setTarget 이 한 것과 등록한 보기를 모두 풉니다(노드가 살아 있고 아직 이것이 선행일 때만 노드를 만짐).
        void clearTarget();

        /// 보기를 칸(픽셀 x, y, 너비, 높이 — 패스의 논리 좌표, 0 행이 위)에 더합니다. 보기를 노드의 key 자리 선행으로 겁니다
        /// (view->addTarget(node, key, 종류, setRecorder = false)). 타깃이 없음·nullptr·이미 있음·크기 ≤ 0·유한하지 않음·addTarget 실패는
        /// 알린 뒤 false. 칸끼리 겹치는지는 보지 않습니다. 보기의 투영은 칸 비율로 윗단이 줍니다(setProjectionMatrix). 깊이만 그리는
        /// 보기라면 윗단이 view->setLightsEnabled(false) 로 빛 고르기를 끄면 됩니다(이것은 보기 설정을 바꾸지 않음).
        bool addView(View3D* view, int key, float x, float y, float width, float height);
        /// 보기를 뺍니다(view->removeTarget). 없으면 알린 뒤 아무것도 하지 않습니다.
        void removeView(View3D* view);
        uint32_t viewCount() const noexcept { return static_cast<uint32_t>(entries.size()); }

        /// 공급. 노드가 부릅니다. 살아 있는 보기마다 setViewport 뒤 그 보기의 record.
        void record(RenderPass& pass) override;

    private:
        struct Entry {
            View3D* view;
            int key;
            float x, y, width, height;
        };
        /// 먼저 소멸한 보기(노드의 key 자리에 더는 없음)를 목록에서 뺍니다.
        void execute() override;

        Array<Entry> entries;
        ScenePass passes[SCENE_PASS_MAX];
        uint32_t passCount = 0;
        PassGraph* node = nullptr;
        int key = 0;
    };

    /// 2D 보기. View3D 와 같고 투영·컬링·정렬 기준값만 2D 입니다(위 "2D"). 복사·이동하지 않습니다. tick 스레드 전용.
    class View2D final : ExecGraph, public PassRecorder {
        friend class Scene2DBase;
        friend class Lighting2D;
    public:
        /// 켜짐, 정렬 AXIS (0, -1).
        View2D();
        /// 보던 씬들에서 빠지고, 노드들의 기록 콜백이 이 보기면 비웁니다.
        ~View2D() override;
        View2D(const View2D&) = delete;
        View2D& operator=(const View2D&) = delete;

        /// 카메라. 원하는 Transform 에 attachTo 로 붙입니다(없으면 월드 원점이 화면 왼쪽 위). 뷰 행렬은 그 전역 행렬의 역입니다.
        TransformTap<2> camera;

        /// View3D::setEnabled 와 같습니다.
        void setEnabled(bool on);
        bool isEnabled() const noexcept { return enabled; }
        /// 정렬 기준값을 재는 방식. AXIS 의 axis 는 정규화해 씁니다(0 이거나 유한하지 않으면 알린 뒤 그대로 둠).
        void setSortMode(ViewSortMode2D mode, const vec2& axis = vec2(0, -1));
        ViewSortMode2D getSortMode() const noexcept { return sortMode; }

        /// View3D 의 같은 이름과 같습니다.
        bool addScene(Scene2DBase* scene);
        void removeScene(Scene2DBase* scene);
        uint32_t sceneCount() const noexcept { return static_cast<uint32_t>(links.size()); }
        Scene2DBase* scene(uint32_t i) const { return links[i].scene; }

        /// View3D 의 같은 이름과 같습니다.
        bool addTarget(PassGraph* node, int key, const ScenePass* passes, uint32_t count);
        bool addTarget(PresentGraph* node, int key, const ScenePass* passes, uint32_t count);
        void removeTarget(GfxGraph* node);
        void precede(ExecGraph* node, int key);
        void precede(GfxGraph* node, int key);
        void unprecede(ExecGraph* node, int key);
        void unprecede(GfxGraph* node, int key);

        /// View3D::visible 과 같습니다.
        struct VisibleList {
            const uint32_t* indices;
            const float* keys;
            uint32_t count;
        };
        VisibleList visible(uint32_t sceneIndex, SceneMotion motion) const;
        /// 마지막 보기 갱신 때의 컬링 사각형(월드). 공급할 패스가 없었으면 의미 없음.
        const Rect& cullingRect() const noexcept { return rect; }
        /// 마지막 보기 갱신 뒤의 기록(패스마다 더함)에서 가위 사각과 겹치지 않아 건너뛴 항목 수(spec-31 OS3b).
        uint32_t scissorCulledCount() const noexcept { return scissorCulled.load(std::memory_order_relaxed); }

        /// 높이 G 버퍼의 여유 띠(spec-32 축 8, scene/yr_light2d.h 머리말 "G 버퍼"): 여유 띠 종류(SpritePipeline::gbuffer)가 든 노드는
        /// 화면보다 사방 margin(화면 한 변에 대한 비율) 넓은 G 버퍼로 보고, 화면 원점을 detail::heightMarginOffset 만큼 안쪽에 두며
        /// 컬링 사각형도 그만큼 넓힙니다. 0 이상 유한해야 합니다(아니면 알린 뒤 false). 기본 0.125.
        bool setHeightMargin(float margin);
        float getHeightMargin() const noexcept { return heightMargin; }

        /// View3D::setFrameSet 과 같습니다.
        void setFrameSet(const ShaderResourceSet* s) noexcept { frameSet = s; }
        const ShaderResourceSet* getFrameSet() const noexcept { return frameSet; }

        /// 세트 1(칸 SceneViewData2D). View3D::viewSet 과 같습니다.
        const ShaderResourceSet& viewSet() const noexcept { return set; }
        /// View3D::viewSlot 과 같습니다.
        uint32_t viewSlot(const RenderPass& pass) const;

        /// 공급. View3D::record 와 같습니다.
        void record(RenderPass& pass) override;

    private:
        struct Link {
            Scene2DBase* scene;
            uint32_t revision;                               // 컬링했을 때 씬의 revision
            Array<uint32_t> indices[SCENE_MOTION_COUNT];
            Array<float> keys[SCENE_MOTION_COUNT];
            uint32_t count[SCENE_MOTION_COUNT];
            detail::ViewSortCache sorted[2];                 // FRONT_TO_BACK, BACK_TO_FRONT
            Array<uint32_t> visibleLights;                   // 씬 광원 번호(spec-32 HLa, 보기 갱신이 컬링)
        };
        struct Target {
            PassGraph* pass;
            PresentGraph* present;
            ScenePass passes[SCENE_PASS_MAX];
            uint32_t passCount;
            int key;                                         // 노드 쪽 선행 키
            const ExecGraph* graph;                          // pass 나 present(살았는지 hasSuccessor 로 봄)
            bool margin;                                     // 여유 띠 종류가 듦(setHeightMargin)
        };
        struct Combo {
            uint32_t width, height;
            ClipConvention clip;
            uint8_t rotation;
            bool margin;
        };
        /// 노드의 조합 칸(viewSlot 과 같되 여유 띠 여부까지 맞춤).
        uint32_t slotFor(const RenderPass& pass, bool margin) const;

        /// 보기 갱신.
        void execute() override;
        /// 씬이 소멸할 때(Scene2DBase 소멸자) 그 씬을 목록과 선행에서만 뺍니다(뒤 씬들의 키를 당김).
        void dropScene(Scene2DBase* scene);

        Array<Link> links;
        Array<Target> targets;
        Array<Combo> combos;
        Array<SceneViewData2D> slots;   // 칸 사본(combos 와 같은 자리)
        Array<detail::ViewSortCache::Entry> gathered;   // 정렬에 넘길 이번 보이는 항목(갱신 중에만)
        UniformBuffer buffer;
        ShaderResourceSet set;
        const ShaderResourceSet* frameSet = nullptr;
        Rect rect;
        vec2 sortAxis{ 0, -1 };
        uint32_t capacity = 0;
        std::atomic<uint32_t> scissorCulled{ 0 };   // record 는 여러 스레드에서 불릴 수 있음
        float heightMargin = 0.125f;
        bool enabled = true;
        bool alerted = false;               // 생성 실패·특이 카메라 알림을 한 번만
        ViewSortMode2D sortMode = ViewSortMode2D::AXIS;
    };
}

#endif // YR_SCENE_H_
