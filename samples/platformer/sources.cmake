# 플랫포머 견본(spec-52 PH5)에서 컴파일할 파일. 손으로 적습니다(헤더는 적지 않음). pf_game.cpp 는 GPU 시험 앱에도 들어갑니다(src/CMakeLists.txt).
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/pf_app.cpp
    ${CMAKE_CURRENT_LIST_DIR}/pf_game.cpp
)
