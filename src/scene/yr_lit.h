#ifndef YR_LIT_H_
#define YR_LIT_H_

// 빌트인 lit: 빛을 받는 PBR metallic-roughness 3D 패스 구성(평범한 forward)과 톤 매핑 패스입니다. 세트 규약(1 보기 / 2 머티리얼 / 3 물체)을
// 따르고 세트 0 은 쓰지 않습니다. 사용자 정의 패스와 같은 길(ScenePass·Material)을 탑니다. 셰이딩은 src/shaders/scene/lit_lighting.glsl 머리.
//
//   빛      셰이더가 세트 1 칸의 빛 블록(View3D 가 (보기, 씬)마다 고른 빛, yr_scene.h 머리 "빛")을 모두 돕니다. 환경광은 씬의 반구 두 색.
//   forward+ 저장 버퍼가 있는 백엔드(Graphics::supports(STORAGE_BUFFER))면 LitPipeline 이 forward+ 판 셰이더(lit_cluster.*,
//           YR_LIGHT_CLUSTERS)도 만들고, LitMaterial 이 불투명·반투명 종류에 클러스터 변형(Material::setLightClusterShaders)으로 넣습니다.
//           빛 클러스터를 켠 보기(View3D::setLightClustersEnabled)에서는 블록의 방향광 뒤 픽셀의 클러스터 목록을 돌고, 끈 보기·
//           저장 버퍼 없는 백엔드는 위 블록 경로 그대로입니다. 깊이 선행·그림자 종류는 변형이 없습니다(조각 셰이더 없음, 세트 1 보통 판).
//   출력    LitPipeline 을 만들 때 고릅니다(LitOutput, 윗단이 구성을 고름).
//             HDR         선형 HDR 을 그대로 냅니다. RGBA16_FLOAT 오프스크린에 그리고 ToneMapper 로 화면에 옮기는 기본 구성입니다.
//                         부동소수 타깃은 GLES·WebGL 에서 확장에 달려 Graphics::supportsFormat(RGBA16_FLOAT, COLOR_TARGET) 로 묻습니다.
//             TONEMAPPED  셰이더 끝에서 보기의 노출·곡선(View3D::setExposure·setToneMapCurve)으로 톤 매핑하고, 타깃 색 0 이 UNORM 이면
//                         sRGB 로 인코딩합니다(*_SRGB 타깃이면 하드웨어가 하므로 하지 않음 — Material::setSrgbFragmentShader). 화면에 바로 그림.
//   종류    LitPipeline 이 종류 셋을 등록합니다: 깊이 선행(앞→뒤), 불투명(앞→뒤), 반투명(뒤→앞). 노드에 이 순서로
//           addTarget(node, key, pipeline.passes(), LitPipeline::PASS_COUNT) 처럼 주고, 노드의 패스에는 깊이 타깃이 있어야 합니다(역 Z).
//           unlit 의 종류와는 따로라 두 빌트인을 한 노드에 그리면 두 목록을 이어 줍니다(조리법이 없는 종류에서는 그 머티리얼을 그리지 않음).
//   모드    LitMaterial 의 SOLID 는 깊이 선행(깊이만 씀, 조각 셰이더 없음, 색 쓰기 마스크 0)과 불투명(깊이 EQUAL, 쓰지 않음)에 그리고,
//           BLENDED 는 반투명(깊이 GREATER, 쓰지 않음, AlphaBlend::normal, 알파 = 기본색 알파)에만 그립니다.
//   정점    위치 float×3(location 0, 바이트 0) + 법선 float×3(1, 12) + uv float×2(2, 24) + 접선 float×4(3, 32, w = 종법선 부호), 간격 48.
//           LitPipeline 을 LitVertexFormat::QUANTIZED 로 만들면 양자화 판(spec-07b Q6-2, src/scene/lit_quantized.yrpipe): 위치 float×3(0, 0) +
//           법선 I16 정규화×4(1, 12, w 는 쓰지 않음) + uv U16 정규화×2(2, 20) + 접선 I16 정규화×4(3, 24), 간격 32. 셰이더는 같습니다(정규화
//           정수를 float 로 읽음). 한 LitPipeline 의 머티리얼은 모두 그 꼴이라, 두 꼴을 섞으려면 LitPipeline 을 둘 둡니다.
//           접선이 0 이면 법선 맵을 쓰지 않습니다. 감김은 엔진 규약(CLOCKWISE 앞면)이고 뒷면을 버립니다(LitMaterial::setDoubleSided 로 끔).
//           구운 메시(MeshAsset)의 꼴은 SceneGeometry::vertexLayout 에 주면 디버그에서 조리법과 대조합니다.
//   애셋    머티리얼 속성 표(MaterialAsset) → LitMaterial 변환기는 AssetLoader<LitMaterial>(yr_lit_asset.h)입니다.
//   텍스처  넷(LitTexture). 기본색·방출은 *_SRGB 포맷으로 만들면 하드웨어가 선형으로 읽습니다. 법선(접선 공간)·금속도·거칠기(G 거칠기,
//           B 금속도 — glTF)는 UNORM. 비면 흰색(법선은 평면 (0.5, 0.5, 1)). 샘플러 하나를 넷이 함께 씁니다(기본 LINEAR·REPEAT).
//           WebGPU 에서는 텍스처 배열이 원소마다 바인딩으로 풀립니다(셰이더 도구).
//   셰이더  src/shaders/scene/lit.vert·lit.frag·lit_tonemap.frag·lit_tonemap_srgb.frag, tonemap.*(굽기는 src/CMakeLists.txt 의 yr_scene_shaders).
//           조각: light_layout.glsl(공용 세트 1·3 + 빛 읽기 yrLightIncoming), lit_material.glsl(세트 2), lit_surface.glsl(입력 → YrSurface),
//           lit_lighting.glsl(조명), lit_main.glsl(main·출력), tonemap.glsl(곡선·인코딩), tonemap_main.glsl(톤 매핑 패스 main).
//   바꾸기  일부: 조명 조각만 바꾼 조각 셰이더를 윗단이 굽고(lit_main.glsl 머리) LitMaterial::create 에 줍니다. 값·텍스처·세트 2·종류는
//           빌트인 그대로라 같은 패스에서 빌트인과 섞입니다. 톤 매핑 곡선도 같은 꼴입니다(tonemap_main.glsl 머리, ToneMapper::create).
//           전체: 공용 선언(light_layout.glsl)만 쓰는 자기 셰이더 + 자기 Material(setPass)로 그리고, 깊이 선행 조리법은
//           LitPipeline::depthPrepassOptions 로 빌립니다. 조각 파일은 src/shaders/scene 이라 윗단 굽기의 포함 경로에 둡니다.
//   그림자  LitPipeline 은 그림자 종류(shadow(), passes() 밖)도 등록합니다. 아틀라스 노드에 ShadowAtlas::setTarget(node, key, &shadow, 1)
//           로 줍니다(yr_scene.h 머리말 "그림자"). SOLID 머티리얼은 그 종류에 깊이만(조각 셰이더 없음, 마스크 0, GREATER·씀) + 깊이
//           바이어스(setShadowBias, 기본 상수 -1·기울기 -1.5·clamp 0 — 역 Z 라 음수가 빛에서 멀어짐)로 그리고, BLENDED 는 그리지 않습니다.
//           받는 쪽은 lit_main.glsl 이 빛마다 yrShadow(light_layout.glsl)를 곱합니다. CSM 행렬은 csmSplits·csmCascade 로 셉니다.
//           ray query 판(LitShadowMode::RAY_QUERY, spec-09a RT2): 방향광은 TLAS 에 광선 하나(visibility_rayquery.glsl), 점·스폿은
//           그림자 맵 그대로. 빌트인 조각 셰이더로 만든 머티리얼의 불투명·반투명 조리법이 lit_rayquery.*(세트 1 광선 판,
//           Material::setRayQueryViewSet)이고, 보기는 그 씬의 SceneAccelBuilder TLAS 로 만든 광선 판 세트 1(View3D::rayQueryViewSet)로
//           그립니다(없으면 그 종류를 그리지 않음). 깊이 선행·그림자·G 버퍼 종류는 보통 판입니다. forward+ 변형은 없습니다.
//           마스크 판(LitShadowMode::RAY_MASK, spec-09d RTD): 모든 빛의 가시성을 광선 그림자 마스크(yr_ray_shadow_mask.h)에서 읽습니다
//           (조명 셰이더는 광선을 쏘지 않음, 빛의 광선 그림자 표시 SceneLightBase::setRayShadow 를 봄). 빌트인 조각 셰이더로 만든 머티리얼의
//           불투명·반투명 조리법이 lit_raymask.*(세트 1 마스크 판, Material::setRayShadowMaskViewSet)이고, 보기는 View3D::setRayShadowMask
//           로 준 노드의 판(View3D::rayShadowMaskViewSet)으로 그립니다(없으면 그 종류를 그리지 않음). 그림자 종류를 등록하지 않으므로
//           (shadow() 가 빈 값) 아틀라스 노드·CSM 이 필요 없습니다(spec-09d 축 5). 깊이 선행·G 버퍼 종류는 보통 판입니다.
//           forward+ 변형(spec-09d RTD-b)은 lit_raymask_cluster.*(세트 1 forward+ 마스크 판 View3D::rayShadowMaskClusterViewSet — 클러스터 빛의
//           빛 번호는 방향광 수 + 빛 배열 번호)이고, 간접광 PROBES 와 함께면 프로브 마스크 판 lit_probe_raymask.*(View3D::probeRayShadowMaskViewSet,
//           forward+ 변형 없음)입니다. deferred 는 조명 패스 "마스크 판"(아래)입니다.
//           HDR 출력만, RAY_QUERY 백엔드만(아니면 RAY_QUERY 판과 같이 조용히 false — 고르기는 윗단이 supports(RAY_QUERY)로). 반투명 면은
//           뒤 불투명 면의 마스크를 읽습니다(알려진 틀림, yr_ray_shadow_mask.h "읽는 계약").
//   간접광  LitPipeline 을 만들 때 고릅니다(LitIndirectMode, spec-09b Q7). AMBIENT 는 씬의 반구 환경광, PROBES 는 프로브 GI(yr_probe_gi.h)의
//           irradiance 입니다(확산 = 기본색 × E / π — lit_lighting.glsl yrLitAmbient). PROBES 판은 HDR 출력·SHADOW_MAP 또는 RAY_MASK 만 되고
//           (RAY_MASK 는 위 "그림자"의 프로브 마스크 판, spec-09d RTD-b — 깊이·법선 선행 하나를 마스크와 프로브가 나눠 읽음, 다른 꼴은
//           알린 뒤 false), 빌트인 조각 셰이더로 만든 머티리얼의 불투명·반투명 조리법이 lit_probe.*(세트 1 프로브 판,
//           Material::setProbeViewSet)이고 forward+ 변형은 없습니다. 보기는 View3D::setProbeGI 로 준 프로브 노드의 판(View3D::probeViewSet)으로
//           그리고, 판이 없으면 그 종류를 그리지 않습니다. 깊이 선행·그림자·G 버퍼 종류는 보통 판입니다(deferred 는 ProbeIndirectLighting).
//   화면 공간 LitPipeline 을 만들 때 고릅니다(BitFlags<LitScreenSpace>, spec-09c RT4d·RT4e). AMBIENT_OCCLUSION 은 SSAO(yr_ambient_occlusion.h)의
//           가림을 간접광(yrLitAmbient — 반구 환경광 또는 프로브 irradiance)에만 곱합니다(직접광·방출에는 곱하지 않음). REFLECTION 은 SSR
//           (yr_screen_reflection.h)의 반사를 F × (SSR rgb + (1 − a) × 대체)로 더합니다(F = 거칠기 넣은 Schlick, 대체 = 반사 방향의 반구 환경광·
//           프로브 irradiance / π, 둘을 함께면 대체에만 가림 — lit_main.glsl YR_SCREEN_SSR). CONTACT_SHADOW 는 접촉 그림자(yr_contact_shadow.h,
//           spec-09c RT4f)의 빛 채널을 그림자 맵 가시성에 곱합니다(빛의 채널은 빛 블록 spot.w 윗비트 — 채널 없는 빛은 1). HDR 출력·SHADOW_MAP 만
//           되고(TONEMAPPED·RAY_QUERY·RAY_MASK 는 판이 없어 알린 뒤 false, 다만 CONTACT_SHADOW 와 RAY_QUERY·RAY_MASK 는 조합 거절 — 조용히 false,
//           INVALID_ARGUMENT·CONTACT_RAY_SHADOW), 빌트인 조각 셰이더로 만든 머티리얼의 불투명·반투명 조리법이 켠 조합의 판(일곱 조합, AMBIENT 간접광:
//           lit_screen.*·lit_screen_ssr.*·lit_screen_ao_ssr.*·lit_screen*_contact.*, PROBES: lit_probe_screen*.* 같은 꼴 — 세트 1 화면 공간 판, PROBES 의 셋 다 켠 판은
//           세트 1 텍스처가 17 이라 GL·WebGPU 에 블롭이 없어 create 가 모듈 생성 실패로 false — 사용자 2026-11-20,
//           Material::setScreenSpaceViewSet)이고 forward+ 변형은 없습니다(빛 클러스터를 켠 보기도 블록 경로 — 프로브 판과 같음). 보기는
//           View3D::setAmbientOcclusion·setScreenSpaceReflection·setContactShadow 로 준 노드의 출력으로 만든 판(View3D::screenSpaceViewSet(켠 조합,
//           PROBES 인가))으로 그리고 판이 없으면 그 종류를 그리지 않습니다. 가림·반사·접촉은 gl_FragCoord 픽셀 그대로 읽으므로 주 패스와 노드 입력이
//           같은 크기여야 합니다(감지하지 않음). 반투명 면은 뒤 불투명 면의 가림·반사·접촉을 읽습니다(알려진 틀림, 마스크 판과 같음).
//           깊이 선행·그림자·G 버퍼 종류는 보통 판입니다(deferred 는 ScreenSpaceComposite — 가림·반사, 접촉은 아래 "접촉 판 deferred").
//   깊이·법선 선행 배치 입력(ProbeGIInput, ProbeNormalEncoding::OCTAHEDRAL)용 종류 depthNormalPrepass()(앞→뒤, passes() 밖)를 등록합니다.
//           SOLID 머티리얼은 그 종류에 lit.vert + lit_depth_normal.frag(색 타깃 0 에 정점 법선의 팔면체 RG, 깊이 GREATER·씀)를 받습니다.
//           노드의 패스는 색 0 이 RG16_FLOAT(GLES·WebGL 은 supportsFormat 으로 묻고, 안 되면 윗단이 RGBA16_FLOAT)·깊이 sampledAfter 이고,
//           주 패스는 그 깊이를 타깃 공유(shareFrom)로 빌려 LOAD 하고 깊이 선행 종류 없이 불투명·반투명만 그립니다(EQUAL 비교가 맞음 —
//           두 판의 정점 식이 같음).
//   깊이 선행 판(spec-09c RT4a): 깊이·법선 선행과 같은 자리(선행 노드 하나, 주 패스가 그 깊이를 shareFrom + LOAD)에 타깃 조합만큼 종류가
//           있습니다(passes() 밖, 앞→뒤): depthSurfacePrepass(색 0 RGBA16_FLOAT = 팔면체 법선 xy·거칠기·금속도 — 법선은 법선 맵을 적용한 것,
//           세트 2 를 읽음, lit_depth_surface.frag), depthNormalMotionPrepass(색 0 RG16_FLOAT 정점 법선 + 색 1 RG16_FLOAT 모션,
//           lit_depth_motion.frag), depthSurfaceMotionPrepass(색 0 RGBA16_FLOAT + 색 1 RG16_FLOAT, lit_depth_surface_motion.frag).
//           색 0 의 xy 는 모두 ProbeNormalEncoding::OCTAHEDRAL 이라 광선 마스크·프로브가 그대로 읽습니다(SSR 은 거칠기·금속도까지).
//           모션 판의 정점은 lit_motion.vert(lit.vert 와 같은 gl_Position 식 — 주 패스의 EQUAL 이 맞음)입니다. SOLID 머티리얼만 받고
//           BLENDED 는 없습니다(반투명은 모션을 쓰지 않음, spec-09c Q4).
//   모션 벡터 색 1(RG16_FLOAT, 표본 1)에 지난 픽셀 − 이번 픽셀(물리 픽셀, FragCoord 좌표)을 씁니다. 이번 위치는 view.viewProj(지터 든)에서
//           이번 지터를, 지난 위치는 SceneInstanceData::prevModel·view.prevViewProj(지난 지터 든)에서 지난 지터를 빼므로(SceneViewData::jitter)
//           정지 화면은 0 입니다. 식은 lit_motion.glsl. 지운 값(그린 것 없음)은 패스가 정합니다(보통 0 — 카메라 모션은 깊이에서 셈).
//           스키닝·정점 애니메이션은 그 정점 셰이더가 지난 위치를 내는 자리(location 5)만 있습니다.
//   G 버퍼  deferred(spec-06f) 용으로 LitPipeline 은 종류 둘을 더 등록합니다(passes() 밖): gbuffer()(앞→뒤)·forwardOnly()(앞→뒤).
//           빌트인 조각 셰이더로 만든 SOLID 머티리얼은 gbuffer 에 G 버퍼 쓰기(lit_gbuffer.frag, 깊이 선행 없이 GREATER·씀)를 받고,
//           조각 셰이더를 바꾼 SOLID(사용자 조명 모델)는 G 버퍼에 담을 수 없으므로 gbuffer 대신 forwardOnly 에 불투명 조리법(GREATER·씀,
//           forward+ 변형·sRGB 판 같음)을 받습니다. BLENDED 는 둘 다 없습니다(반투명 종류 그대로). 조리법이 없는 머티리얼은 그 종류에
//           그려지지 않으므로 G 버퍼 노드에는 gbuffer, 그 뒤 누적 타깃에 그리는 노드에는 forwardOnly·transparent 를 줍니다.
//           첨부(번호 = 셰이더 출력 location, 담기·풀기는 src/shaders/scene/gbuffer.glsl):
//             0  누적. HDR 판 RGBA16_FLOAT(G 버퍼 쓰기가 환경광 + 방출을 먼저 쓰고 조명 패스가 더함),
//                TONEMAPPED 판 RGBA8 sRGB(G 버퍼 쓰기는 건드리지 않음 — 조명 패스가 환경광·방출까지 톤 매핑해 씀).
//                forward 전용·반투명은 location 0 에 쓰는 셰이더 그대로 이것에 그립니다.
//             1  RGBA8_SRGB 기본색(선형으로 씀), A 가림(텍스처가 없어 1). HDR 사슬에서는 조명 뒤 톤 매핑 결과(아래 "사슬").
//             2  RGBA8_UNORM 월드 법선 팔면체 12+12비트(RGB), A 거칠기.
//             3  RGBA8_UNORM R 금속도 6비트 + 셰이딩 모델 2비트(지금 0), GBA 방출(TONEMAPPED 판, 상한 8 의 sqrt 인코딩 — HDR 판은 0).
//             깊이는 노드의 것(역 Z). 셰이딩 모델은 자리만 있고 조명 패스는 0 만 압니다.
//             모션 판 gbufferMotion(spec-09c RT4a, HDR 만): 첨부 3 이 RGBA16_FLOAT 이고 R 은 위와 같은 값(조명 패스가 그대로 읽음),
//             G·B 는 모션 벡터(머리말 "모션 벡터"), A 는 0 입니다. 패스는 gbufferMotionPassOptions, 정점은 lit_motion.vert, 조각은
//             lit_gbuffer_motion.frag. 색 타깃 상한(4)이라 첨부를 더하지 않고 HDR 판에서 비어 있던 첨부 3 GBA 를 씁니다(방출을 첨부 3 에 담는
//             판과는 겹치므로 그때 다시 정함).
//   조명 패스 DeferredLighting: G 버퍼를 사슬 서브패스의 입력으로 읽어 빛을 더하는 전체 화면 패스(spec-06f S7c). 사슬 꼴:
//             첨부 0~3 = 위 "G 버퍼", 깊이 하나. 서브패스 G 버퍼(색 0x0F — TONEMAPPED 는 0x0E, 깊이 READ_WRITE, 보기가 gbuffer 종류를
//             addTarget(SubpassGraph*)) → 조명(색 0x01, 입력 0x0E, 깊이 INPUT, DeferredLighting::setTarget). 셰이더는 G 버퍼를 풀어
//             forward 와 같은 YrSurface 를 만들고(월드 위치는 깊이와 보기의 viewProj 역) 같은 빛 돌기·조명 조각을 씁니다(빛은 보기의
//             sceneIndex 번째 씬, 그 보기가 빛 클러스터를 켜고 칸이 있으면 forward+ 판). HDR 판은 빛만 누적에 더하고(블렌드 ONE·ONE),
//             TONEMAPPED 판은 환경광 × 가림 + 방출까지 더해 톤 매핑해 누적에 씁니다(UNORM 누적이면 sRGB 인코딩). 깊이가 0(먼 면,
//             그린 것 없음)인 픽셀은 건드리지 않습니다. 셰이더: deferred_lighting.vert·deferred_lighting*.frag(본문 deferred_lighting_main.glsl).
//   프로브 가산 ProbeIndirectLighting(spec-09b Q7): deferred 에서 환경광 자리를 프로브 irradiance 로 바꾸는 전체 화면 패스. 프로브 노드가 같은 프레임의
//             G 버퍼를 읽어야 하므로 사슬을 둘로 나눕니다(사용자 2026-11-09): G 버퍼·조명 사슬(누적·기본색·법선·깊이를 sampledAfter·STORE)
//             → ProbeGI → 이 패스(보통 패스, 같은 크기의 HDR 색 타깃 하나) → 톤 매핑. 이 패스는 사슬 텍스처를 픽셀 그대로 읽어 누적 +
//             (프로브 확산 − G 버퍼 쓰기가 넣은 반구 환경광) × 기본색 을 새 타깃에 씁니다(HDR 판만). 세트 1 은 보기의 프로브 판
//             (View3D::probeViewSet — 보기에 setProbeGI)이고 없으면 그리지 않습니다. 셰이더 deferred_probe.frag(정점 deferred_lighting.vert).
//             조명 셰이더 변형(클러스터 등)과 무관하게 하나이고, 사용자 deferred 조명 셰이더와도 씁니다. 깊이를 보통 텍스처로 읽으므로
//             (texelFetch 만) 셰이더가 `#pragma yr_depth_load` 로 그 배열을 표시합니다 — WebGPU 는 그 자리를 unfilterable-float 로 묶음.
//   화면 공간 합성 ScreenSpaceComposite(spec-09c RT4d·RT4e): deferred 에서 화면 공간 효과(SSAO·SSR)를 누적에 합치는 전체 화면 패스. 사슬을 프로브
//             가산과 같이 나눕니다: G 버퍼·조명 사슬(누적·기본색·법선·깊이 — 효과 입력이면 모션도, SSR 이면 첨부 3(금속도)도 — sampledAfter·STORE)
//             → AmbientOcclusion·(피라미드 →) ScreenSpaceReflection → 이 패스(보통 패스, 같은 크기의 HDR 색 타깃 하나) → 톤 매핑. 사슬 텍스처와
//             가림·반사를 픽셀 그대로 읽어 AMBIENT 판은 누적 − (1 − 가림) × 반구 환경광 × 기본색, PROBES 판은 누적 + (가림 × 프로브 확산 − 반구
//             환경광) × 기본색 을 새 타깃에 쓰고(가림 없는 판은 가림 = 1, PROBES 판은 ProbeIndirectLighting 자리를 대신함 — 둘을 함께 두지 않음),
//             REFLECTION 이면 forward 와 같은 반사 항을 더합니다. HDR 판만. 세트 1 은 AMBIENT 면 보기의 보통 판, PROBES 면 프로브 판(없으면 그리지
//             않음). 셰이더 deferred_screen*.frag(본문 deferred_screen_main.glsl, 정점 deferred_lighting.vert). 깊이를 보통 텍스처로 읽는 것은
//             프로브 가산과 같습니다.
//   마스크 판 deferred 의 LitShadowMode::RAY_MASK(spec-09d RTD-b, 사용자 2026-11-13 "사슬 나눔"): 마스크가 G 버퍼의 깊이·법선을 읽어야 하므로
//             사슬 대신 보통 패스들로 나눕니다:
//               G 버퍼 패스(gbufferPassOptions — 첨부 넷·깊이 STORE·sampledAfter, 보기가 gbuffer 종류) → RayShadowMask(입력 = 깊이 + 첨부 2,
//               ProbeNormalEncoding::GBUFFER) → 조명 패스(색 0 = G 버퍼 패스 첨부 0 을 shareFrom 하고 LOAD, 깊이 없음,
//               DeferredLighting::setTarget(PassGraph*)·setSources(첨부 1·2·3·깊이)) → forward 전용·반투명 패스(색 0·깊이 shareFrom + LOAD,
//               보기가 {forwardOnly, transparent}) → 톤 매핑(누적 텍스처).
//             조명 셰이더는 deferred_lighting_raymask.frag(forward+ 판 _cluster)이고 G 버퍼 텍스처를 픽셀 그대로 읽어 빛만 누적에 더합니다
//             (블렌드 ONE·ONE, HDR 판만). 세트 1 은 보기의 마스크 판(빛 클러스터를 켠 칸이면 forward+ 마스크 판). PROBES 와 함께면 조명
//             패스 뒤 ProbeIndirectLighting(원본 = G 버퍼 패스 텍스처)을 그대로 씁니다. 노드 순서는 윗단이 선행으로 잇습니다.
//   접촉 판 deferred 의 LitScreenSpace::CONTACT_SHADOW(spec-09c RT4f Q10 (가)): 접촉 그림자 노드가 조명 전에 G 버퍼 깊이·법선을 읽어야 하므로
//             마스크 판과 같이 사슬을 보통 패스들로 나눕니다: G 버퍼 패스 → ContactShadow(입력 = 깊이 + 첨부 2, ProbeNormalEncoding::GBUFFER) →
//             조명 패스(DeferredLighting::setTarget(PassGraph*)·setSources, 마스크 판과 같은 타깃 꼴) → (AO·SSR 이면 ScreenSpaceComposite) → 톤 매핑.
//             조명 셰이더는 deferred_lighting_contact.frag 하나(HDR 판만, forward+ 판 없음 — 빛 클러스터를 켠 보기도 블록 빛만)이고 세트 1 은 보기의
//             접촉 화면 공간 판(View3D::screenSpaceViewSet(CONTACT_SHADOW, false)), 없으면 그리지 않습니다. 프로브·AO·SSR 은 조명 패스가 아니라
//             합성이 맡으므로 조명 판은 PROBES 와 상관없이 이것 하나입니다.
//   사슬    LitPipeline::gbufferChainOptions(width, height) 가 위 첨부로 빌트인 deferred 사슬 옵션을 채웁니다(spec-06f S7d). 서브패스:
//             GBUFFER_SUBPASS(0)   G 버퍼. 보기가 addTarget(노드, 키, &gbuffer(), 1).
//             LIGHTING_SUBPASS(1)  조명. DeferredLighting::setTarget.
//             FORWARD_SUBPASS(2)   forward 전용 + 반투명(색 0x01, 깊이 READ_WRITE — G 버퍼 깊이로 가림). 보기가 종류 {forwardOnly(), transparent()}
//                                  를 이 순서로 addTarget(불투명 앞→뒤 다음 반투명 뒤→앞). 반투명 조리법은 깊이를 쓰지 않습니다.
//             TONEMAP_SUBPASS(3)   HDR 판만. ToneMapper::setTarget(SubpassGraph*) 가 누적(입력 0)을 톤 매핑해 G 버퍼가 끝난 첨부 1
//                                  (RGBA8_SRGB)에 씁니다(색 0x02, 입력 0x01). 사슬 결과는 첨부 1(store·sampledAfter)이고 누적은 사슬 안에서만.
//           TONEMAPPED 판은 서브패스 셋이고 결과는 첨부 0(store·sampledAfter, 이미 톤 매핑됨). 반투명은 톤 매핑된 공간에서 섞입니다(forward
//           TONEMAPPED 와 같음). 나머지 첨부·깊이는 DISCARD(엮인 백엔드에서 타일 메모리일 수 있음)이고 load 는 모두 CLEAR(색 0, 깊이 0 — 역 Z).
//           깊이는 D32_FLOAT. 돌려받은 값을 윗단이 더 고쳐(load·store·표시) createRenderPassChain 에 줍니다. 노드 순서는 서브패스 번호대로
//           윗단이 선행으로 잇습니다(SubpassGraph 의 규칙).
//   수명    LitPipeline 은 머티리얼을 만드는 동안만 있으면 됩니다(머티리얼이 셰이더·텍스처·샘플러 핸들을 쥠). 종류 번호는 전역이고 풀리지
//           않으므로(ScenePass), LitPipeline 을 여럿 만들면 종류도 그만큼 등록됩니다.
//   스레드  전부 tick 스레드에서(ToneMapper::record 는 기록 콜백).
//
// 톤 매핑 패스(ToneMapper): HDR 텍스처(setSource)를 노출·곡선(setExposure·setCurve)으로 0~1 로 옮겨 타깃 노드(setTarget)의 패스에 전체 화면
//   삼각형으로 그립니다. 타깃 색 0 이 UNORM 이면 sRGB 로 인코딩하고 *_SRGB 면 하지 않습니다(파이프라인 변형 둘, 배치로 고름).
//   사슬 판: 타깃이 사슬 서브패스 노드(setTarget(SubpassGraph*))이면 원본은 텍스처 대신 그 서브패스의 입력 첨부 0 이고(setSource 를
//   보지 않음) 결과는 첨부 1 에 씁니다(서브패스 색 0x02·입력 0x01, 깊이 없음 — LitPipeline 머리말 "사슬"의 TONEMAP_SUBPASS). 인코딩은
//   첨부 1 의 포맷으로 고릅니다. 빌트인 셰이더는 tonemap_input*.frag(tonemap_main.glsl 에 YR_TONEMAP_INPUT)이고, 윗단 셰이더 짝
//   (create)은 타깃 꼴에 맞게 굽습니다(사슬이면 YR_TONEMAP_INPUT).
//   원본과 타깃은 같은 크기여야 1:1 입니다(NEAREST 로 읽음). 타깃의 클립 규약(행 순서)과 화면 회전은 record 가 패스에서 읽어 맞춥니다.
//   실행 그래프 노드이고 setTarget 이 타깃 노드의 key 자리 선행에 겁니다. 그 실행(tick)이 타깃 배치의 파이프라인을 준비하고(화면 노드는
//   스왑체인 전 건너뜀) record 는 찾기만 합니다. 원본 텍스처를 쓰는 HDR 패스 노드는 윗단이 타깃 노드의 선행으로 둡니다(읽기 순서).
//   수명은 View3D 와 같습니다(어느 쪽이 먼저 소멸해도 됨, 노드를 만지기 전에 hasSuccessor 로 봄). 원본 텍스처는 핸들을 쥡니다.

