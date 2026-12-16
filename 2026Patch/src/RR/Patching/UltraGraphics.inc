// Stock High becomes Ultra; native controls own selection and persistence.
// All retained Unity objects are rooted by UiRuntime until scene invalidation.
namespace Themes {
    namespace Ultra {
        // ---- state ---------------------------------------------------------------
        static volatile LONG started = 0;
        static bool hooksActive = false;
        static bool selected = false;
        static int buildTries = 0;
        static void* pendingLabel = nullptr;
        static void* option = nullptr; // existing High GameObject; never cloned or stripped
        static void* optionLabel = nullptr;
        static std::vector<void*> stockOptions; // Low/Medium/High
        static void* mToggleIsOn = nullptr;
        static ULONGLONG lastSyncTick = 0;

        // Adaptive spatial render scale (linear).
        static constexpr float kScaleStart = 0.85f;
        static constexpr float kScaleMin = 0.60f;
        static constexpr float kScaleMax = 1.00f;
        static constexpr float kScaleStep = 0.05f;
        static float renderScale = kScaleStart;
        static float appliedScale = -1.f;
        static int antiAliasing = 8;
        static double frameEmaMs = 16.7;
        static ULONGLONG lastFrameTick = 0;
        static ULONGLONG lastEvalTick = 0;
        static ULONGLONG lastReassertTick = 0;
        static int fastWindows = 0;

        // ---- resolved graphics APIs (all optional, resolved by name) -------------
        static void *qSetAntiAliasing, *qSetPixelLightCount, *qSetShadowDistance, *qSetLodBias,
            *qSetShadowCascades, *qSetAnisotropic, *qSetTextureLimit, *qSetSoftParticles;
        static void* mResizeBuffers = nullptr; // ScalableBufferManager.ResizeBuffers(float,float)
        static void *cCamera = nullptr, *mCameraMain = nullptr, *mSetAllowDynamic = nullptr;
        static void* mXrActive = nullptr; // XRSettings.get_isDeviceActive
        static void* mGetActiveSelf = nullptr;
        static void* tToggleU = nullptr;
        static void *mScreenWidth = nullptr, *mScreenHeight = nullptr, *mAppFocused = nullptr;

