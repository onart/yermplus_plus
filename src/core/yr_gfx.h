#ifndef YR_GFX_H_
#define YR_GFX_H_

namespace yr {
    /// 링크된 그래픽스 백엔드의 이름. src/gfx/<backend>/ 의 번역 단위가 정확히 하나 정의합니다.
    const char* backendName() noexcept;
}

#endif