#include "yr_material.h"
#include "yr_scene.h"
#include "../core/yr_bitflags.h"
#include "../core/yr_exec_graph.h"
#include "../core/yr_gfx_pass.h"
#include "../math/yr_math.h"

#include <cstdint>
#include "../core/yr_array.h"

namespace yr {

    template<class T> struct AssetLoader;
    class LitMaterial;

    /// LitPipeline 의 출력 꼴(머리말 "출력").
    enum class LitOutput : uint8_t {
        HDR,
        TONEMAPPED,
    };

    /// LitPipeline 의 방향광 그림자 꼴(머리말 "그림자", spec-09a Q7).
    enum class LitShadowMode : uint8_t {
        /// 그림자 맵(아틀라스, yrShadow).
        SHADOW_MAP,
        /// 방향광은 TLAS 에 광선 하나(ray query), 점·스폿은 그림자 맵. HDR 출력만, Graphics::supports(RAY_QUERY) 인 백엔드만.
        RAY_QUERY,
        /// 모든 빛을 광선 그림자 마스크에서 읽음(머리말 "그림자", spec-09d RTD). 그림자 종류 없음. HDR 출력만, RAY_QUERY 백엔드만.
        RAY_MASK,
    };

    /// LitPipeline 의 간접광 꼴(머리말 "간접광", spec-09b Q7).
    enum class LitIndirectMode : uint8_t {
        /// 씬의 반구 환경광(Scene3DBase::setAmbient).
        AMBIENT,
        /// 프로브 GI(yr_probe_gi.h). HDR 출력·SHADOW_MAP 만.
        PROBES,
    };

