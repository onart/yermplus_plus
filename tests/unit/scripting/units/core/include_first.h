#ifndef YU_INCLUDE_FIRST_H_
#define YU_INCLUDE_FIRST_H_

// unit/scripting 스텁 자리 시험(spec-37 JId): build.bat 이 이 헤더를 note.h 보다 먼저 넘깁니다. 여기서 note.h 를 '..' 섞인 철자로 먼저 넣으면
// clang 이 note.h 를 그 철자로 부르므로, 스텁의 선언 파일(정의로 가기)이 '..' 없이 나오는지 볼 수 있습니다. 선언은 없습니다.

#include "../core/note.h"

#endif
