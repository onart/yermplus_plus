# yermplus_plus

크로스 플랫폼 GUI 베이스. 현재는 **빌드 그래프만** 있는 상태이고, 각 실행 파일은 플랫폼과
링크된 그래픽스 백엔드 이름만 출력합니다.

## 타겟

| 플랫폼  | 백엔드                          | 산출물                              |
|---------|---------------------------------|-------------------------------------|
| windows | vulkan, d3d11, d3d12, gl3       | `yerm_<backend>.exe`                |
| linux   | vulkan, gl3                     | `yerm_<backend>`                    |
| web     | webgl, webgpu                   | `yerm_<backend>.html` + `.js`/`.wasm` |
| android | vulkan, gles3                   | `libyerm_<backend>.so` (flavor별 APK) |

백엔드 하나는 타겟 두 개입니다.

- `yr_gfx_<backend>` — 백엔드 구현 정적 라이브러리. `YR_USE_<API>`를 **PUBLIC 정의**로 들고
  있으므로, 라이브러리 자신과 이것을 링크하는 실행 파일이 같은 매크로로 컴파일됩니다.
- `yerm_<backend>` — 실행 파일(안드로이드는 공유 라이브러리). 코어 소스도 `YR_USE_*`에
  분기하므로 백엔드마다 다시 컴파일합니다.

새 백엔드는 [src/CMakeLists.txt](src/CMakeLists.txt)에 `yr_add_backend()` 한 줄로 추가합니다.

## 스크립트

`scripts/` 아래에 있습니다. Windows는 `.bat`, 그 외는 `.sh`이고 인자 형식은 같습니다.
MSVC(vcvars) / emsdk / JDK 위치는 스크립트가 알아서 찾습니다.

| 하는 일 | Windows | POSIX |
|---|---|---|
| 타겟 하나 빌드 | `scripts\build.bat <target> [Debug\|Release]` | `scripts/build.sh <target> [Debug\|Release]` |
| 전부 빌드 + 요약 | `scripts\build_all.bat [Debug\|Release]` | `scripts/build_all.sh [Debug\|Release]` |
| 타겟 하나 실행 | `scripts\run.bat <target> [Debug\|Release]` | `scripts/run.sh <target> [Debug\|Release]` |

타겟 이름은 `<플랫폼>-<백엔드>`입니다. 호스트 플랫폼 접두사는 생략할 수 있습니다.

```
win-vulkan  win-d3d11  win-d3d12  win-gl3      (windows)
linux-vulkan  linux-gl3                        (linux)
web-webgl  web-webgpu                          (web)
android-vulkan  android-gles3                  (android)
```

```
scripts\build.bat vulkan          # == build.bat win-vulkan Debug
scripts\run.bat web-webgpu        # 로컬 서버를 띄우고 브라우저를 엽니다
scripts\run.bat android-gles3     # adb install + am start + logcat -s yerm
scripts\build_all.bat Release
```

인자 없이 실행하면 타겟 목록을 출력합니다. `build_all`은 실패한 타겟이 있어도 나머지를
계속 시도하고, 마지막에 성공/실패를 요약한 뒤 0이 아닌 코드로 끝냅니다.

`.bat`은 **탐색기에서 더블클릭해 실행한 경우에만** 끝에서 멈춥니다(결과를 읽을 수 있게).
이미 열린 콘솔에서 부르거나 `build_all`이 `build`를 반복 호출할 때는 멈추지 않습니다.
어떤 경우에도 멈추지 않게 하려면 `YR_NO_PAUSE`를 설정하십시오.

```
set YR_NO_PAUSE=1
```

`.bat`은 시작할 때 `chcp 65001`로 콘솔을 UTF-8로 바꾸고(하위 도구 출력이 깨지지 않도록)
끝에서 원래 코드 페이지로 되돌립니다. 작업 디렉터리도 리포 루트로 옮기므로 탐색기에서
더블클릭해도 동작합니다.

