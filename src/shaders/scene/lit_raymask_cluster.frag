#version 450
#pragma yr_ray_query
// 빌트인 lit 조각 셰이더의 forward+ 마스크 판(LitShadowMode::RAY_MASK 의 클러스터 변형, spec-09d RTD-b). 세트 1 은 forward+ 마스크 판
// (View3D::rayShadowMaskClusterViewSet)이고 블록 앞 방향광 뒤 픽셀의 클러스터 목록을 돌며 빛 번호(방향광 수 + 빛 배열 번호)로 마스크를 읽습니다.
// 광선은 쏘지 않고 RT 판 표시만(lit_raymask.frag 와 같음). 조각은 lit_main.glsl 머리.
#define YR_RAY_MASK
#define YR_LIGHT_CLUSTERS
#define YR_VISIBILITY_CUSTOM
#include "lit_surface.glsl"
#include "visibility_raymask.glsl"
#include "lit_main.glsl"
