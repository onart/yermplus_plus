#version 450
// 툴 ID 패스 윤곽 가림 조각 셰이더: 고른 것 = 1 을 R8_UNORM 에 씁니다(ViewOverlay 의 윤곽이 가장자리를 읽음).
layout(location = 0) out float outMask;

void main() {
    outMask = 1.0;
}