> **`.bat`은 순수 ASCII로 유지하십시오.** cmd는 배치 파일을 바이트 오프셋으로 한 줄씩
> 읽는데, 파일 중간에서 코드 페이지가 바뀌면 그 위치 계산이 어긋납니다. 파일에 멀티바이트
> 문자가 있으면 뒷부분의 줄이 잘려서 그 조각이 명령으로 실행됩니다. 한글 설명은 이 문서에
> 둡니다. `.sh`는 해당 없습니다.

## 소스 추가

**컴파일되는 파일은 손으로 적습니다. 헤더는 자동으로 걷습니다.**

각 디렉터리의 `sources.cmake`에 `.cpp`를 나열합니다.

```cmake
# src/gfx/vulkan/sources.cmake
set(YR_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/yr_gfx_vulkan.cpp
)
```

헤더(`.h` `.hpp` `.inl`)는 `file(GLOB_RECURSE ... CONFIGURE_DEPENDS)`로 자동입니다. IDE
표시용일 뿐 빌드 결과에 영향이 없으므로, 제너레이터가 `CONFIGURE_DEPENDS`를 지원하지
않아도 문제가 되지 않습니다.

### 왜 소스를 자동으로 걷지 않는가

**트리에 있지만 아직 빌드하지 않는 파일을 둘 수 있어야 하기 때문입니다.** 옛 구현 옆에 새
구현을 쌓으면서 프로그램이 도는 상태를 유지하는 것이 이 프로젝트의 작업 방식인데, 소스를
글롭하면 그게 불가능합니다. 같은 심볼을 정의하는 파일 둘이 한 타겟에 들어가면 정적
라이브러리에서는 링크 에러조차 나지 않고 **`LNK4006` 경고와 함께 한쪽이 조용히 이깁니다.**

그 밖에:

- 빌드 대상 변경이 diff에 남습니다. 커밋만 보면 무엇이 빌드되는지 알 수 있습니다.
- 같은 커밋이면 워킹 트리 상태와 무관하게 같은 결과가 나옵니다. 머지 잔해(`.orig`)나
  커밋하지 않은 실험 파일이 빌드에 섞이지 않습니다.
- `CONFIGURE_DEPENDS`는 CMake 문서가 모든 제너레이터에서 보장되지 않는다고 명시합니다.
  이 리포는 제너레이터를 고정하지 않으므로 그 위험을 지지 않는 편이 낫습니다.
- 파일별 속성(플래그, PCH 제외 등)을 걸기 쉽습니다.

대신 파일 추가마다 `sources.cmake`를 열어야 하고, 빠뜨리면 링크 에러가 납니다. 목록을
코드 옆에 두어 편집 거리를 줄이고, 브랜치 간 충돌을 파일 단위로 국소화했습니다.

### 그 밖의 등록

백엔드 디렉터리 **바깥**의 파일을 붙일 때만 [src/CMakeLists.txt](src/CMakeLists.txt)에 씁니다.

```cmake
yr_gfx_add_sources(vulkan gfx/shared/foo.cpp gfx/shared/bar.cpp)
```

새 백엔드는 디렉터리와 `sources.cmake`를 만들고 한 줄 추가합니다.

```cmake
yr_add_backend(metal API METAL DIR gfx/metal LINK yr::metal)
```

`src/core/yr_config.h`의 백엔드 개수 검사 목록에도 `YR_USE_METAL`을 더해야 합니다.

## 빌드