    /// LitPipeline 의 화면 공간 효과(머리말 "화면 공간", spec-09c RT4d). LitPipeline::create 의 screenSpace 로 고릅니다.
    enum class LitScreenSpace : uint32_t {
        /// SSAO 가림을 간접광에 곱함(세트 1 AO 판). HDR 출력·SHADOW_MAP 만.
        AMBIENT_OCCLUSION = 1,
        /// SSR 반사를 더함(세트 1 SSR 판, spec-09c RT4e). HDR 출력·SHADOW_MAP 만. AMBIENT_OCCLUSION 과 함께 켤 수 있음(AO+SSR 판).
        REFLECTION = 2,
        /// 접촉 그림자의 빛 채널을 그림자 맵 가시성에 곱함(세트 1 접촉 판, spec-09c RT4f). HDR 출력·SHADOW_MAP 만(RAY_QUERY·RAY_MASK 와는 조합 거절 —
        /// GfxReason::CONTACT_RAY_SHADOW). 위 둘과 함께 켤 수 있음(일곱 조합).
        CONTACT_SHADOW = 4,
    };

    /// LitPipeline 이 켠 것만 등록하는 덧 종류(spec-09c RT4a, 머리말 "깊이 선행 판"·"G 버퍼"). LitPipeline::create 의 extraKinds 로 고르고,
    /// 켜지 않은 종류의 접근자는 빈 ScenePass 이며 머티리얼은 그 종류에 조리법을 두지 않습니다(패스 종류 전역 상한 SCENE_PASS_MAX 를 아낌).
    enum class LitExtraKind : uint32_t {
        /// depthSurfacePrepass.
        SURFACE_PREPASS = 1,
        /// depthNormalMotionPrepass.
        NORMAL_MOTION_PREPASS = 2,
        /// depthSurfaceMotionPrepass.
        SURFACE_MOTION_PREPASS = 4,
        /// gbufferMotion(HDR 출력만).
        GBUFFER_MOTION = 8,
    };

