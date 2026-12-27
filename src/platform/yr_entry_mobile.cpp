#include <game-activity/native_app_glue/android_native_app_glue.h>

#include "../core/yr_app.h"
#include "yr_storage.h"

#if defined(YR_GPU_TEST) || defined(YR_LIGHTLAB) || defined(YR_VECTRACE) || defined(YR_LINEWARP) || defined(YR_PLATFORMER) || defined(YR_ROOM3D) || defined(YR_HAIRBOARD)
#include <sys/stat.h>
#include "../core/yr_string.h"
#include "../core/yr_array.h"
#endif

namespace yr
{
    void setAndroidApp(void*);
    bool beginAndroidMain(void*);   // yr_gui_mobile.cpp
    void endAndroidMain(void*);
} // namespace yr

#if defined(YR_GPU_TEST) || defined(YR_LIGHTLAB) || defined(YR_VECTRACE) || defined(YR_LINEWARP) || defined(YR_PLATFORMER) || defined(YR_ROOM3D) || defined(YR_HAIRBOARD)
namespace {
    /// GPU 시험 앱(spec-04n G8d)·라이팅 실험장(spec-27 ④c): 인텐트 extra 문자열 yr_args(`am start ... --es yr_args '...'`)를 JNI 로 읽습니다.
    /// 없으면 빈 문자열.
    yr::String intentArgs(android_app* app) {
        yr::String out;
        GameActivity* act = app->activity;
        JNIEnv* env = nullptr;
        if(act->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) { return out; }
        jclass cls = env->GetObjectClass(act->javaGameActivity);
        jmethodID getIntent = env->GetMethodID(cls, "getIntent", "()Landroid/content/Intent;");
        jobject intent = getIntent ? env->CallObjectMethod(act->javaGameActivity, getIntent) : nullptr;
        if(intent) {
            jclass ic = env->GetObjectClass(intent);
            jmethodID getStringExtra = env->GetMethodID(ic, "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;");
            jstring key = env->NewStringUTF("yr_args");
            jstring v = getStringExtra ? static_cast<jstring>(env->CallObjectMethod(intent, getStringExtra, key)) : nullptr;
            if(v) {
                const char* s = env->GetStringUTFChars(v, nullptr);
                if(s) { out = s; env->ReleaseStringUTFChars(v, s); }
                env->DeleteLocalRef(v);
            }
            env->DeleteLocalRef(key);
            env->DeleteLocalRef(ic);
            env->DeleteLocalRef(intent);
        }
        env->DeleteLocalRef(cls);
        if(env->ExceptionCheck()) { env->ExceptionClear(); }
        act->vm->DetachCurrentThread();
        return out;
    }
}
#endif

// GameActivity의 native_app_glue가 이 함수를 호출합니다.
// 로드할 .so 이름은 매니페스트의 android.app.lib_name이 결정하고, 그 값은
// gradle product flavor(vulkan / gles3)가 채웁니다.
//
// 글루의 UI 스레드는 수명 명령(시작·멈춤·표면·파괴)을 보낼 때마다 이 스레드가 처리하기를 끝없이 기다립니다. 그래서 액티비티가 파괴되기
// 전에 이 함수가 끝나면 화면이 멈춥니다(ANR). 앱의 앞뒤를 beginAndroidMain·endAndroidMain 이 지킵니다(yr_gui_mobile.cpp).
extern "C" void android_main(android_app* app) {
    if(!yr::beginAndroidMain(app)) return;
    yr::setAndroidApp(app);
    yr::detail::setStorageAndroidApp(app);   // 앱 쓰기 폴더(spec-55 ST)
#if defined(YR_GPU_TEST) || defined(YR_LIGHTLAB) || defined(YR_VECTRACE) || defined(YR_LINEWARP) || defined(YR_PLATFORMER) || defined(YR_ROOM3D) || defined(YR_HAIRBOARD)
    // 인자는 yr_args 를 공백으로 자른 것. GPU 시험은 --out 이 없으면 앱 외부 파일 폴더의 gputest/(adb pull 로 가져감)를 줍니다.
#   ifdef YR_GPU_TEST
    yr::Array<yr::String> words{ "yerm_gputest" };
#   elif defined(YR_LIGHTLAB)
    yr::Array<yr::String> words{ "yerm_lightlab" };
#   elif defined(YR_VECTRACE)
    yr::Array<yr::String> words{ "yerm_vectrace" };
#   elif defined(YR_LINEWARP)
    yr::Array<yr::String> words{ "yerm_linewarp" };
#   else
    yr::Array<yr::String> words{ "yerm_platformer" };
#   endif
    const yr::String s = intentArgs(app);
    bool hasOut = false;
    for(size_t i = 0; i < s.size();) {
        while(i < s.size() && s[i] == ' ') { ++i; }
        size_t j = i;
        while(j < s.size() && s[j] != ' ') { ++j; }
        if(j > i) { words.pushBack(s.substr(i, j - i)); hasOut = hasOut || words.back() == "--out"; }
        i = j;
    }
#   ifdef YR_GPU_TEST
    if(!hasOut && app->activity->externalDataPath) {
        const yr::String dir = yr::String(app->activity->externalDataPath) + "/gputest";
        mkdir(app->activity->externalDataPath, 0770);
        mkdir(dir.cStr(), 0770);
        words.pushBack("--out");
        words.pushBack(dir.clone());
    }
#   else
    (void)hasOut;
#   endif
    yr::Array<char*> argv;
    for(yr::String& w : words) { argv.pushBack(&w[0]); }
    yr::Context::appMain(int(argv.size()), argv.data());
#else
    yr::Context::appMain(0, nullptr);
#endif
    yr::endAndroidMain(app);
}