        // A bounded preflight prevents native recursive enumerators from ever walking
        // a whole scene. Large/unexpected hierarchies are refused, not retried forever.
        static bool SmallTree(void* go, int depth, int& budget) {
            if (!go || depth > 6 || --budget < 0) {
                return false;
            }
            void* t = Call(mGoTransform, go, {});
            int32_t count = Unbox<int32_t>(Call(mChildCount, t, {}), 0);
            if (count < 0 || count > budget) {
                return false;
            }
            for (int32_t i = 0; i < count; ++i) {
                void* child = Call(mGetChild, t, {&i});
                if (!SmallTree(GameObjectOf(child), depth + 1, budget)) {
                    return false;
                }
            }
            return true;
        }
        static void* ComponentsIn(void* go, void* type, bool recursive = true) {
            int budget = 96;
            if (recursive && !SmallTree(go, 0, budget)) {
                return nullptr;
            }
            return Themes::ComponentsIn(go, type, recursive);
        }
        struct QualityLabels {
            void *low = nullptr, *medium = nullptr, *high = nullptr;
            int visited = 0;
            bool capped = false;
        };
        // The old lookup inspected eight PARENTS with GetComponentsInChildren.
        // SmallTree made that all-or-nothing: one decorative branch deeper than
        // six (or >96 nodes) hid every label, even shallow Low/High siblings.
        // Walk locally breadth-first instead. Read only root TMP components at
        // each node; never invoke Unity's unbounded recursive enumerator here.
        static QualityLabels FindQualityLabels(void* root) {
            struct Node {
                void* transform;
                int depth;
            };
            std::vector<Node> nodes;
            if (root) {
                nodes.push_back({root, 0});
            }
            QualityLabels found;
            int remainingChildren = 255;
            for (size_t i = 0; i < nodes.size(); ++i) {
                Node node = nodes[i];
                ++found.visited;
                void* go = GameObjectOf(node.transform);
                void* labels = Themes::ComponentsIn(go, tTmpText, false);
                // A malformed component array must not create unbounded work.
                size_t length = ArrayLen(labels);
                if (length > 32) {
                    found.capped = true;
                    length = 32;
                }
                for (size_t j = 0; j < length; ++j) {
                    void* label = ArrayAt(labels, j);
                    void* text = TmpText(label);
                    if (StrEq(text, L"Low")) {
                        found.low = label;
                    }
                    if (StrEq(text, L"Medium")) {
                        found.medium = label;
                    }
                    if (StrEq(text, L"High") || (label == optionLabel && StrEq(text, L"Ultra"))) {
                        found.high = label;
                    }
                }
                if (found.low && found.medium && found.high) {
                    return found;
                }
                int32_t count = Unbox<int32_t>(Call(mChildCount, node.transform, {}), 0);
                if (count < 0 || (node.depth >= 12 && count)) {
                    found.capped = true;
                    continue;
                }
                for (int32_t j = 0; j < count; ++j) {
                    if (remainingChildren-- <= 0) {
                        found.capped = true;
                        break;
                    }
                    void* child = Call(mGetChild, node.transform, {&j});
                    if (child) {
                        nodes.push_back({child, node.depth + 1});
                    }
                }
            }
            return found;
        }
        static void* SourceCard(void* label, QualityLabels& labels) {
            void* t = TransformParent(Transform(label));
            for (int i = 0; t && i < 8; ++i, t = TransformParent(t)) {
                labels = FindQualityLabels(t);
                if (labels.low && labels.high) {
                    return t;
                }
                // Two bounded snapshots, not a log burst on all twenty retries.
                if (buildTries <= 1 || buildTries == 20) {
                    char name[64]{}, parent[64]{};
                    NameAscii(Call(mGetName, t, {}), name, sizeof(name));
                    void* p = TransformParent(t);
                    NameAscii(p ? Call(mGetName, p, {}) : nullptr, parent, sizeof(parent));
                    Log("[Ultra] card candidate=%s parent=%s up=%d nodes=%d capped=%d low=%d medium=%d "
                        "high=%d",
                        name, parent, i + 1, labels.visited, labels.capped, !!labels.low, !!labels.medium,
                        !!labels.high);
                }
            }
            return nullptr;
        }

        // ---- applying Ultra ----------------------------------------------------------
        static bool VrActive() {
            // Unknown XR state must never shrink a headset eye buffer.
            return !mXrActive || Unbox<bool>(Call(mXrActive, nullptr, {}), true);
        }
        static void ApplyKnobs() {
            int32_t aa = antiAliasing, lights = 4, cascades = 4, aniso = 2, texLimit = 0;
            float shadowDistance = 150.f, lodBias = 2.0f;
            bool soft = true;
            if (qSetAntiAliasing) {
                Call(qSetAntiAliasing, nullptr, {&aa});
            }
            if (qSetPixelLightCount) {
                Call(qSetPixelLightCount, nullptr, {&lights});
            }
            if (qSetShadowDistance) {
                Call(qSetShadowDistance, nullptr, {&shadowDistance});
            }
            if (qSetLodBias) {
                Call(qSetLodBias, nullptr, {&lodBias});
            }
            if (qSetShadowCascades) {
                Call(qSetShadowCascades, nullptr, {&cascades});
            }
            if (qSetAnisotropic) {
                Call(qSetAnisotropic, nullptr, {&aniso}); // ForceEnable
            }
            if (qSetTextureLimit) {
                Call(qSetTextureLimit, nullptr, {&texLimit}); // full-res textures
            }
            if (qSetSoftParticles) {
                Call(qSetSoftParticles, nullptr, {&soft});
            }
        }
        // Dynamic resolution only takes effect on cameras that opt in. Camera.main
        // changes per scene, so this is re-asserted on the slow timer, never per frame.
        static void AllowDynamicResolution() {
            if (!mCameraMain || !mSetAllowDynamic) {
                return;
            }
            void* cam = Call(mCameraMain, nullptr, {});
            bool yes = true;
            if (cam) {
                Call(mSetAllowDynamic, cam, {&yes});
            }
        }
        static void ApplyScale(bool force) {
            if (!mResizeBuffers) {
                return; // stripped from this build: maxed knobs only, logged at startup
            }
            float scale = VrActive() ? 1.0f : renderScale;
            if (!force && fabsf(scale - appliedScale) < 0.009f) {
                return; // ResizeBuffers reallocates buffers; never call it per frame
            }
            bool ok = false;
            Call(mResizeBuffers, nullptr, {&scale, &scale}, &ok);
            if (!ok) {
                Log("[Ultra] ResizeBuffers failed; disabling scaler for this process");
                mResizeBuffers = nullptr;
                return;
            }
            if (ok) {
                appliedScale = scale;
                AllowDynamicResolution();
                LogVerbose("[Ultra] render scale %.2f", scale);
            }
        }

