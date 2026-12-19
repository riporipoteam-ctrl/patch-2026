// Shared main-thread lifetime and scheduling boundary for optional UI features.
namespace Themes {
    namespace Ultra {
        static void ForceUltraPump();
    }
}
namespace UiRuntime {
    using namespace Themes;
    static void (*clearUi)() = nullptr;
    static void (*clearUltra)() = nullptr;
    static void (*pumpUi)() = nullptr;
    static void (*pumpUltra)() = nullptr;
    static bool active = false, faulted = false, pumping = false;
    static ULONGLONG resumeAt = 0;
    static DWORD ownerThread = 0;
    static void *allocHandle = nullptr, *freeHandle = nullptr;
    struct Root {
        void* object;
        uintptr_t handle;
    };
    static std::vector<Root> roots;
    static std::wstring IniPath() {
        wchar_t path[MAX_PATH]{};
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&IniPath), &module)) {
            return L"";
        }
        DWORD n = GetModuleFileNameW(module, path, MAX_PATH);
        if (!n || n >= MAX_PATH) {
            return L"";
        }
        std::wstring result(path, n);
        size_t slash = result.find_last_of(L"\\/");
        return slash == std::wstring::npos ? L"" : result.substr(0, slash + 1) + L"2026patch.ini";
    }
    static bool Disabled(const wchar_t* name) {
        wchar_t value[8]{};
        DWORD n = GetEnvironmentVariableW(name, value, 8);
        return n == 1 && value[0] == L'1';
    }
    static bool OnOwnerThread() {
        return ownerThread && GetCurrentThreadId() == ownerThread;
    }
    static bool Focused() {
        if (!OnOwnerThread()) {
            return false;
        }
        HWND window = GetForegroundWindow();
        DWORD process = 0;
        if (!window || IsIconic(window)) {
            return false;
        }
        GetWindowThreadProcessId(window, &process);
        return process == GetCurrentProcessId();
    }
    static bool Ready() {
        return active && !faulted && Focused() && GetTickCount64() >= resumeAt;
    }
    // Strong GCHandles keep managed wrappers valid until our explicit reset.
    // Alive() alone only checks native destruction; it cannot validate freed GC memory.
    // Metadata resolution is fail-closed: never fall back to unrooted cached pointers.
    static bool Remember(void* object) {
        if (!object || !active || faulted || !allocHandle) {
            return false;
        }
        for (const auto& root : roots) {
            if (root.object == object) {
                return true;
            }
        }
        if (roots.size() >= 256) {
            return false;
        }
        bool ok = false;
        void* boxed = Call(allocHandle, nullptr, {object}, &ok);
        uintptr_t handle = ok ? Unbox<uintptr_t>(boxed, 0) : 0;
        if (!handle) {
            return false;
        }
        roots.push_back({object, handle});
        return true;
    }
    static void Release(uintptr_t* handle) {
        __try {
            Call(freeHandle, handle, {});
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            faulted = true;
        }
    }
    static void Reset() {
        // Clear every consumer BEFORE releasing its roots, including fault paths.
        if (clearUi) {
            clearUi();
        }
        if (clearUltra) {
            clearUltra();
        }
        for (auto& root : roots) {
            Release(&root.handle);
        }
        roots.clear();
        resumeAt = GetTickCount64() + 2000;
    }
    static void Fault() {
        faulted = true;
        Reset();
        Log("[UiRuntime] fault: caches cleared; optional UI/Ultra disabled for this process");
    }
    // Unity Scene is one int32 handle passed by value; hidden MethodInfo is second.
    static void (*sceneUnloadedOriginal)(int32_t, void*) = nullptr;
    static void SceneUnloaded(int32_t scene, void* method) {
        __try {
            if (radioSceneReset) {
                radioSceneReset(); // v1.1.68: drop Radio prop pointers before roots release
            }
            Reset();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            faulted = true;
        }
        sceneUnloadedOriginal(scene, method);
    }
    static void (*updateOriginal)(void*, void*) = nullptr;
    static void Update(void* instance, void* method) {
        updateOriginal(instance, method);
        if (pumping) {
            return;
        }
        // v1.1.68: the Radio pump must not depend on window focus or on the
        // optional graphics/UI path being healthy: low-end machines that fault
        // Ultra, VR/alt-tabbed windows and background clients still need the
        // radio stations and playback. Radio::Pump has its own SEH + throttle.
        if (radioPump) {
            __try {
                radioPump();
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }
        if (!Ready()) {
            return;
        }
        pumping = true;
        __try {
            if (pumpUltra) {
                pumpUltra();
            }
            Themes::Ultra::ForceUltraPump();
            if (pumpUi && Ready()) {
                pumpUi();
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Fault();
        }
        pumping = false;
    }
    static bool StartUnsafe() {
        if (codeSlot != 11) {
            Log("[UiRuntime] unsupported MethodInfo slot=%d; features disabled", codeSlot);
            return false;
        }
        ownerThread = GetCurrentThreadId();
        {
            void* corlib = Image("mscorlib");
            void* handle =
                corlib ? classFromName(corlib, "System.Runtime.InteropServices", "GCHandle") : nullptr;
            allocHandle = Method(handle, "Alloc", 1);
            freeHandle = Method(handle, "Free", 0);
            void* core = Image("UnityEngine.CoreModule");
            void* scenes =
                core ? classFromName(core, "UnityEngine.SceneManagement", "SceneManager") : nullptr;
            void* ui = Image("UnityEngine.UI");
            void* events = ui ? classFromName(ui, "UnityEngine.EventSystems", "EventSystem") : nullptr;
            if (!allocHandle || !freeHandle || IniPath().empty()) {
                Log("[UiRuntime] rooting/persistence unavailable; features disabled");
                return false;
            }
            if (!HookMethod(Method(scenes, "Internal_SceneUnloaded", 1),
                            reinterpret_cast<void*>(SceneUnloaded),
                            reinterpret_cast<void**>(&sceneUnloadedOriginal), "UI scene unload")) {
                return false;
            }
            if (!HookMethod(Method(events, "Update", 0), reinterpret_cast<void*>(Update),
                            reinterpret_cast<void**>(&updateOriginal), "UI EventSystem.Update")) {
                return false;
            }
            active = true;
            resumeAt = GetTickCount64() + 2000;
            Log("[UiRuntime] ready: owner=%lu; mutations require focus", ownerThread);
            return true;
        }
    }
    static bool Start() {
        __try {
            return StartUnsafe();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            faulted = true;
            Log("[UiRuntime] setup fault; features disabled");
            return false;
        }
    }
}
#include "UiDiscovery.inc"
#include "UltraGraphics.inc"
#include "ForceUltra.inc"
