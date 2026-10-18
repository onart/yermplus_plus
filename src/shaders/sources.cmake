# 이 디렉터리에서 컴파일할 파일. 손으로 적습니다.
# 셰이더 원본(.vert .frag …)은 여기 적지 않습니다. 굽기는 src/CMakeLists.txt 의 yr_add_shaders 가 맡습니다.
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/yr_shader_blob.cpp
    # 테스트 셰이더 임베드 헤더가 플랫폼마다 컴파일되는지 보는 컴파일 전용 확인(실행 코드 없음).
    ${CMAKE_CURRENT_LIST_DIR}/test/yr_shader_embed_check.cpp
)
