#version 450
// deferred 화면 공간 합성의 반구 SSR 판(ScreenSpaceComposite, spec-09c RT4e). 본문 deferred_screen_main.glsl.
#define YR_COMPOSITE_NO_AO
#define YR_COMPOSITE_SSR
#include "deferred_screen_main.glsl"