    /// LitPipeline 의 정점 꼴(머리말 "정점", spec-07b Q6-2).
    enum class LitVertexFormat : uint8_t {
        /// float 48 바이트(src/scene/lit.yrpipe).
        FLOAT,
        /// 법선·접선 I16 정규화, uv U16 정규화, 위치 float — 32 바이트(src/scene/lit_quantized.yrpipe).
        QUANTIZED,
    };

    /// LitMaterial 이 그리는 종류(머리말 "모드").
    enum class LitMode : uint8_t {
        /// 깊이 선행 + 불투명.
        SOLID,
        /// 반투명.
        BLENDED,
    };

    /// LitMaterial 의 텍스처 자리(머리말 "텍스처"). 셰이더의 materialTextures 번호와 같습니다.
    enum class LitTexture : uint8_t {
        BASE_COLOR,
        NORMAL,
        METALLIC_ROUGHNESS,
        EMISSIVE,
    };
    /// 텍스처 자리 수.
    constexpr uint32_t LIT_TEXTURE_COUNT = 4;
    /// 정점 셰이더 스키닝(spec-58 AN4)의 관절 행렬 텍스처 너비(R32_FLOAT 텍셀 — 관절 하나 = 3×4 행 우선 float 열둘이 한 행).
    /// 높이는 관절 수이고, 셰이더는 관절 번호를 높이 - 1 로 자릅니다(lit_material.glsl materialJoints).
    constexpr uint32_t LIT_JOINT_TEXTURE_WIDTH = 12;
    /// 스킨 판의 정점 간격: FLOAT 판 48 바이트 + JOINTS0 U16x4(@48) + WEIGHTS0 정규화 U16x4(@56) — 컴퓨트 스키닝 원본(SKIN_SOURCE_STRIDE)과 같음.
    constexpr uint32_t LIT_SKIN_VERTEX_STRIDE = 64;

    /// 빌트인 lit 의 종류 셋과 셰이더 모듈, 빈 자리에 쓰는 1×1 텍스처(흰색·평면 법선)와 기본 샘플러.
    class LitPipeline {
    public:
        static constexpr uint32_t PASS_COUNT = 3;

        LitPipeline() = default;
        ~LitPipeline() = default;
        LitPipeline(const LitPipeline&) = delete;
        LitPipeline& operator=(const LitPipeline&) = delete;

        /// 종류 셋을 등록하고(처음 한 번) output 의 셰이더 모듈·텍스처·샘플러를 만듭니다. 이미 만들었으면 아무것도 하지 않고 true
        /// (출력 꼴은 처음 만든 것 그대로, 다르면 알린 뒤 false). 실패하면 만든 것을 버리고 false 이고 다시 부를 수 있습니다(종류는 다시
        /// 등록하지 않음). 디바이스가 없거나 잃었으면(DEVICE_LOST) 조용히, 그 밖에는 디버그에서 알립니다. 출력이 열거형 밖이면 알린 뒤 false.
        /// shadowMode 가 RAY_QUERY 이면 불투명·반투명 조각·정점 셰이더가 ray query 판(lit_rayquery.*, 세트 1 광선 판)이고 forward+ 판을
        /// 만들지 않습니다. HDR 출력이 아니면 알린 뒤 false, 셰이더를 만들지 못하면(RAY_QUERY 없는 백엔드 — Graphics::lastReason) false.
        /// RAY_MASK 도 같은 규칙이고 셰이더는 마스크 판(lit_raymask.*)이며 그림자 종류를 등록하지 않습니다(shadow() 가 빈 값).
        /// 이미 만든 것과 그림자 꼴이 다르면 알린 뒤 false. vertexFormat 은 이 파이프라인의 모든 조리법(depthPrepassOptions 와 머티리얼)의
        /// 정점 꼴입니다(머리말 "정점"). 열거형 밖이거나 이미 만든 것과 다르면 알린 뒤 false.
        /// indirect 는 간접광 꼴(머리말 "간접광")이고 이미 만든 것과 다르면 알린 뒤 false 입니다.
        /// extraKinds 는 켠 것만 등록하는 덧 종류(LitExtraKind, 기본 없음)이고 이미 만든 것과 다르거나 TONEMAPPED 에 GBUFFER_MOTION 이면 알린 뒤 false.
        /// screenSpace 는 화면 공간 효과(머리말 "화면 공간", 기본 없음)이고 이미 만든 것과 다르거나 HDR·SHADOW_MAP 밖이면 알린 뒤 false.
        /// 빌드 옵션 YERM_LIGHT3D_ADVANCED(코드 정의 YR_LIGHT3D_ADVANCED, 기본 ON)를 끈 판은 SHADOW_MAP·AMBIENT 에 덧 종류·화면 공간 효과가 없는
        /// 꼴만 만듭니다(그 밖은 경고 로그 뒤 false, UNSUPPORTED·NOT_BUILT). ProbeIndirectLighting·ScreenSpaceComposite 를 부르는 코드는 링크되지 않습니다.
        bool create(LitOutput output = LitOutput::HDR, LitShadowMode shadowMode = LitShadowMode::SHADOW_MAP,
                    LitVertexFormat vertexFormat = LitVertexFormat::FLOAT, LitIndirectMode indirect = LitIndirectMode::AMBIENT,
                    BitFlags<LitExtraKind> extraKinds = {}, BitFlags<LitScreenSpace> screenSpace = {});
        bool isCreated() const noexcept { return static_cast<bool>(white); }
        /// 만든 것(셰이더 모듈·텍스처·샘플러)과 꼴(출력·그림자·정점·간접광·덧 종류·화면 공간)을 버려 만들기 전으로 돌립니다(isCreated() 거짓).
        /// 등록한 종류 번호는 남기고(전역이라 풀리지 않음 — ScenePass), 다음 create 가 다른 꼴이어도 그것을 다시 씁니다. 그래서 꼴을 바꿔 가며
        /// 다시 만들어도 종류는 꼴들이 쓰는 것의 합(바탕 6 + 덧 넷 + 그림자 하나)을 넘지 않습니다(spec-27 — 라이팅 실험장의 길 바꾸기).
        /// 이미 만든 머티리얼은 자기 핸들을 쥐어 그대로 그려지고, 새 꼴로 그리려면 LitMaterial::create 를 다시 부릅니다. 보기의 addTarget 에 준
        /// 종류는 그대로 유효합니다(덧·그림자 종류는 그 꼴을 다시 켤 때 같은 번호). 만들기 전이면 아무것도 하지 않습니다.
        void reset();
        LitOutput getOutput() const noexcept { return output; }
        LitShadowMode getShadowMode() const noexcept { return shadowMode; }
        LitVertexFormat getVertexFormat() const noexcept { return vertexFormat; }
        LitIndirectMode getIndirectMode() const noexcept { return indirect; }
        BitFlags<LitExtraKind> getExtraKinds() const noexcept { return extra; }
        BitFlags<LitScreenSpace> getScreenSpace() const noexcept { return screen; }

