// ----------------------------------------------------------------------------------------------
// AndroidApp.cpp -- shared access to the NativeActivity android_app state.
//
// Android-only (compiled by Linux/CMakeLists.txt only when ANDROID). Holds the
// single android_app pointer set by android_main() and hands it out to the
// subsystems that need it (FileIO, WinSystemAndroid, Debug). The pointer is
// owned by the glue/activity, never by this file.
// ----------------------------------------------------------------------------------------------
#include "AndroidApp.h"

#if defined(PLATFORM_ANDROID)
    #include <android/asset_manager.h>
    #include <unistd.h>
    #include <dlfcn.h>
    #include <cmath>
    #include <jni.h>
    #include <filesystem>
    #include <fstream>
    #include <set>
    #include <vector>
#endif

#if defined(PLATFORM_ANDROID)

namespace
{
// Set once by android_main(); valid until the activity is destroyed.
struct android_app* s_androidApp = nullptr;
} // namespace

namespace AndroidApp
{

void SetApp(struct android_app* app)
{
    s_androidApp = app;
}

struct android_app* GetApp()
{
    return s_androidApp;
}

AAssetManager* GetAssetManager()
{
    if (!s_androidApp || !s_androidApp->activity)
        return nullptr;
    return s_androidApp->activity->assetManager;
}

std::string GetInternalDataPath()
{
    if (!s_androidApp || !s_androidApp->activity || !s_androidApp->activity->internalDataPath)
        return std::string();
    return std::string(s_androidApp->activity->internalDataPath);
}

ANativeWindow* GetNativeWindow()
{
    if (!s_androidApp)
        return nullptr;
    return s_androidApp->window;
}

bool InstallAssets(const std::function<void()>& keepAlive)
{
    AAssetManager* manager = GetAssetManager();
    const std::string home = GetInternalDataPath();
    if (!manager || home.empty() || chdir(home.c_str()) != 0) return false;

    // The manifest: one "<size> <relative path>" line per packaged file.
    AAsset* list = AAssetManager_open(manager, "cpge_assets.txt", AASSET_MODE_BUFFER);
    if (!list) return false;
    std::string manifest(static_cast<size_t>(AAsset_getLength64(list)), '\0');
    const int got = manifest.empty() ? 0 : AAsset_read(list, &manifest[0], manifest.size());
    AAsset_close(list);
    if (got != static_cast<int>(manifest.size())) return false;

    std::set<std::string> installed;                    // the lines of the previous successful install
    {
        std::ifstream old(".cpge_assets");
        for (std::string line; std::getline(old, line); ) installed.insert(line);
    }

    std::vector<char> buffer(256 * 1024);
    bool ok = true;
    for (size_t at = 0; at < manifest.size(); )
    {
        size_t end = manifest.find('\n', at);
        if (end == std::string::npos) end = manifest.size();
        const std::string line = manifest.substr(at, end - at);
        at = end + 1;
        const size_t space = line.find(' ');
        if (space == std::string::npos) continue;
        const std::string name = line.substr(space + 1);
        const std::filesystem::path target = std::filesystem::path("Assets") / name;
        std::error_code error;
        if (installed.count(line) && std::filesystem::exists(target, error)) continue;

        if (keepAlive) keepAlive();
        AAsset* in = AAssetManager_open(manager, name.c_str(), AASSET_MODE_STREAMING);
        if (!in) { ok = false; continue; }
        std::filesystem::create_directories(target.parent_path(), error);
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        int n = 0;
        while (out && (n = AAsset_read(in, buffer.data(), buffer.size())) > 0) out.write(buffer.data(), n);
        AAsset_close(in);
        out.close();
        if (n < 0 || !out) { ok = false; std::filesystem::remove(target, error); }
    }

    // Record the manifest only after a complete install, so a failed one is retried.
    if (ok) std::ofstream(".cpge_assets", std::ios::binary | std::ios::trunc) << manifest;
    return ok;
}

std::vector<DisplayModeInfo> GetDisplayModes()
{
    std::vector<DisplayModeInfo> modes;
    if (!s_androidApp || !s_androidApp->activity || !s_androidApp->activity->vm)
        return modes;
    JavaVM* vm = s_androidApp->activity->vm;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK)
    {
        if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env)
            return modes;
        attached = true;
    }
    // activity.getWindowManager().getDefaultDisplay().getSupportedModes() — system classes only.  The local frame frees
    // every reference even on a thread that stays attached.
    if (env->PushLocalFrame(64) == 0)
    {
        auto call = [env](jobject object, const char* name, const char* signature) -> jobject
        {
            if (!object) return nullptr;
            jmethodID method = env->GetMethodID(env->GetObjectClass(object), name, signature);
            jobject result = method ? env->CallObjectMethod(object, method) : nullptr;
            if (env->ExceptionCheck()) { env->ExceptionClear(); return nullptr; }
            return result;
        };
        jobject manager = call(s_androidApp->activity->clazz, "getWindowManager", "()Landroid/view/WindowManager;");
        jobject display = call(manager, "getDefaultDisplay", "()Landroid/view/Display;");
        jobjectArray list = static_cast<jobjectArray>(call(display, "getSupportedModes", "()[Landroid/view/Display$Mode;"));
        const jsize count = list ? env->GetArrayLength(list) : 0;
        for (jsize i = 0; i < count; ++i)
        {
            jobject mode = env->GetObjectArrayElement(list, i);
            if (!mode) continue;
            jclass type = env->GetObjectClass(mode);
            jmethodID width = env->GetMethodID(type, "getPhysicalWidth", "()I");
            jmethodID height = env->GetMethodID(type, "getPhysicalHeight", "()I");
            jmethodID rate = env->GetMethodID(type, "getRefreshRate", "()F");
            if (width && height && rate)
                modes.push_back({ env->CallIntMethod(mode, width), env->CallIntMethod(mode, height),
                                  static_cast<int>(std::lround(env->CallFloatMethod(mode, rate))) });
            env->DeleteLocalRef(type);
            env->DeleteLocalRef(mode);
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
    if (attached)
        vm->DetachCurrentThread();
    return modes;
}

void SetFrameRate(float hz)
{
    // ANativeWindow_setFrameRate is API 30; the build targets 26, so it is looked up at run time.
    using SetFrameRateFn = int32_t (*)(ANativeWindow*, float, int8_t);
    static const SetFrameRateFn function = []() -> SetFrameRateFn
    {
        void* library = dlopen("libandroid.so", RTLD_NOW);
        return library ? reinterpret_cast<SetFrameRateFn>(dlsym(library, "ANativeWindow_setFrameRate")) : nullptr;
    }();
    ANativeWindow* window = GetNativeWindow();
    if (function && window && hz > 0.0f)
        function(window, hz, 0);                // 0 = default compatibility
}

} // namespace AndroidApp

#endif // PLATFORM_ANDROID