        // Read stock state only. Never repaint indicators or replace native callbacks.
        static bool IndicatorOn(void* opt) {
            if (!opt || !Alive(opt) || !mGetActiveSelf) {
                return false;
            }
            if (mToggleIsOn && tToggleU) {
                void* toggles = ComponentsIn(opt, tToggleU, false);
                if (ArrayLen(toggles) == 1) {
                    return Unbox<bool>(Call(mToggleIsOn, ArrayAt(toggles, 0), {}), false);
                }
            }
            void* arr = ComponentsIn(opt, tGraphic);
            for (size_t j = 0; j < ArrayLen(arr); ++j) {
                void* g = ArrayAt(arr, j);
                if (!g || IsTmpNs(objectClass(g))) {
                    continue;
                }
                void* go = GameObjectOf(g);
                if (go != opt && IsIndicator(Call(mGetName, go, {})) &&
                    Unbox<bool>(Call(mGetActiveSelf, go, {}), false)) {
                    return true;
                }
            }
            return false;
        }
        static void SelectUltra() {
            selected = true;
            antiAliasing = 8;
            renderScale = kScaleStart;
            frameEmaMs = 16.7;
            fastWindows = 0;
            ApplyKnobs();
            ApplyScale(true);
            Log("[Ultra] stock High active: applied aa=8 lights=4 shadows=150 lod=2 cascades=4 "
                "aniso=ForceEnable textures=full softParticles=1; adaptive scale %.2f-%.2f (%s)",
                kScaleMin, kScaleMax, mResizeBuffers ? "on" : "unavailable in this build");
        }
        static void DeselectUltra() {
            if (!selected) {
                return;
            }
            selected = false;
            renderScale = 1.0f;
            ApplyScale(true); // back to native resolution after the game applies its preset
            Log("[Ultra] deselected: native render scale restored");
        }

        // The option GameObject in `rowT` that contains `label` (same walk as
        // CloneOptionCard's template search).
        static void* OptionOf(void* label, void* rowT) {
            int depth = 0;
            for (void* a = Transform(label); a && depth < 8; a = TransformParent(a), ++depth) {
                if (TransformParent(a) == rowT) {
                    return GameObjectOf(a);
                }
            }
            return nullptr;
        }
        static bool BuildOption(void* gqLabel) {
            QualityLabels labelsFound;
            void* srcCard = SourceCard(gqLabel, labelsFound);
            if (!srcCard) {
                if (buildTries <= 1 || buildTries == 20) {
                    Log("[Ultra] Graphics Quality card not found attempt=%d", buildTries);
                }
                return false;
            }
            void* low = labelsFound.low;
            void* medium = labelsFound.medium;
            void* high = labelsFound.high;
            if (!low || !high) {
                Log("[Ultra] Low/High labels not found");
                return false;
            }
            void *lowT = Transform(low), *highT = Transform(high), *rowT = nullptr;
            int depth = 0;
            for (void* a = TransformParent(lowT); a && depth < 8; a = TransformParent(a), ++depth) {
                if (IsChildOf(highT, a)) {
                    rowT = a;
                    break;
                }
            }
            if (!rowT) {
                Log("[Ultra] option row not found");
                return false;
            }
            if (!UiRuntime::Remember(rowT)) {
                return false;
            }
            std::vector<void*> discovered;
            void* labels[3] = {low, medium, high};
            for (void* label : labels) {
                if (!label) {
                    continue;
                }
                if (void* opt = OptionOf(label, rowT)) {
                    if (!UiRuntime::Remember(opt) || !UiRuntime::Remember(label)) {
                        return false;
                    }
                    discovered.push_back(opt);
                }
            }
            void* highOption = OptionOf(high, rowT);
            if (!highOption) {
                Log("[Ultra] High option not found");
                return false;
            }
            if (discovered.size() != 3 || discovered[0] == discovered[1] || discovered[0] == discovered[2] ||
                discovered[1] == discovered[2]) {
                return false; // refuse a common ancestor that is not three distinct options
            }
            stockOptions = discovered;
            option = highOption;
            optionLabel = high;
            if (!StrEq(TmpText(high), L"Ultra")) {
                SetText(high, "Ultra");
                Log("[Ultra] Graphics Quality: relabelled stock High to Ultra (three native options)");
            }
            return true;
        }