        ScenePass depthPrepass() const noexcept { return kinds[0]; }
        ScenePass opaque() const noexcept { return kinds[1]; }
        ScenePass transparent() const noexcept { return kinds[2]; }
        /// 깊이 선행·불투명·반투명 순서의 PASS_COUNT 개(addTarget 에 그대로).
        const ScenePass* passes() const noexcept { return kinds; }
        /// 그림자 종류(앞→뒤). passes() 에 들지 않고 아틀라스 노드에 따로 줍니다(머리말 "그림자"). RAY_MASK 판은 빈 값.
        ScenePass shadow() const noexcept { return shadowKind; }
        /// G 버퍼 쓰기 종류(앞→뒤, 머리말 "G 버퍼"). passes() 에 들지 않습니다.
        ScenePass gbuffer() const noexcept { return gbufferKind; }
        /// deferred 에서 G 버퍼에 담지 못하는 불투명(조각 셰이더를 바꾼 SOLID)을 누적 타깃에 그리는 종류(앞→뒤). passes() 에 들지 않습니다.
        ScenePass forwardOnly() const noexcept { return forwardOnlyKind; }
        /// 깊이·법선 선행 종류(앞→뒤, 머리말 "깊이·법선 선행"). passes() 에 들지 않습니다.
        ScenePass depthNormalPrepass() const noexcept { return depthNormalKind; }
        /// 깊이 선행의 표면·모션 판(앞→뒤, 머리말 "깊이 선행 판", spec-09c RT4a). passes() 에 들지 않습니다. 한 선행 노드에 타깃 조합에 맞는
        /// 하나를 줍니다: 표면 = 색 0 RGBA16_FLOAT(팔면체 법선 xy·거칠기·금속도), 법선 + 모션 = 색 0 RG16_FLOAT 법선·색 1 RG16_FLOAT 모션,
        /// 표면 + 모션 = 색 0 RGBA16_FLOAT·색 1 RG16_FLOAT. create 의 extraKinds 로 켠 것만 있고 나머지는 빈 값(LitExtraKind).
        ScenePass depthSurfacePrepass() const noexcept { return depthSurfaceKind; }
        ScenePass depthNormalMotionPrepass() const noexcept { return depthNormalMotionKind; }
        ScenePass depthSurfaceMotionPrepass() const noexcept { return depthSurfaceMotionKind; }
        /// G 버퍼 쓰기 모션 판(앞→뒤, 머리말 "G 버퍼", spec-09c RT4a — HDR 출력·LitExtraKind::GBUFFER_MOTION 만, 아니면 빈 값). gbuffer() 대신 이것을 G 버퍼 노드에
        /// 주고, 패스는 gbufferMotionPassOptions(첨부 3 RGBA16_FLOAT)로 만듭니다. passes() 에 들지 않습니다.
        ScenePass gbufferMotion() const noexcept { return gbufferMotionKind; }
        /// 지금 꼴이 가진 종류들에 이름을 붙입니다(spec-70): "<prefix>.<접근자 이름>" — lit.depthPrepass·lit.opaque·lit.transparent·lit.shadow·
        /// lit.gbuffer·lit.forwardOnly·lit.depthNormalPrepass 와, 켠 덧 종류의 lit.depthSurfacePrepass·lit.depthNormalMotionPrepass·
        /// lit.depthSurfaceMotionPrepass·lit.gbufferMotion. 머티리얼의 기술과 패스 구성(RenderPlan)이 이 이름으로 찾습니다. 엔진은 스스로 부르지
        /// 않습니다 — Lit 이 여럿이면 어느 것이 "lit" 을 가질지 앱이 정하고, 나머지는 다른 prefix 를 줍니다. reset 뒤 다른 꼴로 만들면 다시 부릅니다
        /// (이미 붙은 것은 그대로). 만들기 전·빈 prefix·다른 종류가 쓰는 이름이면 알린 뒤 false(아무것도 안 바꿈).
        bool registerNames(const char* prefix = "lit");

        /// 빌트인 깊이 선행 조리법을 options 에 채웁니다(Material::setPass(depthPrepass(), *options) 로 빌림): 정점 꼴(머리말 "정점", getVertexFormat 판),
        /// 정점 셰이더, 조각 셰이더 없음, 색 쓰기 마스크 0, 깊이 GREATER·씀. 나머지 칸은 그대로 둡니다. vertexShader 가 nullptr 이면
        /// lit.vert 이고 그 세트 2 는 lit_material.glsl 꼴이므로, 세트 2 가 다른 머티리얼은 자기 정점 셰이더(같은 정점 꼴·같은 깊이,
        /// gl_Position invariant)를 줍니다. 포인터는 이것(또는 vertexShader)을 가리키므로 setPass 까지만 씁니다(setPass 가 핸들을 쥠).
        /// 만들기 전이거나 options 가 nullptr 이면 알린 뒤 false.
        bool depthPrepassOptions(PipelineCreationOptions* options, const ShaderModule* vertexShader = nullptr) const;
        /// 빌트인 그림자 조리법을 채웁니다(Material::setPass(shadow(), *options) 로 빌림): depthPrepassOptions 와 같고 깊이 바이어스
        /// 기본값(상수 -1, 기울기 -1.5, clamp 0)을 더합니다. 규칙은 depthPrepassOptions 와 같습니다.
        bool shadowOptions(PipelineCreationOptions* options, const ShaderModule* vertexShader = nullptr) const;
        /// 빌트인 깊이·법선 선행 조리법(Material::setPass(depthNormalPrepass(), *options) 로 빌림): depthPrepassOptions 와 같고 조각 셰이더
        /// lit_depth_normal.frag(정점의 location 1 법선을 읽음), 색 쓰기 마스크 칸 0 만 전부입니다. 규칙은 depthPrepassOptions 와 같습니다.
        bool depthNormalPrepassOptions(PipelineCreationOptions* options, const ShaderModule* vertexShader = nullptr) const;

        /// 빌트인 deferred 사슬의 서브패스 번호(머리말 "사슬").
        static constexpr uint32_t GBUFFER_SUBPASS = 0;
        static constexpr uint32_t LIGHTING_SUBPASS = 1;
        static constexpr uint32_t FORWARD_SUBPASS = 2;
        /// HDR 판만 있습니다(TONEMAPPED 사슬은 서브패스 셋).
        static constexpr uint32_t TONEMAP_SUBPASS = 3;
        /// 이 출력 꼴의 빌트인 deferred 사슬 옵션(머리말 "사슬"). 만들기 전이거나 크기가 0 이면 알린 뒤 subpassCount 0 인 옵션
        /// (createRenderPassChain 이 INVALID_ARGUMENT)을 돌려줍니다. HDR 판의 RGBA16_FLOAT 지원은 윗단이 묻습니다(머리말 "출력").
        RenderPassChainCreationOptions gbufferChainOptions(uint32_t width, uint32_t height) const;
        /// 사슬을 나눈 deferred(머리말 "마스크 판")의 G 버퍼 패스 옵션: 첨부 넷(머리말 "G 버퍼" 포맷) + D32_FLOAT 깊이, 모두 load CLEAR·
        /// store STORE·sampledAfter. 만들기 전이거나 크기가 0 이면 알린 뒤 크기 0 옵션(createRenderPass 가 INVALID_ARGUMENT)을 돌려줍니다.
        RenderPassCreationOptions gbufferPassOptions(uint32_t width, uint32_t height) const;
        /// gbufferPassOptions 와 같고 첨부 3 이 RGBA16_FLOAT(R 금속도·모델, G·B 모션 벡터 — gbufferMotion 의 패스, spec-09c RT4a). HDR 출력만
        /// (TONEMAPPED 면 알린 뒤 크기 0 옵션).
        RenderPassCreationOptions gbufferMotionPassOptions(uint32_t width, uint32_t height) const;

    private:
        friend class LitMaterial;

        ScenePass kinds[PASS_COUNT];
        ScenePass shadowKind;
        ScenePass gbufferKind;
        ScenePass forwardOnlyKind;
        ScenePass depthNormalKind;
        ScenePass depthSurfaceKind;           // 깊이 선행 판(spec-09c RT4a)
        ScenePass depthNormalMotionKind;
        ScenePass depthSurfaceMotionKind;
        ScenePass gbufferMotionKind;          // G 버퍼 모션 판(HDR 만)
        // reset 이 꼴과 함께 비운 덧·그림자 종류(번호는 풀리지 않으므로 다음 create 가 다시 씀 — 덧은 LitExtraKind 차례)
        ScenePass spareShadowKind;
        ScenePass spareExtraKinds[4];
        ShaderModule vertexShader;
        ShaderModule fragmentShader;
        ShaderModule gbufferFragmentShader;     // G 버퍼 쓰기(출력 꼴의 판)
        ShaderModule srgbFragmentShader;    // TONEMAPPED 의 sRGB 타깃용(HDR 이면 빔)
        ShaderModule clusterVertexShader;   // forward+ 판(머리말 "forward+", 저장 버퍼가 없으면 빔)
        ShaderModule clusterFragmentShader;
        ShaderModule clusterSrgbFragmentShader;
        ShaderModule rayQueryVertexShader;  // RAY_QUERY 판(세트 1 광선 판, SHADOW_MAP 이면 빔) — 조각은 fragmentShader 자리
        ShaderModule rayMaskVertexShader;   // RAY_MASK 판(세트 1 마스크 판, 아니면 빔) — 조각은 fragmentShader 자리
        ShaderModule probeVertexShader;     // PROBES 판(세트 1 프로브 판, AMBIENT 면 빔) — 조각은 fragmentShader 자리
        ShaderModule screenVertexShader;    // 화면 공간 판(세트 1 화면 공간 판, 켠 조합, 화면 공간 없으면 빔) — 조각은 fragmentShader 자리
        ShaderModule depthNormalFragmentShader;   // 깊이·법선 선행(lit_depth_normal.frag)
        ShaderModule motionVertexShader;          // 모션 판 정점(lit_motion.vert, spec-09c RT4a)
        ShaderModule depthSurfaceFragmentShader;  // lit_depth_surface.frag
        ShaderModule depthMotionFragmentShader;   // lit_depth_motion.frag(법선 + 모션)
        ShaderModule depthSurfaceMotionFragmentShader;   // lit_depth_surface_motion.frag
        ShaderModule gbufferMotionFragmentShader;        // lit_gbuffer_motion.frag(HDR 만)
        // 스킨 판(spec-58 AN4 정점 셰이더 스키닝): 보통·모션(모션 판이 있을 때)·forward+(forward+ 판이 있을 때) 정점,
        // 스킨 없는 머티리얼이 묶는 관절 텍스처(1×1, 읽지 않음)·관절 텍스처의 점 샘플러
        ShaderModule skinVertexShader;
        ShaderModule skinMotionVertexShader;
        ShaderModule skinClusterVertexShader;
        Texture identityJoints;
        Sampler jointSampler;
        Texture white;
        Texture flatNormal;
        Sampler sampler;
        LitOutput output = LitOutput::HDR;
        LitShadowMode shadowMode = LitShadowMode::SHADOW_MAP;
        LitVertexFormat vertexFormat = LitVertexFormat::FLOAT;
        LitIndirectMode indirect = LitIndirectMode::AMBIENT;
        BitFlags<LitExtraKind> extra;
        BitFlags<LitScreenSpace> screen;
    };

