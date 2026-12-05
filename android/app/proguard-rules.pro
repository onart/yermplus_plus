# MainActivity 의 yr* 메서드는 네이티브(JNI, src/platform/yr_gui_mobile.cpp)가 이름으로 부릅니다 — 줄이기를 켜도 남깁니다.
-keep class onart.yermplus.MainActivity { public *; }
