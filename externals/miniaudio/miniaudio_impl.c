/* miniaudio 와 stb_vorbis 의 구현부. yr_miniaudio 정적 라이브러리가 이 파일 하나만 컴파일합니다.
 * 설정 매크로(MA_NO_ENGINE 등)는 사용처와 같아야 하므로 여기 적지 않고 타겟의 PUBLIC 정의로 겁니다(cmake/YrExternals.cmake).
 *
 * miniaudio 는 STB_VORBIS_INCLUDE_STB_VORBIS_H 가 정의돼 있으면 ogg 디코더로 stb_vorbis 를 씁니다.
 * 그래서 stb_vorbis 선언을 먼저 넣고, miniaudio 구현 뒤에 stb_vorbis 본체를 넣습니다(miniaudio 문서의 방식). */
#define STB_VORBIS_HEADER_ONLY
#include "../stb/stb_vorbis.c"

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#undef STB_VORBIS_HEADER_ONLY
#include "../stb/stb_vorbis.c"