    /// lit 머티리얼: 값(세트 2 의 정적 UBO)과 텍스처 넷 + 샘플러. 항목에 Material 로 그대로 줍니다(item.setMaterial(&m)).
    /// 값은 기본색 × 기본색 텍스처, 금속도 × 텍스처 B, 거칠기 × 텍스처 G, 방출 × 방출 텍스처, 법선 맵의 xy × 법선 배율입니다.
    class LitMaterial : public Material {
    public:
        LitMaterial() = default;
        ~LitMaterial() override = default;

        /// pipeline(만든 것이어야 함)으로 mode 의 조리법을 주고(다른 종류는 뺌) 값 UBO·세트 2 를 만듭니다. 다시 부르면 모드·셰이더를
        /// 바꾸고 값·텍스처는 그대로입니다. 실패하면 이전 상태 그대로 false(DEVICE_LOST 는 조용히, 그 밖에는 디버그에서 알림).
        /// SOLID 는 G 버퍼 종류(fragment 가 nullptr 일 때)나 forward 전용 종류(fragment 를 줄 때)도 받습니다(LitPipeline 머리말 "G 버퍼").
        /// fragment 는 빌트인 대신 쓸 조각 셰이더(머리말 "바꾸기", 세트 2 는 lit_material.glsl 꼴이어야 함)이고 nullptr 이면 빌트인입니다.
        /// srgbFragment 는 *_SRGB 타깃용(Material::setSrgbFragmentShader)이고 fragment 를 줄 때만 줍니다(TONEMAPPED 이면 줌, 없으면
        /// sRGB 타깃에도 fragment). clusterFragment·clusterSrgbFragment 는 그 forward+ 판(머리말 "forward+", YR_LIGHT_CLUSTERS 로 구운 짝,
        /// 정점은 LitPipeline 의 forward+ 판)입니다. fragment 가 nullptr 이면 빌트인 forward+ 판을 쓰고, fragment 를 주고 clusterFragment 를
        /// 주지 않으면 변형이 없습니다(켜진 보기에서도 블록 경로). 저장 버퍼가 없는 백엔드(LitPipeline 이 forward+ 판을 만들지 않음)에서는
        /// clusterFragment 를 보지 않습니다. fragment 없이 srgbFragment 만, clusterFragment 없이 clusterSrgbFragment 만 주거나 빈 모듈이면
        /// 알린 뒤 false.
        bool create(const LitPipeline& pipeline, LitMode mode, const ShaderModule* fragment = nullptr, const ShaderModule* srgbFragment = nullptr,
                    const ShaderModule* clusterFragment = nullptr, const ShaderModule* clusterSrgbFragment = nullptr);
        bool isCreated() const noexcept { return static_cast<bool>(valueBuffer); }
        LitMode getMode() const noexcept { return mode; }

        /// 아래 값들은 만들기 전이면 기억했다가 create 때 올립니다. 올리기 실패면 false(값은 바뀜). 범위 밖이면 알린 뒤 false(그대로 둠).
        /// 기본색(선형 RGBA, 성분 ≥ 0 유한). 기본 (1, 1, 1, 1).
        bool setBaseColor(const vec4& c);
        const vec4& getBaseColor() const noexcept { return values.baseColor; }
        /// 금속도 0~1. 기본 0.
        bool setMetallic(float m);
        float getMetallic() const noexcept { return values.params.x; }
        /// 거칠기 0~1(셰이더는 0.045 이상으로 씀). 기본 0.5.
        bool setRoughness(float r);
        float getRoughness() const noexcept { return values.params.y; }
        /// 방출(선형 RGB, 성분 ≥ 0 유한, 빛과 같은 단위로 더함). 기본 0.
        bool setEmissive(const vec3& e);
        vec3 getEmissive() const noexcept { return vec3(values.emissive.x, values.emissive.y, values.emissive.z); }
        /// 법선 맵 xy 배율(유한). 기본 1.
        bool setNormalScale(float s);
        float getNormalScale() const noexcept { return values.params.z; }
        /// 대표값(Material::getRepresentativeColor): 기본색의 RGB 와 방출 인자. 텍스처는 보지 않습니다. 늘 true.
        bool getRepresentativeColor(vec3* albedo, vec3* emissive) const override {
            *albedo = vec3(values.baseColor.x, values.baseColor.y, values.baseColor.z);
            *emissive = getEmissive();
            return true;
        }

        /// 텍스처 자리 slot 의 텍스처. nullptr 이면 빈 자리(흰색·평면 법선). 세트 2 를 새로 만듭니다(세트는 불변). 만들기 전이면 기억만
        /// 합니다. 세트 생성 실패면 이전 세트 그대로 false(기억은 바뀜). 자리가 열거형 밖이면 알린 뒤 false.
        bool setTexture(LitTexture slot, const Texture* texture);
        /// 텍스처 넷이 함께 쓰는 샘플러. nullptr 이면 LitPipeline 의 기본(LINEAR·REPEAT). 세트 다루기는 setTexture 와 같습니다.
        bool setSampler(const Sampler* sampler);
        /// 그림자 조리법의 깊이 바이어스(PipelineCreationOptions 의 depthBias*, 역 Z 라 음수가 빛에서 멀어짐). 만든 뒤면 그림자 조리법을
        /// 다시 줍니다(그 종류의 파이프라인을 다시 만듦). 유한하지 않으면 알린 뒤 false(그대로 둠). 기본 -1·-1.5·0(shadowOptions).
        bool setShadowBias(float constant, float slope, float clamp);
        /// 양면(glTF doubleSided): 켜면 모든 조리법(그림자 포함)이 뒷면을 버리지 않습니다(Culling::NONE). 끄면 BACK. 만든 뒤면 그 종류들의
        /// 조리법 컬링만 바꿉니다(Material::setCullMode, 파이프라인을 다시 만듦). 만들기 전이면 기억했다가 create 때 씁니다. 늘 true.
        /// 뒷면의 법선은 뒤집지 않습니다(셰이더 그대로 — 뒤에서 보면 앞면 법선으로 비침).
        bool setDoubleSided(bool on);
        bool isDoubleSided() const noexcept { return doubleSided; }

        /// 정점 셰이더 스키닝(spec-58 AN4): joints(관절 행렬 텍스처 — R32_FLOAT, 너비 LIT_JOINT_TEXTURE_WIDTH × 높이 관절 수, 관절 j 가 행 j 에
        /// 3×4 행 우선 float 열둘, updatable 로 만들어 updateRegion 으로 갈기)를 세트 2 에 묶고, 모든 조리법의 정점을 스킨 판(lit_skin*.vert,
        /// 간격 LIT_SKIN_VERTEX_STRIDE 의 정점 꼴)으로 씁니다. create 전에만
        /// 부릅니다(뒤면 알린 뒤 false). nullptr 이면 끕니다. 스킨 판은 FLOAT 정점 꼴이고, 빌트인 조각일 때 RAY_QUERY·RAY_MASK·PROBES·화면 공간
        /// 판에는 없어 create 가 알린 뒤 false 입니다(그 판은 컴퓨트 스키닝 — Skinning).
        bool setSkinJoints(const Texture* joints);
        bool isSkinned() const noexcept { return static_cast<bool>(skinJoints); }
        /// 같은 LitPipeline·모드·조각 셰이더·값·텍스처·샘플러·양면·그림자 바이어스에 joints 를 묶은 스킨 판(Material::createSkinnedCopy).
        /// 만들기 전이거나 스킨 판 create 가 실패하면 nullptr.
        Material* createSkinnedCopy(const Texture& joints) const override;

    private:
        /// 고쳐 쓰기(spec-17 T4)의 replace 가 텍스처·샘플러를 읽음(값·텍스처는 setter 로 맞바꿈 — 세트는 그 setter 가 다시 만듦).
        friend struct AssetLoader<LitMaterial>;
        /// 세트 2 의 UBO 블록(셰이더의 Material 과 같은 꼴, std140).
        struct Values {
            vec4 baseColor{ 1, 1, 1, 1 };
            vec4 emissive{ 0, 0, 0, 0 };
            vec4 params{ 0.0f, 0.5f, 1.0f, 0.0f };   // 금속도, 거칠기, 법선 배율, 0
        };
        bool upload();
        /// 지금 텍스처·샘플러로 세트 2 를 새로 만들어 바꿉니다(실패면 그대로 false).
        bool rebuildSet(const char* what);

        Texture defaults[LIT_TEXTURE_COUNT];   // 빈 자리(pipeline 에서 받음)
        Texture textures[LIT_TEXTURE_COUNT];
        Sampler defaultSampler;
        Sampler sampler;
        ShaderModule shader;                   // 세트 2 레이아웃(D3D 레지스터 포함)의 출처(쓰는 조각 셰이더)
        ShaderModule shadowVertexShader;       // 그림자 조리법의 정점 셰이더(shadowRecipe 가 가리킴)
        PipelineCreationOptions shadowRecipe;  // SOLID 일 때 그림자 종류에 준 조리법(바이어스를 바꾸면 다시 줌)
        ScenePass shadowKind;
        ScenePass litKinds[11];                // 깊이 선행·불투명·반투명·그림자·G 버퍼·forward 전용·깊이 법선 선행·표면·법선 모션·표면 모션 선행·G 버퍼 모션(setDoubleSided 가 돎)
        float shadowBias[3] = { 0.0f, 0.0f, 0.0f };
        bool customShadowBias = false;
        bool doubleSided = false;
        UniformBuffer valueBuffer;
        Texture skinJoints;                    // setSkinJoints(비었으면 스킨 판 아님 — 세트 2 는 LitPipeline::identityJoints)
        Texture jointsBound;                   // 세트 2 에 묶은 관절 텍스처(rebuildSet 이 다시 씀)
        Sampler jointSampler;                  // LitPipeline::jointSampler(rebuildSet)
        const LitPipeline* pipeline = nullptr; // create 가 받은 것(createSkinnedCopy)
        ShaderModule customFragments[4];       // create 가 받은 조각 셰이더 넷(빈 핸들 = nullptr 로 받음, createSkinnedCopy)
        Values values;
        LitMode mode = LitMode::SOLID;
    };