**프리셋은 제너레이터를 지정하지 않습니다.** CMake가 그 머신의 기본 빌드 도구를 고릅니다 —
Visual Studio가 있으면 솔루션, 리눅스면 Makefile 식으로. 다른 걸 쓰려면 `CMAKE_GENERATOR`
환경 변수나 `-G`로 덮어쓰면 됩니다. 리포 쪽에 도구 이름이 박혀 있지 않습니다.
다만 `scripts/build.bat`·`build.sh`가 빌드 폴더를 처음 구성할 때는, `CMAKE_GENERATOR`가 없고 PATH에
`ninja`가 있으면 `-G Ninja`를 붙입니다(Visual Studio가 함께 배포하는 것을 vcvars가 PATH에 넣음).
개발자 명령 프롬프트의 기본값인 NMake Makefiles는 한 파일씩 직렬로 짓기 때문입니다(yerm_vulkan 처음부터 114초 대 Ninja 20초).
ninja가 없으면 CMake의 선택 그대로 갑니다. 이미 구성한 폴더는 처음 제너레이터를 유지하므로, 바꾸려면 그 폴더를 지우고 다시 구성합니다.

```bash
cmake --workflow --preset windows-debug
```

프리셋 이름은 `<플랫폼>-<config>`이고 configure/build/workflow 세 종류가 같은 이름을 씁니다.

```
windows-debug  windows-release
linux-debug    linux-release
web-debug      web-release
```

```bash
cmake --preset windows-debug                 # configure만
cmake --build --preset windows-debug         # 빌드만
cmake --build build/windows-debug --config Debug --target yerm_vulkan   # 하나만
```

CMake 3.25 이상이 필요합니다 (workflow 프리셋).

### 단일 구성 / 다중 구성

config별로 configure 프리셋이 따로 있습니다. Makefile·Ninja 같은 단일 구성 제너레이터는
`CMAKE_BUILD_TYPE`으로, Visual Studio·Ninja Multi-Config 같은 다중 구성 제너레이터는
`--config`로 각각 올바르게 동작합니다. 산출물 경로는 `$<CONFIG>`를 써서 어느 쪽이든
`bin/Debug`, `bin/Release`로 같습니다.

다중 구성 제너레이터를 쓰면 `build/windows-debug`와 `build/windows-release` 중 아무거나
하나만 열어 두 config를 다 빌드해도 됩니다.

### 예외: web

`web-*` 프리셋만 `Ninja`를 고정합니다. emcc는 Visual Studio 제너레이터로 구동할 수 없고,
Ninja는 emsdk가 함께 배포하기 때문입니다. `EMSDK` 환경 변수가 emsdk 루트를 가리켜야 합니다.

**emscripten 6.0.8 기준으로 검증했습니다.** 버전은 고정해서 쓰십시오.

```bash
emsdk install 6.0.8 && emsdk activate 6.0.8 --permanent
```

`--permanent` 없이 activate 하면 `EMSDK_PYTHON` / `EMSDK_NODE`가 옛 값에 남아 emcc가
엉뚱한 파이썬으로 실행됩니다.

`build/web-<config>/bin/<Config>`를 HTTP로 서빙해서 엽니다. `file://`로는 동작하지 않습니다.
`scripts\run.bat web-webgl`이 그것까지 해 줍니다.

### 컴파일러 환경 (Windows)

Makefile·Ninja 계열 제너레이터는 컴파일러가 PATH에 있어야 합니다. 개발자 명령 프롬프트에서
실행하거나 `scripts\build.bat`을 쓰십시오(vcvars를 찾아서 부릅니다). Visual Studio
제너레이터는 이 과정이 필요 없습니다.

```
scripts\build.bat vulkan
scripts\run.bat vulkan
```

콘솔 모드는 `-DYERM_USE_CONSOLE=OFF`로 끕니다. Windows에서는 서브시스템이 GUI로 바뀌고
(진입점은 `main()` 유지), 그 외 데스크톱에서는 `YR_NO_CONSOLE` 정의만 붙습니다.

### Linux

```bash
cmake --workflow --preset linux-debug
```

Vulkan 로더는 시스템 것을 먼저 찾고, 없으면 `externals/vulkan/libvulkan.so`로 떨어집니다.

### Android

```
cd android && ./gradlew assembleVulkanDebug assembleGles3Debug
```

