#version 450
// 빌트인 조명 패스 조각 셰이더의 접촉 판(LitScreenSpace::CONTACT_SHADOW, LitOutput::HDR, spec-09c RT4f — yr_lit.h 머리말 "접촉 판 deferred"):
// 사슬을 나눈 뒤의 보통 패스로 G 버퍼 텍스처를 읽고(마스크 판과 같은 세트 0), 그림자 맵 가시성에 접촉 마스크의 빛 채널을 곱합니다
// (세트 1 접촉 화면 공간 판). 조각은 deferred_lighting_main.glsl 머리.
#define YR_SCREEN_CONTACT
#include "deferred_lighting_main.glsl"