    /// CSM 캐스케이드 하나(csmCascade): 그림자 보기의 카메라(Transform 에 setLocalPosition·setLocalRotation)와 투영(setProjectionMatrix),
    /// 그리고 빛에 줄 ShadowSlot::viewProj(= 투영 × 카메라의 역).
    struct CsmCascade {
        vec3 position;
        quat rotation;
        cmat4 projection;
        cmat4 viewProj;
    };

    /// 캐스케이드 count 개의 끝 거리(카메라 뷰 공간 깊이)를 out[0..count) 에 씁니다(마지막은 zFar). i 번 끝은 로그 나눔 n(f/n)^((i+1)/count)
    /// 과 선형 나눔 n + (f - n)(i + 1)/count 를 lambda(0 선형 ~ 1 로그)로 섞은 것. 0 < zNear < zFar(유한), 0 ≤ lambda ≤ 1, count ≥ 1,
    /// out 이 nullptr 아님이 아니면 알린 뒤 false.
    bool csmSplits(float zNear, float zFar, float lambda, uint32_t count, float* out);

    /// 원근 카메라(전역 행렬 camera, 세로 시야 fovY, 비율 aspect, +Z 를 봄)의 뷰 공간 깊이 splitNear~splitFar 조각을 덮는 빛 쪽 직교
    /// 그림자 카메라. 조각을 감싸는 가장 작은 구(스냅 여유 × (1 + 2/resolution), 카메라 자세와 무관)로 크기를 고정하고 중심을 빛 공간에서 텍셀(지름 / resolution)에 맞춰
    /// 카메라가 움직여도 그림자 가장자리가 떨리지 않게 합니다. 빛 쪽으로 구 지름만큼 더 물러나 그 사이 가리는 물체도 담습니다
    /// (깊이 범위 0 ~ 지름 × 2). lightDirection 은 빛이 나아가는 방향(길이 무관). 잘못되면(0 < splitNear < splitFar 유한,
    /// 0 < fovY < π, aspect > 0, resolution ≥ 2, 방향 0·유한하지 않음, out nullptr) 알린 뒤 false.
    bool csmCascade(const cmat4& camera, float fovY, float aspect, const vec3& lightDirection, float splitNear, float splitFar,
                    uint32_t resolution, CsmCascade* out);

    /// 톤 매핑 패스(머리말 "톤 매핑 패스"). 복사·이동하지 않습니다. tick 스레드 전용(record 는 기록 콜백).
    /// 실행 그래프 노드이고 ExecGraph 를 비공개로 잇습니다.
    class ToneMapper final : ExecGraph, public PassRecorder {
    public:
        ToneMapper() = default;
        /// 타깃 노드의 기록 콜백이 이것이면 비웁니다(그래프 연결은 ExecGraph 가 끊음).
        ~ToneMapper() override;
        ToneMapper(const ToneMapper&) = delete;
        ToneMapper& operator=(const ToneMapper&) = delete;

        /// 셰이더 모듈·샘플러(NEAREST)를 만듭니다. 실패는 LitPipeline::create 와 같게 다룹니다(실패면 이전 그대로).
        /// fragment·srgbFragment 는 빌트인 대신 쓸 조각 셰이더 짝(UNORM 타깃용·*_SRGB 타깃용, 머리말 "바꾸기", 세트 0·push 는
        /// tonemap_main.glsl 꼴 — 사슬 타깃이면 YR_TONEMAP_INPUT 판)이고 둘 다 nullptr 이면 빌트인(두 타깃 꼴 판 모두)입니다. 하나만 주거나 빈 모듈이면 알린 뒤 false. 다시 부르면 조각 셰이더를
        /// 바꾸고(파이프라인 캐시를 버리고 세트 0 을 다시 만듦) 이미 그 셰이더면 아무것도 하지 않고 true.
        bool create(const ShaderModule* fragment = nullptr, const ShaderModule* srgbFragment = nullptr);
        bool isCreated() const noexcept { return static_cast<bool>(sampler); }

        /// 원본 HDR 텍스처(예: HDR 패스의 colorTarget(0), sampledAfter). nullptr 이면 그리지 않습니다. 세트 0 을 새로 만들고(만들기 전이면
        /// 기억만, create 가 만듦), 실패면 그리지 않고 false(기억은 바뀜). 패스를 다시 만들면(크기 바뀜) 새 텍스처로 다시 부릅니다.
        /// 바로 앞의 원본과 그 세트를 하나 더 쥐어, 두 텍스처를 번갈아 주면(TemporalAA::output 의 핑퐁) 세트를 새로 만들지 않고 맞바꿉니다.
        bool setSource(const Texture* hdr);
        /// 노출(> 0, 유한). 잘못되면 알린 뒤 그대로 둠. 기본 1.
        void setExposure(float e);
        float getExposure() const noexcept { return exposure; }
        /// 곡선. 열거형 밖이면 알린 뒤 그대로 둠. 기본 ACES.
        void setCurve(ToneMapCurve c);
        ToneMapCurve getCurve() const noexcept { return curve; }

        /// 그릴 노드. 노드의 기록 콜백을 이것으로 하고 노드의 key 자리 선행에 이것을 겁니다(그 자리에 있던 것은 대체됨). 있던 타깃은
        /// 먼저 풉니다(clearTarget). nullptr·노드에 다른 기록 콜백이 있음은 알린 뒤 false(아무것도 안 바꿈).
        bool setTarget(PassGraph* node, int key);
        bool setTarget(PresentGraph* node, int key);
        /// 사슬 판(머리말 "톤 매핑 패스"): 그 서브패스는 첨부 1 을 쓰고(colorMask 0x2) 첨부 0 을 입력으로 읽고(inputMask 0x1) 깊이가
        /// 없어야 합니다. 입력 세트는 실행(tick)이 사슬로 만듭니다(사슬을 갈아 끼우면 다시). 규칙은 위와 같습니다.
        bool setTarget(SubpassGraph* node, int key);
        /// setTarget 이 한 것을 풉니다(노드가 살아 있고 아직 이것이 선행일 때만 노드를 만짐). 타깃이 없으면 아무것도 하지 않습니다.
        void clearTarget();

        /// 공급. 노드가 부릅니다.
        void record(RenderPass& pass) override;

    private:
        struct Cached {
            TargetLayout layout;
            Pipeline pipeline;   // 비었으면 실패 기록
        };
        /// 타깃 배치의 파이프라인 준비(사슬 판은 입력 세트도).
        void execute() override;
        bool rebuildSet();

        Array<Cached> cache;
        ShaderModule vertexShader;
        ShaderModule fragmentShader;       // UNORM 타깃(셰이더가 sRGB 인코딩)
        ShaderModule srgbFragmentShader;   // *_SRGB 타깃
        ShaderModule inputFragmentShader;      // 사슬 판(빌트인은 tonemap_input*, 윗단 짝이면 위와 같음)
        ShaderModule inputSrgbFragmentShader;
        ShaderModule inputMsFragmentShader;    // 표본 > 1 사슬 판(빌트인 tonemap_input*_ms, spec-04q G9c — 처음 쓸 때 만듦)
        ShaderModule inputMsSrgbFragmentShader;
        bool customShaders = false;        // 조각 셰이더 짝이 윗단 것
        Sampler sampler;
        Texture source;
        ShaderResourceSet set;
        Texture priorSource;               // 바로 앞 원본과 그 세트(번갈아 주면 맞바꿈)
        ShaderResourceSet priorSet;
        ShaderResourceSet inputSet;        // 사슬 판 세트 0(입력 첨부 0)
        RenderPassChain inputChain;        // inputSet 을 만든 사슬(갈아 끼웠는지 봄)
        PassGraph* pass = nullptr;
        PresentGraph* present = nullptr;
        SubpassGraph* subpass = nullptr;
        const ExecGraph* graph = nullptr;  // pass·present·subpass 중 하나(살았는지 hasSuccessor 로 봄)
        int key = 0;
        float exposure = 1.0f;
        ToneMapCurve curve = ToneMapCurve::ACES;
    };

    /// deferred 조명 패스(머리말 "조명 패스"). 복사·이동하지 않습니다. tick 스레드 전용(record 는 기록 콜백).
    /// 실행 그래프 노드이고 ExecGraph 를 비공개로 잇습니다.
    class DeferredLighting final : ExecGraph, public PassRecorder {
    public:
        DeferredLighting() = default;
        /// 타깃 노드의 기록 콜백이 이것이면 비웁니다(그래프 연결은 ExecGraph 가 끊음).
        ~DeferredLighting() override;
        DeferredLighting(const DeferredLighting&) = delete;
        DeferredLighting& operator=(const DeferredLighting&) = delete;

        /// pipeline(만든 것)의 출력 꼴로 셰이더 모듈을 만듭니다(저장 버퍼가 있는 백엔드는 forward+ 판도). 이미 같은 꼴로 만들었으면
        /// 아무것도 하지 않고 true, 다른 꼴이면 셰이더를 바꿉니다(파이프라인 캐시·입력 세트를 버림). 실패는 LitPipeline::create 와 같게
        /// 다룹니다(실패면 이전 그대로). 만들지 않은 pipeline 은 알린 뒤 false. pipeline 이 RAY_MASK 이면 마스크 판(머리말 "마스크 판")이고
        /// RAY_QUERY 없는 백엔드에서는 조용히 false 입니다. pipeline 이 CONTACT_SHADOW 를 켰으면 접촉 판(머리말 "접촉 판 deferred")입니다.
        /// 타깃을 건 채 나눈 판(마스크·접촉) 여부를 바꾸면 알린 뒤 false.
        bool create(const LitPipeline& pipeline);
        /// 마스크 판인가(머리말 "마스크 판").
        bool isRayShadowMask() const noexcept { return maskMode; }
        /// 접촉 판인가(머리말 "접촉 판 deferred").
        bool isContactShadow() const noexcept { return contactMode; }
        bool isCreated() const noexcept { return static_cast<bool>(vertexShader); }

        /// 빛·카메라를 읽을 보기와 그 씬 번호(빛 블록은 씬마다). 보기는 G 버퍼 서브패스 노드에 addTarget 한 것이어야 세트 1 조합이
        /// 이 패스(같은 크기·규약·회전)에 맞습니다. nullptr 이면 그리지 않습니다. 보기가 이것보다 오래 살아야 합니다(감지하지 않음).
        void setView(const View3D* view, uint32_t sceneIndex = 0);