JDK 17이 필요합니다. `android/app/build.gradle`이 리포 루트의 `CMakeLists.txt`를 직접
가리키므로, 안드로이드 전용 빌드 규칙이 따로 존재하지 않습니다. 어느 백엔드를 만들지는
product flavor(`vulkan` / `gles3`)가 `-DYERM_ANDROID_BACKEND=`로 넘깁니다. 제너레이터는
Android Gradle Plugin이 정합니다.

모듈 옵션 같은 CMake 옵션은 `-Pyrcmake="YERM_AUDIO=OFF;YERM_LIGHT2D=OFF"` 처럼 이름=값을 `;` 로 이어 넘깁니다
(모듈 목록은 쉼표로: `-Pyrcmake="YERM_MODULES=MIN2D,AUDIO"`).

## 앱 리포에서 서브모듈로 (spec-50 SM)

새 앱은 이 리포가 아니라 앱 리포에서 짓습니다. 앱 리포가 최상위이고 이 엔진을 `engine/` 서브모듈로 물어
`add_subdirectory(engine)` 합니다. 견본은 앱 모음 리포 yerm_apps(`apps/<앱>/`, `scripts/build.bat`, README)입니다.

- 서브모듈로 들어가면 엔진의 시험·샘플·툴 대상과 기본 앱 `yerm_<백엔드>` 은 만들지 않습니다(`YERM_ENGINE_TARGETS`, 최상위면 ON).
- 앱은 `yr_add_app(<이름> SOURCES … [ASSETS <폴더>] [SHADERS <묶음…>] [PACKS <팩…>] [BACKENDS …])`(`cmake/YrApp.cmake`)로 만들고,
  앱 소스가 `yr::app::windowOptions`·`start`·`exitCode`(`src/core/yr_app_entry.h`)를 정의합니다. 셰이더·팩·텍스처는 앱 폴더 기준
  경로로 `yr_add_shaders`·`yr_add_pack` 등을 불러 앱 리포 빌드 폴더에 굽습니다. 엔진 루트는 `YERM_ROOT`.
- 쓰지 않는 엔진 모듈은 `YERM_MODULES` 에 켤 것만 적어 뺍니다(예: `-DYERM_MODULES="MIN2D;AUDIO"` 또는 `add_subdirectory(engine)` 앞의
  `set`). 프리셋은 `MIN2D`(모두 끔)·`BASE3D`(텍스처 압축 변환·오디오)·`ALL`, 모듈 이름은 최상위 `CMakeLists.txt` 의 모듈 옵션에서
  `YERM_` 을 뺀 것(`GLTF_IMPORT`·`PHYSICS2D`·`PHYSICS3D`·`TEXTURE_TRANSCODE`·`AUDIO`·`LIGHT2D`·`LIGHT3D_ADVANCED`·`SCRIPT_RUNTIME`·`EFFECT`·`VOICE`·`HAIR`)입니다. 비우면 옵션마다 정합니다(기본 모두 켬).
  툴의 게임 내보내기는 `project.yrproject` 의 `"export": { "modules": ["MIN2D", "AUDIO"] }` 를 씁니다.
- 호스트 도구는 앱 리포마다 짓지 않고 전역 폴더 `YERM_TOOLS_DIR`(기본 `%USERPROFILE%\.yerm\tools`)의
  `<도구>/<해시>/bin` 을 나눠 씁니다(`cmake/YrTools.cmake`). 해시는 도구가 실제로 읽은 엔진 파일 목록(`inputs.txt`)으로 정하므로
  엔진 커밋이 달라도 도구 입력이 같으면 같은 판입니다. 빠진 판은 `scripts/tools.bat`(·`tools.sh`)이 짓습니다 — 구성이 없는 도구를
  알리고 멈추면 이것을 부르십시오. 최상위로 지을 때는 지금처럼 `build/tools/` 를 씁니다.
