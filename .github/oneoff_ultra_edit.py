import pathlib

root = pathlib.Path(__file__).resolve().parents[1]
ug_path = root / '2026Patch/src/RR/Patching/UltraGraphics.inc'


def replace_once(s, old, new, label):
    n = s.count(old)
    if n != 1:
        raise SystemExit('pattern %s count=%d' % (label, n))
    return s.replace(old, new, 1)


s = ug_path.read_text(encoding='utf-8')

# 1. native SetQualityLevel pointer
s = replace_once(
    s,
    '        static void* mQualityLevel = nullptr;\n',
    '        static void* mQualityLevel = nullptr;\n'
    '        static void* mSetQualityLevel = nullptr;\n'
    '        static int mSetQualityArgc = 0;\n',
    'quality statics',
)

s = replace_once(
    s,
    '            mQualityLevel = Method(quality, "GetQualityLevel", 0);\n',
    '            mQualityLevel = Method(quality, "GetQualityLevel", 0);\n'
    '            mSetQualityLevel = Method(quality, "SetQualityLevel", 1);\n'
    '            mSetQualityArgc = mSetQualityLevel ? 1 : 0;\n'
    '            if (!mSetQualityLevel) {\n'
    '                mSetQualityLevel = Method(quality, "SetQualityLevel", 2);\n'
    '                mSetQualityArgc = mSetQualityLevel ? 2 : 0;\n'
    '            }\n',
    'SetQualityLevel resolve',
)

old_sync = '''                int level = Unbox<int32_t>(levelBox, -1);
                if ((level == highQualityIndex) != selected) {
                    Log("[Ultra] selection source=native-enum-name-map level=%d HighIndex=%d", level,
                        highQualityIndex);
                    if (level == highQualityIndex) {
                        SelectUltra();
                    } else {
                        DeselectUltra();
                    }
                }
'''
new_sync = '''                int level = Unbox<int32_t>(levelBox, -1);
                if ((level == highQualityIndex) != selected) {
                    // The settings panel can drop the engine level back to Default while its
                    // model/radio still selects Ultra. Reassert native Ultra instead of
                    // oscillating between applied and restored state.
                    bool uiUltra = false;
                    void* qualityController = nativeControllers[2];
                    if (mSettingsQuality && mNativeMapping && qualityController &&
                        Alive(qualityController)) {
                        void* model = At<void*>(qualityController, 0x10);
                        if (model && !strcmp(ClassName(objectClass(model)), "SettingsModel")) {
                            bool gotCurrent = false, gotWant = false;
                            void* current = Call(mSettingsQuality, model, {}, &gotCurrent);
                            void* want = Call(mNativeMapping, qualityController, {}, &gotWant);
                            if (gotCurrent && gotWant && current && want) {
                                uiUltra = Unbox<int32_t>(current, -1) == Unbox<int32_t>(want, -2);
                            }
                        }
                    }
                    if (!uiUltra && radioSources[2].model && mRadioSelected) {
                        bool radioOk = false;
                        void* radio = Call(mRadioSelected, radioSources[2].model, {}, &radioOk);
                        uiUltra = radioOk && Unbox<bool>(radio, false);
                    }
                    if (level != highQualityIndex && uiUltra && mSetQualityLevel) {
                        bool ok = false;
                        if (mSetQualityArgc == 1) {
                            int32_t index = highQualityIndex;
                            Call(mSetQualityLevel, nullptr, {&index}, &ok);
                        } else if (mSetQualityArgc == 2) {
                            int32_t index = highQualityIndex;
                            bool apply = true;
                            Call(mSetQualityLevel, nullptr, {&index, &apply}, &ok);
                        }
                        int after = Unbox<int32_t>(Call(mQualityLevel, nullptr, {}), -1);
                        if (GetTickCount64() - lastSelectionLog >= 2000) {
                            lastSelectionLog = GetTickCount64();
                            Log("[Ultra] UI still selects Ultra; reasserted level=%d invokeOk=%d after=%d",
                                highQualityIndex, ok, after);
                        }
                        if (!selected) {
                            SelectUltra();
                        }
                    } else {
                        Log("[Ultra] selection source=native-enum-name-map level=%d HighIndex=%d", level,
                            highQualityIndex);
                        if (level == highQualityIndex) {
                            SelectUltra();
                        } else {
                            DeselectUltra();
                        }
                    }
                }
'''
s = replace_once(s, old_sync, new_sync, 'sync selection')

