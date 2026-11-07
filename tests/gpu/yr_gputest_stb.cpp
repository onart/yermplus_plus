// stb_image_write 구현(시험 틀만, externals/stb/stb_image_write.h v1.02 — glfw deps 와 같은 판). 경고는 이 파일만 끕니다.
#if defined(_MSC_VER)
#pragma warning(push, 0)
#define _CRT_SECURE_NO_WARNINGS
#elif defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__clang__)
#pragma clang diagnostic pop
#endif