- android 는 앱마다 이 `android/` 를 틀로 복사합니다(앱 id·이름만 바꿈). 액티비티 Java·`assets/` 는 엔진 것을 참조합니다 —
  네이티브가 JNI 이름 `Java_onart_yermplus_MainActivity_*` 로 부르므로 클래스 이름은 그대로 둡니다.
- GPU 자원은 `Graphics::isDeviceReady()` 가 참이 된 뒤 만듭니다(WebGPU 는 장치가 비동기로 와서 `start` 때는 아직 없음).

## 디렉터리

```
cmake/          YrPlatform(플랫폼 판별·공통 옵션) / YrExternals(의존성 래핑) / YrBackend(백엔드 정의) / YrShaders(셰이더 굽기)
src/core/       플랫폼·백엔드 공통. 백엔드마다 재컴파일됩니다.
src/gfx/        백엔드 구현. 한 디렉터리가 정적 라이브러리 하나입니다.
src/platform/   진입점. desktop / web / android.
src/shaders/    셰이더 원본(Vulkan GLSL), 공용 include, 구운 컨테이너 형식(yr_shader_format.h)과 읽기(yr_shader_blob).
tools/yr_shaderc/  셰이더 굽는 호스트 도구. 엔진과 따로 구성합니다.
tools/yr_imgcmp/   GPU 시험 이미지(.yrimg) 비교 호스트 도구.
tools/yr_pack/     애셋 팩(.yrpack) 굽는 호스트 도구(cmake/YrPacks.cmake 의 yr_add_pack).
tools/ktx/         KTX2 텍스처 굽는 호스트 도구. KTX-Software(고정 판)를 빌드 때 한 번 내려받아 ktx 만 빌드합니다
                   (cmake/YrTextures.cmake 의 yr_add_textures). 런타임 KTX2 읽기는 src/core/yr_ktx2.*.
tools/yr_gltf/     glTF·glb → 메시·머티리얼 속성 표·모델·KTX2 + yr_pack 목록 줄을 굽는 호스트 도구(사용법은 yr_gltf.cpp 머리).
tests/gpu/      GPU 시험 틀과 장면 블록(시험 앱 yerm_gputest_<백엔드>).
externals/      벤더링된 의존성.
android/        gradle 프로젝트.
```

## 셰이더

원본은 `src/shaders/` 의 Vulkan GLSL(`#version 450`, 텍스처·샘플러 분리형)이고, 도구 `yr_shaderc` 가
원본 하나를 컨테이너 `.yrsh` 하나로 굽습니다. 컨테이너에는 레이아웃(세트별 타입별 개수, 타이트 팩)과
대상별 블롭(SPIR-V, GLSL 400, ESSL 300, DXBC, DXIL, WGSL)이 들어 있고, 임베드 헤더(`<이름>_yrsh.h`)와
asset 파일이 같은 바이트입니다. 플랫폼마다 필요한 블롭만 굽습니다(windows: spirv·glsl·dxbc·dxil,
linux: spirv·glsl, android: spirv 또는 essl, web: essl·wgsl).

도구는 호스트 실행 파일이라 웹·android 교차 빌드 안에서 만들 수 없습니다. `scripts/build.bat`·`build.sh`
는 어느 타겟이든 먼저 `build/tools/yr_shaderc` 를 빌드합니다(처음 몇 분, 그 뒤는 바뀐 것만). Android
Studio 나 `cmake --preset` 로 직접 빌드할 때는 도구를 먼저 빌드하십시오. 없으면 구성 단계에서 멈춥니다.

```bash
cmake -S tools/yr_shaderc -B build/tools/yr_shaderc -G Ninja
cmake --build build/tools/yr_shaderc
build/tools/yr_shaderc/bin/yr_shaderc --info build/windows-debug/yr_test_shaders/test/basic.vert.yrsh
```

