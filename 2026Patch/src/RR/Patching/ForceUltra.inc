// Fallback for the native quality selection: when the settings model or the
// Ultra radio already says Ultra but Unity's active quality level did not
// follow, apply the native Ultra level directly. Native Low/Medium selection
// stays untouched.
namespace Themes {
    namespace Ultra {
        static void *forceSetQualityLevel = nullptr;
        static int forceSetArgc = 0;
        static ULONGLONG forceLastTick = 0;
        static void ForceUltraPump() {
            if (!hooksActive || !UiRuntime::Ready()) {
                return;
            }
            ULONGLONG now = GetTickCount64();
            if (now - forceLastTick < 250) {
                return;
            }
            forceLastTick = now;
            __try {
                if (highQualityIndex < 0 || !mQualityLevel) {
                    return;
                }
                if (!forceSetQualityLevel) {
                    void *core = Image("UnityEngine.CoreModule");
                    void *quality =
                        core ? classFromName(core, "UnityEngine", "QualitySettings") : nullptr;
                    forceSetQualityLevel = Method(quality, "SetQualityLevel", 1);
                    forceSetArgc = forceSetQualityLevel ? 1 : 0;
                    if (!forceSetQualityLevel) {
                        forceSetQualityLevel = Method(quality, "SetQualityLevel", 2);
                        forceSetArgc = forceSetQualityLevel ? 2 : 0;
                    }
                    Log("[Ultra] force SetQualityLevel argc=%d", forceSetArgc);
                }
                if (!forceSetQualityLevel) {
                    return;
                }
                int level = Unbox<int32_t>(Call(mQualityLevel, nullptr, {}), -1);
                if (level == highQualityIndex) {
                    return;
                }
                bool chosen = false;
                void *controller = nativeControllers[2];
                if (controller && Alive(controller) && mSettingsQuality && mNativeMapping) {
                    void *model = At<void *>(controller, 0x10);
                    if (model && !strcmp(ClassName(objectClass(model)), "SettingsModel")) {
                        bool gotCurrent = false, gotWant = false;
                        void *current = Call(mSettingsQuality, model, {}, &gotCurrent);
                        void *want = Call(mNativeMapping, controller, {}, &gotWant);
                        if (gotCurrent && gotWant && current && want) {
                            chosen = Unbox<int32_t>(current, -1) == Unbox<int32_t>(want, -2);
                        }
                    }
                }
                if (!chosen && radioSources[2].model && mRadioSelected) {
                    bool radioOk = false;
                    void *radio = Call(mRadioSelected, radioSources[2].model, {}, &radioOk);
                    chosen = radioOk && Unbox<bool>(radio, false);
                }
                if (!chosen) {
                    return;
                }
                bool ok = false;
                if (forceSetArgc == 1) {
                    int32_t index = highQualityIndex;
                    Call(forceSetQualityLevel, nullptr, {&index}, &ok);
                } else {
                    int32_t index = highQualityIndex;
                    bool apply = true;
                    Call(forceSetQualityLevel, nullptr, {&index, &apply}, &ok);
                }
                int after = Unbox<int32_t>(Call(mQualityLevel, nullptr, {}), -1);
                Log("[Ultra] force applied Ultra: invokeOk=%d levelBefore=%d levelAfter=%d target=%d",
                    ok, level, after, highQualityIndex);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                Log("[Ultra] force pump fault");
            }
        }
    }
}