# 2. camera MSAA/HDR flags
s = replace_once(
    s,
    '        static void* mGetAllowDynamic = nullptr;\n',
    '        static void* mGetAllowDynamic = nullptr;\n'
    '        static void *mGetAllowMSAA = nullptr, *mSetAllowMSAA = nullptr, *mGetAllowHDR = nullptr,\n'
    '                    *mSetAllowHDR = nullptr;\n',
    'camera flag statics',
)

s = replace_once(
    s,
    '            mGetAllowDynamic = Method(cCamera, "get_allowDynamicResolution", 0);\n',
    '            mGetAllowDynamic = Method(cCamera, "get_allowDynamicResolution", 0);\n'
    '            mGetAllowMSAA = Method(cCamera, "get_allowMSAA", 0);\n'
    '            mSetAllowMSAA = Method(cCamera, "set_allowMSAA", 1);\n'
    '            mGetAllowHDR = Method(cCamera, "get_allowHDR", 0);\n'
    '            mSetAllowHDR = Method(cCamera, "set_allowHDR", 1);\n'
    '            Log("[Ultra] camera flags msaa=%d hdr=%d allowDynamic=%d", !!mSetAllowMSAA,\n'
    '                !!mSetAllowHDR, !!mSetAllowDynamic);\n',
    'camera flag resolve',
)

old_cam = '''            bool no = false;
            bool ok = false;
            Call(mSetAllowDynamic, cam, {&no}, &ok);
'''
new_cam = old_cam + '''            if (mSetAllowMSAA) {
                bool on = true;
                bool msaaOk = false;
                Call(mSetAllowMSAA, cam, {&on}, &msaaOk);
                if (changedCamera) {
                    bool read = mGetAllowMSAA && Unbox<bool>(Call(mGetAllowMSAA, cam, {}), false);
                    Log("[Ultra] main camera allowMSAA invokeOk=%d effective=%d", msaaOk, read);
                }
            }
            if (mSetAllowHDR) {
                bool on = true;
                bool hdrOk = false;
                Call(mSetAllowHDR, cam, {&on}, &hdrOk);
                if (changedCamera) {
                    bool read = mGetAllowHDR && Unbox<bool>(Call(mGetAllowHDR, cam, {}), false);
                    Log("[Ultra] main camera allowHDR invokeOk=%d effective=%d", hdrOk, read);
                }
            }
'''
s = replace_once(s, old_cam, new_cam, 'camera flag apply')

# 3. RenderSettings ambient / reflection intensity boost
s = replace_once(
    s,
    '        static void* mGraphicsApi = nullptr;\n',
    '        static void* mGraphicsApi = nullptr;\n'
    '        static void* rsClass = nullptr;\n'
    '        static void *mAmbientGet = nullptr, *mAmbientSet = nullptr;\n'
    '        static void *mReflectionGet = nullptr, *mReflectionSet = nullptr;\n'
    '        static bool atmoCaptured = false, atmoChanged = false;\n'
    '        static double atmoAmbientOriginal = 1.0, atmoReflectionOriginal = 1.0;\n',
    'atmosphere statics',
)