원본 작성 규칙(바인딩 번호, 동적 UBO 매크로, `#pragma yr_backends`)은
[src/shaders/include/yr_shader.glsl](src/shaders/include/yr_shader.glsl) 머리 주석에 있습니다.

## GPU 시험

`tests/gpu/` 의 장면 블록을 오프스크린 패스에 그리고, 정한 프레임을 읽기(`Graphics::readback`)로 받아
원시 이미지(`.yrimg`)와 PNG 로 씁니다. 창은 열지만 화면 노드는 돌리지 않습니다. 시험 앱은 백엔드마다
`yerm_gputest_<백엔드>`이고 `scripts/build.bat` 의 빌드에는 들어가지 않습니다.

```
cmake --build build/windows-debug --target yerm_gputest_vulkan yerm_gputest_d3d11 yerm_gputest_d3d12 yerm_gputest_gl3
build\windows-debug\bin\Debug\yerm_gputest_vulkan.exe --list
build\windows-debug\bin\Debug\yerm_gputest_vulkan.exe --block shadow --size 640x360 --frames 6 --out .
scripts\gputest.bat shadow 640x360 6     # 백엔드마다 두 번 → 결정성 + Vulkan 대비 비교(build/gputest/)
```

웹과 android 는 같은 블록을 각자의 배관으로 돌립니다. 같은 블록·크기의 PC Vulkan 결과가 `build/gputest/` 에 있으면 그것과도 비교합니다.

```
cmake --build build/web-debug --target yerm_gputest_webgl yerm_gputest_webgpu
scripts\gputest_web.bat shadow 640x360 6      # 로컬 서버(scripts/gputest_server.py)가 페이지를 열고 POST 로 받음. 탭을 앞에 두십시오
android\gradlew.bat -p android assembleVulkanDebug assembleGles3Debug -Pyrgputest
scripts\gputest_android.bat shadow 640x360 6  # adb install → am start(--es yr_args) → 결과 파일 pull. 화면 잠금을 푸십시오
```

`-Pyrgputest` 는 패키지 `onart.yermplus.gputest`(본 앱과 따로 설치)를 `android/app/build-gputest/` 에 만듭니다.

종료 코드는 0 성공, 1 틀 실패(인자·생성·읽기), 2 블록 자기 검사 실패입니다. 블록 등록·명령줄 규칙은
[tests/gpu/yr_gputest.h](tests/gpu/yr_gputest.h) 머리 주석, 비교 도구 `tools/yr_imgcmp` 의 옵션(`--tol`·`--allow`·`--diff`)은
그 소스 머리 주석에 있습니다. 기준 이미지는 저장소에 두지 않고 같은 실행의 Vulkan 결과와 비교합니다.

## externals

**의존성은 원칙적으로 소스를 리포에 포함합니다.** 특별한 이유가 없으면 벤더링합니다.

지금 유일한 예외가 WebGPU입니다. 웹 빌드는 어차피 emsdk 설치본에 묶여 있어서, 바인딩만
따로 벤더링해 봐야 emcc 버전과 어긋나기만 합니다. 그래서 emscripten 포트로 받습니다.

기존 YERM 리포에서 필요한 것만 가져왔습니다.

