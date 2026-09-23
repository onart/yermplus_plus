#include "../core/yr_app.h"

// 지금은 데스크톱과 같지만, 메인 루프가 생기면 emscripten_set_main_loop로 갈라집니다.
int main(int argc, char** argv) {
    return yr::Context::appMain(argc, argv);
}