        static void SyncSelection() {
            // Pooled labels may be rewritten without another title enable event.
            // Only touch the rooted label while it still names this quality entry.
            if (!option || !optionLabel || !Alive(option) || !Alive(optionLabel)) {
                return;
            }
            void* text = TmpText(optionLabel);
            if (StrEq(text, L"High")) {
                SetText(optionLabel, "Ultra");
                Log("[Ultra] Graphics Quality: restored pooled High label to Ultra");
            } else if (!StrEq(text, L"Ultra")) {
                option = optionLabel = nullptr;
                stockOptions.clear();
                return;
            }
            for (void* stock : stockOptions) {
                if (IndicatorOn(stock)) {
                    if (stock == option && !selected) {
                        SelectUltra();
                    } else if (stock != option && selected) {
                        DeselectUltra();
                    }
                    return;
                }
            }
        }

        // ---- adaptive controller (main thread, from EventSystem.Update) ----------
        static void Tick() {
            if (!UiRuntime::Ready()) {
                lastFrameTick = 0;
                return;
            }
            ULONGLONG now = GetTickCount64();
            if (lastFrameTick && now > lastFrameTick && now - lastFrameTick < 250) {
                frameEmaMs = frameEmaMs * 0.95 + double(now - lastFrameTick) * 0.05;
            }
            lastFrameTick = now;
            if (!selected) {
                return;
            }
            // Minimized / unfocused / 0-size swapchain: never ResizeBuffers or re-assert
            // knobs into an unavailable surface. Native loading policy is untouched.
            if ((mAppFocused && !Unbox<bool>(Call(mAppFocused, nullptr, {}), true)) ||
                (mScreenWidth && Unbox<int32_t>(Call(mScreenWidth, nullptr, {}), 1) <= 0) ||
                (mScreenHeight && Unbox<int32_t>(Call(mScreenHeight, nullptr, {}), 1) <= 0)) {
                lastFrameTick = 0; // frame EMA must not learn the minimized gap
                return;
            }
            // The game re-applies its own preset on scene loads; re-assert the
            // maxed knobs and camera opt-in on a slow timer, never per frame.
            if (appliedScale < 0.f) {
                ApplyScale(true);
            }
            if (now - lastReassertTick >= 2000) {
                lastReassertTick = now;
                ApplyKnobs();
                AllowDynamicResolution();
            }
            if (now - lastEvalTick < 500) {
                return;
            }
            lastEvalTick = now;
            if (VrActive()) {
                ApplyScale(false); // pinned to 1.00 in VR
                return;
            }
            if (frameEmaMs > 19.2) { // below ~52 fps: trade scale
                fastWindows = 0;
                if (renderScale > kScaleMin + 0.001f) {
                    renderScale = (std::max)(kScaleMin, renderScale - kScaleStep);
                    ApplyScale(false);
                }
            } else if (frameEmaMs < 12.5) { // above ~80 fps for 1.5 s: sharpen up
                if (++fastWindows >= 3) {
                    fastWindows = 0;
                    if (renderScale < kScaleMax - 0.001f) {
                        renderScale = (std::min)(kScaleMax, renderScale + kScaleStep);
                        ApplyScale(false);
                    } else if (antiAliasing < 8) {
                        antiAliasing *= 2;
                        ApplyKnobs();
                    }
                }
            } else {
                fastWindows = 0;
            }
        }