| 디렉터리        | 내용                                            |
|-----------------|-------------------------------------------------|
| `glfw`          | 3.3.4 풀소스. windows / linux 창 생성           |
| `glad`          | OpenGL 4.0 코어 로더                            |
| `vulkan`        | 헤더 1.3.204 + `vulkan-1.lib` / `libvulkan.so`. C++ 바인딩(`.hpp`)은 제외 |
| `glslang`       | vulkan-sdk-1.4.363.0. 셰이더 도구 전용(GLSL → SPIR-V). 테스트 제외 |
| `spirv-headers` | vulkan-sdk-1.4.363.0 |
| `spirv-tools`   | vulkan-sdk-1.4.363.0. 셰이더 도구 전용(검증, Tint 의 SPIR-V 읽기). 테스트 제외. 빌드에 Python 3 필요 |
| `spirv-cross`   | vulkan-sdk-1.4.363.0. 셰이더 도구 전용(반영, GLSL·HLSL 쓰기). MSL·C API·CLI·테스트 제외 |
| `tint`          | Dawn chromium/8110(4a4e5d06e909)의 `src/tint`·`src/utils`·`include/tint`(+ `LICENSE`·`AUTHORS`). 셰이더 도구 전용(SPIR-V → WGSL). 테스트 제외. abseil 대신 `tools/yr_shaderc/shim` |
| `zstd`          | v1.5.7 릴리스 tar.gz 의 `lib/common`·`compress`·`decompress` + 머리 셋, `LICENSE`. 런타임은 풀기만(애셋 팩 영역), 압축은 팩 도구 |
| `lz4`           | v1.10.0 릴리스 tar.gz 의 `lz4.c`·`lz4.h`·`lz4hc.c`·`lz4hc.h`, `LICENSE`. 런타임은 `lz4.c`(풀기), `lz4hc` 는 팩 도구 |
| `cgltf`         | v1.15 태그 tar.gz(sha256 84e35209…)의 `cgltf.h`, `LICENSE`(MIT). glTF 가져오기 도구 전용 |
| `meshoptimizer` | v1.3 태그 tar.gz(sha256 ca4f47d4…)의 `src/` 전부, `LICENSE.md`(MIT). glTF 가져오기 도구 전용 |
| `mikktspace`    | 릴리스가 없어 master 3e895b4(2020-03-25) tar.gz(sha256 aeba65dd…)의 `mikktspace.c`·`.h`(zlib, 머리에 조건). glTF 가져오기 도구 전용 |
| `magic_enum`    | v0.9.8 태그의 `include/magic_enum/magic_enum.hpp`(sha256 5130d883…)·`LICENSE`(MIT). Debug Parameter 의 enum 드롭다운 이름(yr_debug_param_enum.h 만 넣음) |
| `box2d`         | v3.2.0 태그 zip(sha256 ed94013e…)의 `include/`·`src/`·`LICENSE`(MIT)·최상위 `CMakeLists.txt`. 2D 물리(spec-52 PH, 옵션 `YERM_PHYSICS2D`). 원본 CMake 를 `add_subdirectory`, 고치지 않음 |
| `jolt`          | v5.7.0 태그 zip(커밋 cf16769b, sha256 e98f1c5b…)의 `Jolt/`·`Build/`·`LICENSE`(MIT). 3D 물리(spec-59 PJ, 옵션 `YERM_PHYSICS3D`). 원본 `Build/CMakeLists.txt` 를 `add_subdirectory`, 고치지 않음 |

셰이더 도구 전용 다섯과 glTF 도구 전용 셋은 엔진에 링크되지 않습니다. D3D 블롭은 Windows SDK 의 FXC·DXC 를 씁니다(벤더링 안 함).

WebGPU는 벤더링하지 않습니다. emscripten 포트를 씁니다.

```cmake
target_compile_options(yr_emdawnwebgpu INTERFACE --use-port=emdawnwebgpu)
target_link_options(yr_emdawnwebgpu    INTERFACE --use-port=emdawnwebgpu)
```

Dawn이 배포하는 `emdawnwebgpu` 패키지를 emcc가 받아서 캐시하고, 표준 `webgpu.h`
(webgpu-native 헤더)를 제공합니다. 나중에 데스크톱 WebGPU 백엔드를 붙이면 같은 C API를
쓰게 됩니다.

> 예전에는 `wasm_webgpu`(독자 API)를 벤더링했는데 걷어냈습니다. 그 헤더가
> `#pragma clang diagnostic error "-Wpadded"`로 자기 구조체 레이아웃을 ABI 계약으로
> 못 박아 두는데, 최신 clang에서 그 가정이 깨져 컴파일이 통과하지 못합니다.