s = replace_once(
    s,
    '            mGraphicsApi = Method(info, "get_graphicsDeviceType", 0);\n',
    '            mGraphicsApi = Method(info, "get_graphicsDeviceType", 0);\n'
    '            rsClass = classFromName(core, "UnityEngine", "RenderSettings");\n'
    '            mAmbientGet = Method(rsClass, "get_ambientIntensity", 0);\n'
    '            mAmbientSet = Method(rsClass, "set_ambientIntensity", 1);\n'
    '            mReflectionGet = Method(rsClass, "get_reflectionIntensity", 0);\n'
    '            mReflectionSet = Method(rsClass, "set_reflectionIntensity", 1);\n'
    '            Log("[Ultra] RenderSettings ambient=%d/%d reflection=%d/%d", !!mAmbientGet,\n'
    '                !!mAmbientSet, !!mReflectionGet, !!mReflectionSet);\n',
    'atmosphere resolve',
)

atmo_funcs = '''        static void ApplyAtmosphere() {
            if (!mAmbientGet || !mAmbientSet) {
                return;
            }
            if (!atmoCaptured) {
                bool ok = false;
                void* boxed = Call(mAmbientGet, nullptr, {}, &ok);
                if (!ok || !boxed) {
                    return;
                }
                atmoAmbientOriginal = Unbox<float>(boxed, 1.f);
                atmoCaptured = true;
                double refl = 1.0;
                if (mReflectionGet) {
                    bool rok = false;
                    void* rbox = Call(mReflectionGet, nullptr, {}, &rok);
                    if (rok && rbox) {
                        refl = Unbox<float>(rbox, 1.f);
                    }
                }
                atmoReflectionOriginal = refl;
                Log("[Ultra] atmosphere probe ambientIntensity=%g reflectionIntensity=%g",
                    atmoAmbientOriginal, atmoReflectionOriginal);
            }
            double current = Unbox<float>(Call(mAmbientGet, nullptr, {}), -1.f);
            double target = atmoAmbientOriginal > 1.35 ? atmoAmbientOriginal : 1.35;
            if (std::fabs(current - target) > 0.01) {
                float value = float(target);
                bool ok = false;
                Call(mAmbientSet, nullptr, {&value}, &ok);
                double after = Unbox<float>(Call(mAmbientGet, nullptr, {}), -1.f);
                if (ok && std::fabs(after - target) < 0.02) {
                    if (!atmoChanged) {
                        Log("[Ultra] ambientIntensity %g -> %g", current, after);
                    }
                    atmoChanged = true;
                }
            }
            if (mReflectionSet && mReflectionGet) {
                double rcur = Unbox<float>(Call(mReflectionGet, nullptr, {}), -1.f);
                if (rcur >= 0.0 && rcur < atmoReflectionOriginal) {
                    float value = float(atmoReflectionOriginal);
                    bool ok = false;
                    Call(mReflectionSet, nullptr, {&value}, &ok);
                }
            }
        }
        static void RestoreAtmosphere() {
            if (!atmoCaptured || !atmoChanged || !mAmbientSet) {
                atmoChanged = false;
                return;
            }
            float value = float(atmoAmbientOriginal);
            bool ok = false;
            Call(mAmbientSet, nullptr, {&value}, &ok);
            Log("[Ultra] ambientIntensity restored invokeOk=%d", ok);
            atmoChanged = false;
        }
'''
s = replace_once(s, '        static void SelectUltra() {\n', atmo_funcs + '        static void SelectUltra() {\n', 'atmosphere funcs')

s = replace_once(
    s,
    '            ApplyKnobs();\n            ApplyPipeline();\n            ApplyScale(true);\n',
    '            ApplyKnobs();\n            ApplyPipeline();\n            ApplyAtmosphere();\n            ApplyScale(true);\n',
    'select apply atmosphere',
)

s = replace_once(
    s,
    '            selected = false;\n            RestorePipeline();\n',
    '            selected = false;\n            RestorePipeline();\n            RestoreAtmosphere();\n',
    'deselect restore atmosphere',
)

s = replace_once(
    s,
    '                ApplyKnobs();\n                ApplyPipeline();\n                LockCameraResolution();\n',
    '                ApplyKnobs();\n                ApplyPipeline();\n                ApplyAtmosphere();\n                LockCameraResolution();\n',
    'tick apply atmosphere',
)

ug_path.write_text(s, encoding='utf-8', newline='\n')
print('UltraGraphics.inc updated')