        static void Clear() {
            pendingLabel = option = optionLabel = nullptr;
            buildTries = 0;
            stockOptions.clear();
            // Keep the last native choice across scene loads, as the game does.
            lastSyncTick = 0;
            lastFrameTick = lastEvalTick = lastReassertTick = 0;
            appliedScale = -1.f;
        }
        static void Observe(void* label, void* value) {
            if (hooksActive && UiRuntime::OnOwnerThread() &&
                (StrEq(value, L"Graphics Quality") || StrEq(value, L"High")) && UiRuntime::Remember(label)) {
                if (pendingLabel != label) {
                    buildTries = 0;
                }
                pendingLabel = label;
            }
        }
        static ULONGLONG lastBuildTick = 0;
        static void Pump() {
            if (!hooksActive || !UiRuntime::Ready()) {
                return;
            }
            __try {
                if (pendingLabel && GetTickCount64() - lastBuildTick >= 250) {
                    lastBuildTick = GetTickCount64();
                    void* label = pendingLabel;
                    // The title may enable before Low/High or their parents
                    // are built. Retry a bounded five seconds of focused work.
                    if (!Alive(label) || ++buildTries > 20 || BuildOption(label)) {
                        if (pendingLabel == label) {
                            pendingLabel = nullptr;
                        }
                    }
                }
                if (GetTickCount64() - lastSyncTick >= 250) {
                    lastSyncTick = GetTickCount64();
                    SyncSelection();
                }
                Tick();
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                UiRuntime::Fault();
            }
        }

