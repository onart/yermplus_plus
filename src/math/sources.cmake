# 이 디렉터리에서 컴파일할 파일. 손으로 적습니다.
# <모듈>_<단계>.cpp 는 yr_apply_simd_flags 가 그 단계 플래그로 컴파일합니다(cmake/YrPlatform.cmake).
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/yr_bigint.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_const_divisor.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_math.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_projection.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_random.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_simd.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_simd_avx2.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tensor.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tensor_avx2.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tensor_matmul.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tensor_matmul_avx2.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_tensor_pool.cpp
    ${CMAKE_CURRENT_LIST_DIR}/yr_volume.cpp
)