        /// 그릴 사슬의 서브패스 노드. 그 서브패스는 첨부 0 을 쓰고(colorMask 0x1), 1·2·3 을 입력으로 읽고(inputMask 0xE), 깊이를
        /// 입력으로 읽어야 합니다(SubpassDepth::INPUT, 사슬 꼴은 머리말 "조명 패스"). 노드의 기록 콜백을 이것으로 하고 key 자리 선행에
        /// 이것을 겁니다(ToneMapper::setTarget 과 같은 규칙). 있던 타깃은 먼저 풉니다. nullptr·다른 기록 콜백·나눈 판(마스크·접촉)은 알린 뒤 false.
        bool setTarget(SubpassGraph* node, int key);
        /// 나눈 판(마스크·접촉)의 타깃(머리말 "마스크 판"): 색 0 이 누적(G 버퍼 패스 첨부 0 을 shareFrom·LOAD), 깊이 없음. 규칙은 위와 같고 나눈
        /// 판이 아니면 알린 뒤 false.
        bool setTarget(PassGraph* node, int key);
        /// 나눈 판이 읽을 G 버퍼 텍스처(G 버퍼 패스의 첨부 1·2·3 과 깊이, 이 패스 타깃과 같은 크기 — 감지하지 않음). 나눈 판이 아니거나
        /// 빈 핸들이면 알린 뒤 false, 세트를 만들지 못하면 false(이전 세트 그대로). G 버퍼 패스를 다시 만들면 다시 부릅니다.
        bool setSources(const Texture& baseColor, const Texture& normal, const Texture& material, const Texture& depth);
        /// setTarget 이 한 것을 풉니다(노드가 살아 있고 아직 이것이 선행일 때만 노드를 만짐). 타깃이 없으면 아무것도 하지 않습니다.
        void clearTarget();

        /// 공급. 노드가 부릅니다.
        void record(RenderPass& pass) override;

    private:
        struct Cached {
            TargetLayout layout;
            Pipeline pipeline;          // 비었으면 실패 기록
            Pipeline clusterPipeline;   // forward+ 판(없으면 빔)
        };
        /// 타깃 배치의 파이프라인·입력 세트 준비(사슬을 갈아 끼웠으면 입력 세트를 다시 만듦).
        void execute() override;

        Array<Cached> cache;
        ShaderModule vertexShader;
        ShaderModule fragmentShader;            // HDR 판, TONEMAPPED 의 UNORM 누적 판
        ShaderModule srgbFragmentShader;        // TONEMAPPED 의 *_SRGB 누적 판(HDR 이면 빔)
        ShaderModule clusterFragmentShader;     // forward+ 판(저장 버퍼가 없으면 빔)
        ShaderModule clusterSrgbFragmentShader;
        ShaderResourceSet inputSet;             // 세트 0: 사슬 입력(첨부 1·2·3 + 깊이)
        RenderPassChain inputChain;             // inputSet 을 만든 사슬(갈아 끼웠는지 봄)
        ShaderResourceSet sourceSet;            // 나눈 판 세트 0: G 버퍼 텍스처 넷 + 점 샘플러(setSources)
        Sampler nearest;                        // 나눈 판(점)
        SubpassGraph* node = nullptr;
        PassGraph* passNode = nullptr;          // 나눈 판 타깃
        const View3D* view = nullptr;
        uint32_t sceneIndex = 0;
        int key = 0;
        LitOutput output = LitOutput::HDR;
        bool maskMode = false;                  // 마스크 판(머리말 "마스크 판")
        bool contactMode = false;               // 접촉 판(머리말 "접촉 판 deferred")
    };

    /// deferred 프로브 가산 패스(머리말 "프로브 가산"). 복사·이동하지 않습니다. tick 스레드 전용(record 는 기록 콜백).
    /// 실행 그래프 노드이고 ExecGraph 를 비공개로 잇습니다(DeferredLighting 과 같은 꼴).
    class ProbeIndirectLighting final : ExecGraph, public PassRecorder {
    public:
        ProbeIndirectLighting() = default;
        /// 타깃 노드의 기록 콜백이 이것이면 비웁니다(그래프 연결은 ExecGraph 가 끊음).
        ~ProbeIndirectLighting() override;
        ProbeIndirectLighting(const ProbeIndirectLighting&) = delete;
        ProbeIndirectLighting& operator=(const ProbeIndirectLighting&) = delete;

        /// 셰이더 모듈을 만듭니다. 이미 만들었으면 true. pipeline 은 HDR 출력이어야 합니다(아니면 알린 뒤 false). 프로브 판 블롭이 없는
        /// 백엔드(GLES·WebGL)는 조용히 false(Graphics::lastResult).
        bool create(const LitPipeline& pipeline);
        bool isCreated() const noexcept { return static_cast<bool>(fragmentShader); }

        /// 읽을 사슬 텍스처(머리말 "프로브 가산"): 누적(HDR)·기본색(G 버퍼 첨부 1)·법선(첨부 2)·깊이(D32_FLOAT). 모두 이 패스 타깃과 같은
        /// 크기여야 합니다(감지하지 않음). 만들기 전이거나 빈 핸들이면 알린 뒤 false, 세트를 만들지 못하면 false.
        bool setSources(const Texture& accumulation, const Texture& baseColor, const Texture& normal, const Texture& depth);

        /// 카메라·프로브 판을 읽을 보기와 그 씬 번호(세트 1 칸). 보기는 같은 크기의 노드에 addTarget 하고 setProbeGI 한 것이어야 합니다.
        /// nullptr 이면 그리지 않습니다. 보기가 이것보다 오래 살아야 합니다(감지하지 않음).
        void setView(const View3D* view, uint32_t sceneIndex = 0);

        /// 그릴 노드(색 타깃 0 = HDR 결과). 노드의 기록 콜백을 이것으로 하고 key 자리 선행에 이것을 겁니다. 있던 타깃은 먼저 풉니다.
        /// nullptr·다른 기록 콜백은 알린 뒤 false.
        bool setTarget(PassGraph* node, int key);
        void clearTarget();

        /// 공급. 노드가 부릅니다.
        void record(RenderPass& pass) override;

    private:
        struct Cached {
            TargetLayout layout;
            Pipeline pipeline;   // 비었으면 실패 기록
        };
        void execute() override;

        Array<Cached> cache;
        ShaderModule vertexShader;
        ShaderModule fragmentShader;
        Sampler nearest;
        ShaderResourceSet sourceSet;   // 세트 0: 사슬 텍스처 넷 + 샘플러
        PassGraph* node = nullptr;
        const View3D* view = nullptr;
        uint32_t sceneIndex = 0;
        int key = 0;
    };

    /// deferred 화면 공간 합성 패스(머리말 "화면 공간 합성", spec-09c RT4d). 복사·이동하지 않습니다. tick 스레드 전용(record 는 기록 콜백).
    /// 실행 그래프 노드이고 ExecGraph 를 비공개로 잇습니다(ProbeIndirectLighting 과 같은 꼴).
    class ScreenSpaceComposite final : ExecGraph, public PassRecorder {
    public:
        ScreenSpaceComposite() = default;
        /// 타깃 노드의 기록 콜백이 이것이면 비웁니다(그래프 연결은 ExecGraph 가 끊음).
        ~ScreenSpaceComposite() override;
        ScreenSpaceComposite(const ScreenSpaceComposite&) = delete;
        ScreenSpaceComposite& operator=(const ScreenSpaceComposite&) = delete;

        /// pipeline 의 간접광 꼴·화면 공간 효과로 셰이더 모듈을 만듭니다(AMBIENT·PROBES × AO·SSR·AO+SSR 판). 이미 같은 꼴로 만들었으면 true, 다른
        /// 꼴이면 셰이더를 바꿉니다(파이프라인 캐시·세트를 버림). pipeline 은 HDR 출력이고 화면 공간 효과를 하나 이상 켠 것이어야 합니다(아니면
        /// 알린 뒤 false). PROBES 판 블롭이 없는 백엔드(GLES·WebGL)는 조용히 false(Graphics::lastResult). 실패면 이전 그대로.
        bool create(const LitPipeline& pipeline);
        bool isCreated() const noexcept { return static_cast<bool>(fragmentShader); }
        /// PROBES 판인가(세트 1 이 프로브 판).
        bool isProbes() const noexcept { return probes; }

        /// 읽을 텍스처: 사슬의 누적(HDR)·기본색(G 버퍼 첨부 1)·법선(첨부 2)·깊이(D32_FLOAT), AO 를 켠 판이면 가림(AmbientOcclusion::output()),
        /// REFLECTION 판이면 재질(G 버퍼 첨부 3 — 금속도)·반사(ScreenSpaceReflection::output()). 켜지 않은 효과의 칸은 비웁니다(채워도 읽지 않음).
        /// 모두 이 패스 타깃과 같은 크기여야 합니다(감지하지 않음). 만들기 전이거나 판에 필요한 칸이 비었으면 알린 뒤 false, 세트를 만들지 못하면
        /// false(이전 세트 그대로). 노드가 입력 크기를 바꾸면(output() 핸들이 바뀜) 다시 부릅니다.
        bool setSources(const Texture& accumulation, const Texture& baseColor, const Texture& normal, const Texture& depth, const Texture& occlusion,
                        const Texture& material = Texture(), const Texture& reflection = Texture());

        /// 카메라·환경광(PROBES 면 프로브 판)을 읽을 보기와 그 씬 번호(세트 1 칸). 보기는 같은 크기의 노드에 addTarget 한 것이어야 하고 PROBES
        /// 판이면 setProbeGI 한 것이어야 합니다. nullptr 이면 그리지 않습니다. 보기가 이것보다 오래 살아야 합니다(감지하지 않음).
        void setView(const View3D* view, uint32_t sceneIndex = 0);

        /// 그릴 노드(색 타깃 0 = HDR 결과). 노드의 기록 콜백을 이것으로 하고 key 자리 선행에 이것을 겁니다. 있던 타깃은 먼저 풉니다.
        /// nullptr·다른 기록 콜백은 알린 뒤 false.
        bool setTarget(PassGraph* node, int key);
        void clearTarget();

        /// 공급. 노드가 부릅니다.
        void record(RenderPass& pass) override;

    private:
        struct Cached {
            TargetLayout layout;
            Pipeline pipeline;   // 비었으면 실패 기록
        };
        void execute() override;

        Array<Cached> cache;
        ShaderModule vertexShader;
        ShaderModule fragmentShader;
        Sampler nearest;
        ShaderResourceSet sourceSet;   // 세트 0: 텍스처(넷 + 가림 + 재질·반사) + 샘플러
        PassGraph* node = nullptr;
        const View3D* view = nullptr;
        uint32_t sceneIndex = 0;
        int key = 0;
        bool probes = false;
        BitFlags<LitScreenSpace> screen;   // 만든 판의 효과
    };
}

#endif // YR_LIT_H_
