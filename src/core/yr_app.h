#ifndef YR_APP_H_
#define YR_APP_H_

namespace yr {
    /// 플랫폼 진입점이 호출하는 공통 본체.
    int appMain(int argc, char** argv, void* ptr = nullptr);
}

#endif
