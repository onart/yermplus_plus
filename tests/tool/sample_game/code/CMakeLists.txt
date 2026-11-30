# 견본 게임의 동적 꼴(spec-17 T5): 툴(ouroboros_<b>, YERM_ENGINE_DLL)의 Build(F7)가 이 폴더를 구성·빌드해 게임 DLL sample_<b>.dll 을
# 짓습니다(-DYERM_ENGINE_DIR=<툴 exe 폴더> 를 툴이 넘김). 정적 꼴은 이 파일을 쓰지 않고 yr_add_ouroboros 가 sample_parts.cpp 를 툴 exe 에 넣습니다.
cmake_minimum_required(VERSION 3.25)
project(sample_game CXX)

include("${YERM_ENGINE_DIR}/yerm_engine.cmake")
yr_add_game_dll(sample SOURCES sample_parts.cpp HARD_SCRIPTS parts/glow.yrs)   # 굽는 스크립트(spec-37), "parts" 표는 툴이 넘기는 프로젝트 파일