        // ---- setup -----------------------------------------------------------------------
        // Fill the shared Themes statics Ultra needs, without installing any theme
        // hook. No-op for anything Themes::Start already resolved.
        static bool ResolveShared() {
            void* core = Image("UnityEngine.CoreModule");
            void* ui = Image("UnityEngine.UI");
            void* tmp = Image("Unity.TextMeshPro");
            if (!core || !ui || !tmp) {
                Log("[Ultra] images missing core=%d ui=%d tmp=%d", !!core, !!ui, !!tmp);
                return false;
            }
            if (!cObject) {
                cObject = classFromName(core, "UnityEngine", "Object");
            }
            if (!cComponent) {
                cComponent = classFromName(core, "UnityEngine", "Component");
            }
            if (!cGameObject) {
                cGameObject = classFromName(core, "UnityEngine", "GameObject");
            }
            if (!cTransform) {
                cTransform = classFromName(core, "UnityEngine", "Transform");
            }
            if (!cGraphic) {
                cGraphic = classFromName(ui, "UnityEngine.UI", "Graphic");
            }
            if (!cTmpText) {
                cTmpText = classFromName(tmp, "TMPro", "TMP_Text");
            }
            if (fCachedPtr < 0) {
                fCachedPtr = FieldOffset(cObject, "m_CachedPtr");
            }
            if (fText < 0) {
                fText = FieldOffset(cTmpText, "m_text");
            }
            if (!mGetGameObject) {
                mGetGameObject = Method(cComponent, "get_gameObject", 0);
            }
            if (!mGetTransform) {
                mGetTransform = Method(cComponent, "get_transform", 0);
            }
            if (!mGetParent) {
                mGetParent = Method(cTransform, "get_parent", 0);
            }
            if (!mChildCount) {
                mChildCount = Method(cTransform, "get_childCount", 0);
            }
            if (!mGetChild) {
                mGetChild = Method(cTransform, "GetChild", 1);
            }
            if (!mGoTransform) {
                mGoTransform = Method(cGameObject, "get_transform", 0);
            }
            if (!mGetComponents) {
                mGetComponents = Method(cGameObject, "GetComponentsInternal", 6);
            }
            if (!mGetName) {
                mGetName = Method(cObject, "get_name", 0);
            }
            if (!mTmpSetText) {
                mTmpSetText = Method(cTmpText, "set_text", 1);
            }
            if (!tGraphic && cGraphic) {
                tGraphic = typeObject(classType(cGraphic));
            }
            if (!tTmpText && cTmpText) {
                tTmpText = typeObject(classType(cTmpText));
            }
            mGetActiveSelf = Method(cGameObject, "get_activeSelf", 0);
            void* cToggle = classFromName(ui, "UnityEngine.UI", "Toggle");
            if (cToggle) {
                tToggleU = typeObject(classType(cToggle));
                mToggleIsOn = Method(cToggle, "get_isOn", 0);
            }

            bool ok = mGetGameObject && mGetTransform && mGetParent && mChildCount && mGetChild &&
                      mGoTransform && mGetComponents && mGetName && mTmpSetText && tGraphic && tTmpText &&
                      fText >= 0 && fCachedPtr >= 0;
            if (!ok) {
                Log("[Ultra] shared UI resolution incomplete; Ultra disabled");
            }
            return ok;
        }
        static void ResolveGraphics() {
            void* core = Image("UnityEngine.CoreModule");
            void* quality = core ? classFromName(core, "UnityEngine", "QualitySettings") : nullptr;
            qSetAntiAliasing = Method(quality, "set_antiAliasing", 1);
            qSetPixelLightCount = Method(quality, "set_pixelLightCount", 1);
            qSetShadowDistance = Method(quality, "set_shadowDistance", 1);
            qSetLodBias = Method(quality, "set_lodBias", 1);
            qSetShadowCascades = Method(quality, "set_shadowCascades", 1);
            qSetAnisotropic = Method(quality, "set_anisotropicFiltering", 1);
            qSetTextureLimit = Method(quality, "set_globalTextureMipmapLimit", 1);
            if (!qSetTextureLimit) {
                qSetTextureLimit = Method(quality, "set_masterTextureLimit", 1);
            }
            qSetSoftParticles = Method(quality, "set_softParticles", 1);
            void* scaler = core ? classFromName(core, "UnityEngine", "ScalableBufferManager") : nullptr;
            mResizeBuffers = Method(scaler, "ResizeBuffers", 2);
            cCamera = core ? classFromName(core, "UnityEngine", "Camera") : nullptr;
            mCameraMain = Method(cCamera, "get_main", 0);
            mSetAllowDynamic = Method(cCamera, "set_allowDynamicResolution", 1);
            void* cApp = core ? classFromName(core, "UnityEngine", "Application") : nullptr;
            mAppFocused = Method(cApp, "get_isFocused", 0);
            void* cScreen = core ? classFromName(core, "UnityEngine", "Screen") : nullptr;
            mScreenWidth = Method(cScreen, "get_width", 0);
            mScreenHeight = Method(cScreen, "get_height", 0);
            void* xrImage = Image("UnityEngine.XRModule");
            void* xr = xrImage ? classFromName(xrImage, "UnityEngine.XR", "XRSettings") : nullptr;
            mXrActive = Method(xr, "get_isDeviceActive", 0);
            Log("[Ultra] APIs scaler=%d", !!mResizeBuffers);
            Log("[Ultra] APIs quality=%d (aa=%d lights=%d shadow=%d lod=%d cascades=%d aniso=%d "
                "tex=%d) scaler=%d camera=%d xr=%d",
                !!quality, !!qSetAntiAliasing, !!qSetPixelLightCount, !!qSetShadowDistance, !!qSetLodBias,
                !!qSetShadowCascades, !!qSetAnisotropic, !!qSetTextureLimit, !!mResizeBuffers,
                !!mSetAllowDynamic, !!mXrActive);
            if (!mResizeBuffers) {
                Log("[Ultra] ScalableBufferManager unavailable (stripped?): Ultra = maxed knobs "
                    "only, no upscaling");
            }
        }
        // Called once from a main-thread hook after IL2CPP is initialized
        // (Patches::Send, next to QuitFix::Start/TextFix::Start).
        static void Start() {
            if (UiRuntime::Disabled(L"FLUXREC_DISABLE_ULTRA")) {
                return;
            }
            if (!apiReady || InterlockedCompareExchange(&started, 1, 0) != 0) {
                return;
            }
            __try {
                if (!ResolveShared()) {
                    return;
                }
                ResolveGraphics();
                if (codeSlot != 11) {
                    return; // measured native body slot only
                }
                hooksActive = true;
                UiRuntime::clearUltra = &Clear;
                UiRuntime::pumpUltra = &Pump;
                Log("[Ultra] ready=1 mode=replace-stock-High (native selection)");
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                UiRuntime::Fault();
                Log("[Ultra] startup fault; Ultra disabled");
            }
        }
    }

}
