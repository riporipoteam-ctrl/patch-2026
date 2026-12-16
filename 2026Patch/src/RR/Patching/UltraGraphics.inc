// Flux Rec Ultra graphics for the 2026 client (included inside namespace
// Themes, after DevOnly.inc, so it can reuse the name-resolved il2cpp helpers:
// Call/Method/Clone/SourceCard/LabelUnder/StripGameBehaviours/IsIndicator).
//
// What the player sees: Settings > Visuals > Graphics Quality gains a fourth
// radio option, "Ultra", immediately after High. It is a clone of the game's
// own High option (same size, radio indicator, label style and hover
// transition), with the game's behaviours stripped so it cannot drive the
// stock quality applier. Low/Medium/High are untouched.
//
// What Ultra does, honestly: real DLSS is NVIDIA-RTX-only and needs NGX plus
// motion-vector/depth integration inside the render pipeline; FSR 2/3 needs
// the same pipeline integration. Neither can be added from this patch, and
// neither would run on every PC. The cross-vendor equivalent used here is
// Unity dynamic resolution scaling (the same idea as DLSS/FSR upscaling,
// without the temporal reconstruction): the 3D view renders at an adaptive
// 0.60-1.00 scale and is upscaled to the display by
// ScalableBufferManager, while the UI stays at native resolution. On top of
// that, every QualitySettings knob this build exposes by name is maxed
// (MSAA, pixel lights, shadow distance/cascades, LOD bias, anisotropic
// filtering, full-resolution textures), so a strong PC settles at native
// resolution with maxed knobs and a weak PC trades render scale instead of
// frame rate. A frame-time controller steps the scale at most every 500 ms
// with hysteresis, so it cannot oscillate or hitch per frame.
//
// Everything is resolved BY NAME and every API is optional: if
// ScalableBufferManager was stripped from this build, Ultra still applies
// the maxed knobs and logs that upscaling is unavailable. Screen.SetResolution
// is deliberately NOT used as a fallback: it scales the UI too, mode-switches
// the display and breaks VR. In VR the render scale is pinned to 1.00 (the
// game owns the eye-buffer scale); the maxed knobs still apply.
//
// This installs its OWN three hooks (TextMeshProUGUI.OnEnable, Button.Press,
// CanvasUpdateRegistry.PerformUpdate) and does not resurrect the scrapped
// Themes recolour hooks: Themes::active stays false and Graphic.OnEnable /
// Graphic.set_color are never hooked here. If Themes::Start is ever
// re-enabled, its hooks on the same three targets will fail to create and
// Themes will log itself disabled; merge the two pumps before doing that.
//
// The pick is stored in %LOCALAPPDATA%\FluxRec\graphics.txt ("Ultra"/"Stock").

namespace Ultra {
    // ---- state ---------------------------------------------------------------
    static volatile LONG started = 0;
    static bool hooksActive = false;
    static bool selected = false;
    static void* pendingLabel = nullptr; // a "Graphics Quality" label that just enabled
    static bool pendingSelect = false;
    static bool pendingDeselect = false;
    static void* option = nullptr; // our cloned "Ultra" option GameObject
    static void* optionLabel = nullptr;
    static void* row = nullptr; // Transform holding Low/Medium/High/Ultra
    static std::vector<void*> stockOptions; // Low/Medium/High option GameObjects
    static std::vector<void*> stockLabels;
    static bool haveLabelColors = false;
    static Color selectedLabelColor{0.91f, 0.36f, 0.18f, 1.f};
    static Color unselectedLabelColor{1.f, 1.f, 1.f, 1.f};

    // Adaptive render scale (DLSS-like upscaling factor, linear).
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
    static void *mSetInteractable = nullptr, *mForceRebuild = nullptr;
    static void *tToggleU = nullptr, *tCanvasGroup = nullptr;
    static void *mScreenWidth = nullptr, *mScreenHeight = nullptr, *mAppFocused = nullptr;
    static ULONGLONG lastSyncTick = 0;

    static void (*tmpOnEnableOriginal)(void*, void*) = nullptr;
    static void (*buttonPressOriginal)(void*, void*) = nullptr;
    static void (*performUpdateOriginal)(void*, void*) = nullptr;

    // ---- persistence -----------------------------------------------------------
    static std::wstring GraphicsFile() {
        wchar_t base[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
        std::wstring dir = (n && n < MAX_PATH) ? std::wstring(base) + L"\\FluxRec" : L".";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\graphics.txt";
    }
    static void LoadSelected() {
        FILE* f = _wfsopen(GraphicsFile().c_str(), L"r", _SH_DENYNO);
        if (!f) {
            return;
        }
        char buf[32]{};
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
            buf[--n] = 0;
        }
        selected = !_stricmp(buf, "Ultra");
        Log("[Ultra] saved graphics pick '%s'", buf);
    }
    static void SaveSelected() {
        FILE* f = _wfsopen(GraphicsFile().c_str(), L"w", _SH_DENYNO);
        if (!f) {
            return;
        }
        fputs(selected ? "Ultra" : "Stock", f);
        fclose(f);
    }

    // ---- applying Ultra ----------------------------------------------------------
    static bool VrActive() {
        return mXrActive && Unbox<bool>(Call(mXrActive, nullptr, {}), false);
    }
    static void ApplyKnobs() {
        int32_t aa = antiAliasing, lights = 4, cascades = 4, aniso = 2, texLimit = 0;
        float shadowDistance = 150.f, lodBias = 2.0f;
        bool soft = true;
        if (qSetAntiAliasing) Call(qSetAntiAliasing, nullptr, {&aa});
        if (qSetPixelLightCount) Call(qSetPixelLightCount, nullptr, {&lights});
        if (qSetShadowDistance) Call(qSetShadowDistance, nullptr, {&shadowDistance});
        if (qSetLodBias) Call(qSetLodBias, nullptr, {&lodBias});
        if (qSetShadowCascades) Call(qSetShadowCascades, nullptr, {&cascades});
        if (qSetAnisotropic) Call(qSetAnisotropic, nullptr, {&aniso}); // ForceEnable
        if (qSetTextureLimit) Call(qSetTextureLimit, nullptr, {&texLimit}); // full-res textures
        if (qSetSoftParticles) Call(qSetSoftParticles, nullptr, {&soft});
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
        if (ok) {
            appliedScale = scale;
            AllowDynamicResolution();
            LogVerbose("[Ultra] render scale %.2f", scale);
        }
    }

    // ---- radio indicators / label colours ---------------------------------------
    // Same indicator walk as RefreshSelectionUnsafe: graphic children whose
    // GameObject name looks like Selected/Check/Dot/Mark/Indicator/Radio.
    static void SetIndicator(void* opt, bool on) {
        if (!opt || !Alive(opt)) {
            return;
        }
        void* arr = ComponentsIn(opt, tGraphic);
        for (size_t j = 0; j < ArrayLen(arr); ++j) {
            void* g = ArrayAt(arr, j);
            if (!g || IsTmpNs(objectClass(g))) {
                continue;
            }
            void* go = GameObjectOf(g);
            if (go == opt) {
                continue;
            }
            if (IsIndicator(Call(mGetName, go, {}))) {
                Call(mSetActive, go, {&on});
            }
        }
    }
    static bool IndicatorOn(void* opt) {
        if (!opt || !Alive(opt) || !mGetActiveSelf) {
            return false;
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
    static void SetLabelColor(void* label, const Color& c) {
        if (label && Alive(label)) {
            Color copy = c;
            Call(mTmpSetColor, label, {&copy});
        }
    }
    // Only ever paints OUR option plus, while Ultra is selected, clears the
    // stock indicators/labels the game would have cleared itself. When a stock
    // option is clicked the game repaints its own row; we only clear Ultra.
    static void RefreshIndicators() {
        if (selected) {
            for (size_t i = 0; i < stockOptions.size(); ++i) {
                SetIndicator(stockOptions[i], false);
                if (haveLabelColors && i < stockLabels.size()) {
                    SetLabelColor(stockLabels[i], unselectedLabelColor);
                }
            }
        }
        SetIndicator(option, selected);
        if (haveLabelColors) {
            SetLabelColor(optionLabel, selected ? selectedLabelColor : unselectedLabelColor);
        }
    }

    static void SelectUltra() {
        selected = true;
        antiAliasing = 8;
        renderScale = kScaleStart;
        frameEmaMs = 16.7;
        fastWindows = 0;
        ApplyKnobs();
        ApplyScale(true);
        RefreshIndicators();
        SaveSelected();
        Log("[Ultra] selected: maxed knobs, adaptive render scale %.2f-%.2f (upscaling %s)",
            kScaleMin, kScaleMax, mResizeBuffers ? "on" : "unavailable in this build");
    }
    static void DeselectUltra() {
        if (!selected) {
            return;
        }
        selected = false;
        renderScale = 1.0f;
        ApplyScale(true); // back to native resolution before the game applies its preset
        RefreshIndicators();
        SaveSelected();
        Log("[Ultra] deselected: native render scale restored");
    }

    // ---- building the Ultra option ------------------------------------------------
    // v1.1.25 bug: the clone showed as a grey, unpressable rectangle. Causes, all
    // fixed here the same way the proven CloneOptionCard path does it:
    //  - the stock radio is a Toggle (in a ToggleGroup), not a Button: cloning it
    //    kept a Toggle whose group/controller state greys it out and whose clicks
    //    never reach our Button.Press hook. Destroy every Toggle in the clone.
    //  - EnsureClickable searched RECURSIVELY for a Button, so a descendant Button
    //    (or none on the root) left the root with no press handler, and a disabled
    //    descendant Selectable ate the raycast. Guarantee a Button on the ROOT,
    //    destroy descendant Buttons, force interactable=true, Transition.None (no
    //    disabled-grey tint ever).
    //  - the grey box behind the option was never cleared (CloneOptionCard calls
    //    ClearOptionBoxes; Ultra did not). Clear it: transparent, still raycast.
    //  - a cloned CanvasGroup can carry alpha<1 / interactable=false /
    //    blocksRaycasts=false. Force all three on.
    static void EnsureClickable(void* go) {
        if (tToggleU) {
            void* togs = ComponentsIn(go, tToggleU);
            for (size_t i = 0; i < ArrayLen(togs); ++i) {
                Call(mDestroyImmediate, nullptr, {ArrayAt(togs, i)});
            }
        }
        void* allBtns = ComponentsIn(go, tButton);
        for (size_t i = 0; i < ArrayLen(allBtns); ++i) {
            void* b = ArrayAt(allBtns, i);
            if (b && GameObjectOf(b) != go) {
                Call(mDestroyImmediate, nullptr, {b}); // descendant would eat the press
            }
        }
        if (tCanvasGroup) {
            void* core = Image("UnityEngine.CoreModule");
            void* cgCls = core ? classFromName(core, "UnityEngine", "CanvasGroup") : nullptr;
            void* setAlpha = Method(cgCls, "set_alpha", 1);
            void* setBlocks = Method(cgCls, "set_blocksRaycasts", 1);
            void* cgs = ComponentsIn(go, tCanvasGroup);
            float one = 1.f;
            bool yes = true;
            for (size_t i = 0; i < ArrayLen(cgs); ++i) {
                if (setAlpha) Call(setAlpha, ArrayAt(cgs, i), {&one});
                if (mSetInteractable) Call(mSetInteractable, ArrayAt(cgs, i), {&yes});
                if (setBlocks) Call(setBlocks, ArrayAt(cgs, i), {&yes});
            }
        }
        void* arr = ComponentsIn(go, tGraphic);
        bool yes = true, no = false;
        void* raycast = Method(cGraphic, "set_raycastTarget", 1);
        for (size_t i = 0; i < ArrayLen(arr); ++i) {
            void* g = ArrayAt(arr, i);
            void* gGo = g ? GameObjectOf(g) : nullptr;
            bool indicator = gGo && gGo != go && IsIndicator(Call(mGetName, gGo, {}));
            Call(raycast, g, {indicator ? &no : &yes});
        }
        void* buttons = ComponentsIn(go, tButton, false); // root only, like MakeClickable
        void* btn = ArrayLen(buttons) ? ArrayAt(buttons, 0) : Call(mAddComponent, go, {tButton});
        if (btn) {
            int32_t none = 0; // Selectable.Transition.None: never tinted grey/disabled
            Call(mSetTransition, btn, {&none});
            if (mSetInteractable) {
                Call(mSetInteractable, btn, {&yes});
            }
        }
        ClearOptionBoxes(go); // grey rectangle behind the option -> transparent
    }
    // The option GameObject in `rowT` that contains `label` (same walk as
    // CloneOptionCard's template search).
    static void* OptionOf(void* label, void* rowT) {
        for (void* a = Transform(label); a; a = TransformParent(a)) {
            if (TransformParent(a) == rowT) {
                return GameObjectOf(a);
            }
        }
        return nullptr;
    }
    static void BuildOption(void* gqLabel) {
        void* srcCard = SourceCard(gqLabel);
        if (!srcCard) {
            Log("[Ultra] Graphics Quality card not found");
            return;
        }
        void* cardGo = GameObjectOf(srcCard);
        void* low = LabelUnder(cardGo, L"Low");
        void* medium = LabelUnder(cardGo, L"Medium");
        void* high = LabelUnder(cardGo, L"High");
        if (!low || !high) {
            Log("[Ultra] Low/High labels not found");
            return;
        }
        void *lowT = Transform(low), *highT = Transform(high), *rowT = nullptr;
        for (void* a = TransformParent(lowT); a; a = TransformParent(a)) {
            if (IsChildOf(highT, a)) {
                rowT = a;
                break;
            }
        }
        if (!rowT) {
            Log("[Ultra] option row not found");
            return;
        }
        row = rowT;
        stockOptions.clear();
        stockLabels.clear();
        void* labels[3] = {low, medium, high};
        for (void* label : labels) {
            if (!label) {
                continue;
            }
            if (void* opt = OptionOf(label, rowT)) {
                stockOptions.push_back(opt);
                stockLabels.push_back(label);
            }
        }
        void* highOption = OptionOf(high, rowT);
        if (!highOption) {
            Log("[Ultra] High option not found");
            return;
        }
        // Capture the stock selected/unselected label colours before touching
        // anything, so Ultra matches the row exactly. If no stock indicator is
        // on, leave label colours alone entirely (indicator only).
        haveLabelColors = false;
        if (fFontColor >= 0) {
            for (size_t i = 0; i < stockOptions.size(); ++i) {
                if (IndicatorOn(stockOptions[i])) {
                    selectedLabelColor = At<Color>(stockLabels[i], fFontColor);
                    haveLabelColors = true;
                } else if (!haveLabelColors || i + 1 == stockOptions.size()) {
                    unselectedLabelColor = At<Color>(stockLabels[i], fFontColor);
                }
            }
        }
        // Adopt an existing Ultra option (settings page rebuilt) instead of
        // cloning a second one into the row.
        int32_t count = Unbox<int32_t>(Call(mChildCount, rowT, {}), 0);
        for (int32_t i = 0; i < count; ++i) {
            void* child = Call(mGetChild, rowT, {&i});
            void* childGo = child ? GameObjectOf(child) : nullptr;
            if (childGo && StrEq(Call(mGetName, childGo, {}), L"FluxOptU0")) {
                option = childGo;
                optionLabel = LabelUnder(option, L"Ultra");
                EnsureClickable(option); // page rebuild may have re-greyed/disabled it
                if (optionLabel && !StrEq(TmpText(optionLabel), L"Ultra")) {
                    SetText(optionLabel, "Ultra");
                }
                RefreshIndicators();
                Log("[Ultra] adopted existing Ultra option");
                return;
            }
        }
        void* clone = Clone(highOption);
        if (!clone) {
            Log("[Ultra] cloning High option failed");
            return;
        }
        StripGameBehaviours(clone); // cannot drive the stock quality applier
        SetName(clone, "FluxOptU0");
        void* cloneT = Call(mGoTransform, clone, {});
        bool keepWorld = false, on = true;
        Call(mSetParent, cloneT, {rowT, &keepWorld});
        int32_t afterHigh = Unbox<int32_t>(Call(mGetSibling, Transform(highOption), {}), 0) + 1;
        Call(mSetSibling, cloneT, {&afterHigh});
        Call(mSetActive, clone, {&on});
        void* texts = ComponentsIn(clone, tTmpText);
        optionLabel = ArrayLen(texts) ? ArrayAt(texts, 0) : nullptr;
        for (size_t i = 0; i < ArrayLen(texts); ++i) {
            SetText(ArrayAt(texts, i), "Ultra"); // every label: no leftover "High"
        }
        EnsureClickable(clone);
        if (mForceRebuild) {
            Call(mForceRebuild, nullptr, {rowT}); // 4th option gets real size/position now
        }
        option = clone;
        RefreshIndicators(); // clone copied High's indicator state; correct it
        Log("[Ultra] Ultra option added after High (row children=%d, label colours %s)",
            Unbox<int32_t>(Call(mChildCount, rowT, {}), 0),
            haveLabelColors ? "captured" : "left to game");
    }

    // ---- adaptive controller (main thread, from the PerformUpdate pump) ----------
    static void Tick() {
        ULONGLONG now = GetTickCount64();
        if (lastFrameTick && now > lastFrameTick && now - lastFrameTick < 250) {
            frameEmaMs = frameEmaMs * 0.95 + double(now - lastFrameTick) * 0.05;
        }
        lastFrameTick = now;
        // Realtime settings sync (250 ms poll, no scans): the game repaints this
        // row on its own schedule and stock radios may be Toggles, so Button.Press
        // alone misses picks. If a stock indicator lights while Ultra is selected,
        // the player picked Low/Medium/High: deselect. Keep our label/interactable
        // state correct if the game repainted the clone.
        if (now - lastSyncTick >= 250) {
            lastSyncTick = now;
            if (option && Alive(option)) {
                if (optionLabel && Alive(optionLabel) &&
                    !StrEq(TmpText(optionLabel), L"Ultra")) {
                    SetText(optionLabel, "Ultra");
                }
                void* btns = ComponentsIn(option, tButton, false);
                bool yes = true;
                if (ArrayLen(btns) && mSetInteractable) {
                    Call(mSetInteractable, ArrayAt(btns, 0), {&yes});
                }
                if (selected) {
                    for (void* stock : stockOptions) {
                        if (IndicatorOn(stock)) {
                            pendingDeselect = true;
                            break;
                        }
                    }
                } else if (IndicatorOn(option)) {
                    RefreshIndicators();
                }
            }
        }
        if (!selected) {
            return;
        }
        // Minimized / unfocused / 0-size swapchain: never ResizeBuffers or re-assert
        // knobs into a dead surface (minimize-during-loading crash). Loading itself
        // keeps running via runInBackground (set in ResolveGraphics).
        if ((mAppFocused && !Unbox<bool>(Call(mAppFocused, nullptr, {}), true)) ||
            (mScreenWidth && Unbox<int32_t>(Call(mScreenWidth, nullptr, {}), 1) <= 0) ||
            (mScreenHeight && Unbox<int32_t>(Call(mScreenHeight, nullptr, {}), 1) <= 0)) {
            lastFrameTick = 0; // frame EMA must not learn the minimized gap
            return;
        }
        // The game re-applies its own preset on scene loads; re-assert the
        // maxed knobs and camera opt-in on a slow timer, never per frame.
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
        if (frameEmaMs > 19.2) { // below ~52 fps: trade scale, then MSAA
            fastWindows = 0;
            if (renderScale > kScaleMin + 0.001f) {
                renderScale = (std::max)(kScaleMin, renderScale - kScaleStep);
                ApplyScale(false);
            } else if (antiAliasing > 2) {
                antiAliasing /= 2;
                ApplyKnobs();
                Log("[Ultra] still slow at %.2f scale; MSAA lowered to %d", renderScale,
                    antiAliasing);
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

    // ---- hooks ---------------------------------------------------------------------
    static void TmpOnEnable(void* t, void* method) {
        __try {
            if (StrEq(TmpText(t), L"Graphics Quality")) {
                pendingLabel = t; // always: adopt-or-rebuild on every page open
            }
            if (uiFixClassify) {
                uiFixClassify(t); // pooled labels that enable without set_text
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        tmpOnEnableOriginal(t, method);
    }
    static void ButtonPress(void* button, void* method) {
        __try {
            void* go = GameObjectOf(button);
            void* name = go ? Call(mGetName, go, {}) : nullptr;
            if (StrStarts(name, L"FluxOptU")) {
                pendingSelect = true; // applied next frame, outside Press dispatch
                return;               // our option: no game action attached
            }
            if (selected && row && Alive(row) && Alive(option)) {
                // A stock option in the same row was picked: Ultra turns off and
                // the original Press below lets the game apply Low/Medium/High.
                for (void* a = Transform(button); a; a = TransformParent(a)) {
                    if (a == row) {
                        pendingDeselect = true;
                        break;
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        buttonPressOriginal(button, method);
    }
    static void PerformUpdate(void* instance, void* method) {
        performUpdateOriginal(instance, method);
        if (!hooksActive) {
            return;
        }
        __try {
            if (pendingLabel) {
                void* label = pendingLabel;
                pendingLabel = nullptr;
                if (Alive(label)) {
                    BuildOption(label); // adopts existing Ultra, rebuilds if row was remade
                }
            }
            if (pendingSelect) {
                pendingSelect = false;
                SelectUltra();
            }
            if (pendingDeselect) {
                pendingDeselect = false;
                DeselectUltra();
            }
            Tick();
            if (uiFixPump) {
                uiFixPump(); // UiFix (report-card/limited-time hide, Daily default)
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Ultra] pump fault");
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
        if (!cObject) cObject = classFromName(core, "UnityEngine", "Object");
        if (!cComponent) cComponent = classFromName(core, "UnityEngine", "Component");
        if (!cGameObject) cGameObject = classFromName(core, "UnityEngine", "GameObject");
        if (!cTransform) cTransform = classFromName(core, "UnityEngine", "Transform");
        if (!cRectTransform) cRectTransform = classFromName(core, "UnityEngine", "RectTransform");
        if (!cGraphic) cGraphic = classFromName(ui, "UnityEngine.UI", "Graphic");
        if (!cImage) cImage = classFromName(ui, "UnityEngine.UI", "Image");
        if (!cRawImage) cRawImage = classFromName(ui, "UnityEngine.UI", "RawImage");
        if (!cButton) cButton = classFromName(ui, "UnityEngine.UI", "Button");
        if (!cSelectable) cSelectable = classFromName(ui, "UnityEngine.UI", "Selectable");
        if (!cCanvasRegistry)
            cCanvasRegistry = classFromName(ui, "UnityEngine.UI", "CanvasUpdateRegistry");
        if (!cTmpText) cTmpText = classFromName(tmp, "TMPro", "TMP_Text");
        if (!cTmpUgui) cTmpUgui = classFromName(tmp, "TMPro", "TextMeshProUGUI");

        if (fCachedPtr < 0) fCachedPtr = FieldOffset(cObject, "m_CachedPtr");
        if (fColor < 0) fColor = FieldOffset(cGraphic, "m_Color");
        if (fFontColor < 0) fFontColor = FieldOffset(cTmpText, "m_fontColor");
        if (fText < 0) fText = FieldOffset(cTmpText, "m_text");

        if (!mGetGameObject) mGetGameObject = Method(cComponent, "get_gameObject", 0);
        if (!mGetTransform) mGetTransform = Method(cComponent, "get_transform", 0);
        if (!mGetParent) mGetParent = Method(cTransform, "get_parent", 0);
        if (!mSetParent) mSetParent = Method(cTransform, "SetParent", 2);
        if (!mGetSibling) mGetSibling = Method(cTransform, "GetSiblingIndex", 0);
        if (!mSetSibling) mSetSibling = Method(cTransform, "SetSiblingIndex", 1);
        if (!mChildCount) mChildCount = Method(cTransform, "get_childCount", 0);
        if (!mGetChild) mGetChild = Method(cTransform, "GetChild", 1);
        if (!mGoTransform) mGoTransform = Method(cGameObject, "get_transform", 0);
        if (!mSetActive) mSetActive = Method(cGameObject, "SetActive", 1);
        if (!mGetComponents) mGetComponents = Method(cGameObject, "GetComponentsInternal", 6);
        if (!mAddComponent) mAddComponent = Method(cGameObject, "AddComponent", 1);
        if (!mSetName) mSetName = Method(cObject, "set_name", 1);
        if (!mGetName) mGetName = Method(cObject, "get_name", 0);
        if (!mClone) mClone = Method(cObject, "Internal_CloneSingle", 1);
        if (!mDestroy) mDestroy = Method(cObject, "Destroy", 1);
        if (!mDestroyImmediate) mDestroyImmediate = Method(cObject, "DestroyImmediate", 1);
        if (!mTmpSetText) mTmpSetText = Method(cTmpText, "set_text", 1);
        if (!mTmpSetColor) mTmpSetColor = Method(cTmpText, "set_color", 1);
        if (!mSetColor) mSetColor = Method(cGraphic, "set_color", 1);
        if (!mSetTransition) mSetTransition = Method(cSelectable, "set_transition", 1);
        // TypeOf is defined later in Themes.inc; inline it here.
        if (!tGraphic && cGraphic) tGraphic = typeObject(classType(cGraphic));
        if (!tComponent && cComponent) tComponent = typeObject(classType(cComponent));
        if (!tTmpText && cTmpText) tTmpText = typeObject(classType(cTmpText));
        if (!tButton && cButton) tButton = typeObject(classType(cButton));
        mGetActiveSelf = Method(cGameObject, "get_activeSelf", 0);
        mSetInteractable = Method(cSelectable, "set_interactable", 1);
        void* cToggle = classFromName(ui, "UnityEngine.UI", "Toggle");
        if (cToggle) tToggleU = typeObject(classType(cToggle));
        void* cCanvasGroup = classFromName(core, "UnityEngine", "CanvasGroup");
        if (cCanvasGroup) tCanvasGroup = typeObject(classType(cCanvasGroup));
        void* cLayout = classFromName(ui, "UnityEngine.UI", "LayoutRebuilder");
        mForceRebuild = Method(cLayout, "ForceRebuildLayoutImmediate", 1);

        bool ok = mGetGameObject && mGetTransform && mGetParent && mSetParent && mGetSibling &&
                  mSetSibling && mChildCount && mGetChild && mGoTransform && mSetActive &&
                  mGetComponents && mAddComponent && mSetName && mGetName && mClone &&
                  mDestroyImmediate && mTmpSetText && mTmpSetColor && mSetTransition && tGraphic &&
                  tComponent && tTmpText && tButton && fText >= 0 && fCachedPtr >= 0;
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
        // Loading: keep the main loop (and async loading) running while minimized
        // instead of pausing mid-load, and give background loading high priority +
        // a bigger async-upload slice/buffer so bundles finish faster. All optional.
        void* cApp = core ? classFromName(core, "UnityEngine", "Application") : nullptr;
        void* setRunBg = Method(cApp, "set_runInBackground", 1);
        bool yes = true;
        if (setRunBg) Call(setRunBg, nullptr, {&yes});
        void* setBgPrio = Method(cApp, "set_backgroundLoadingPriority", 1);
        int32_t high = 2; // ThreadPriority.High
        if (setBgPrio) Call(setBgPrio, nullptr, {&high});
        mAppFocused = Method(cApp, "get_isFocused", 0);
        void* cScreen = core ? classFromName(core, "UnityEngine", "Screen") : nullptr;
        mScreenWidth = Method(cScreen, "get_width", 0);
        mScreenHeight = Method(cScreen, "get_height", 0);
        void* setSlice = Method(quality, "set_asyncUploadTimeSlice", 1);
        float slice = 4.f; // ms/frame for async texture upload (default 2)
        if (setSlice) Call(setSlice, nullptr, {&slice});
        void* setBuf = Method(quality, "set_asyncUploadBufferSize", 1);
        int32_t bufMb = 32; // default 16
        if (setBuf) Call(setBuf, nullptr, {&bufMb});
        Log("[Ultra] loading runInBackground=%d bgPriority=%d asyncUpload slice=%d buf=%d",
            !!setRunBg, !!setBgPrio, !!setSlice, !!setBuf);
        void* xrImage = Image("UnityEngine.XRModule");
        void* xr = xrImage ? classFromName(xrImage, "UnityEngine.XR", "XRSettings") : nullptr;
        mXrActive = Method(xr, "get_isDeviceActive", 0);
        Log("[Ultra] APIs quality=%d (aa=%d lights=%d shadow=%d lod=%d cascades=%d aniso=%d "
            "tex=%d) scaler=%d camera=%d xr=%d",
            !!quality, !!qSetAntiAliasing, !!qSetPixelLightCount, !!qSetShadowDistance,
            !!qSetLodBias, !!qSetShadowCascades, !!qSetAnisotropic, !!qSetTextureLimit,
            !!mResizeBuffers, !!mSetAllowDynamic, !!mXrActive);
        if (!mResizeBuffers) {
            Log("[Ultra] ScalableBufferManager unavailable (stripped?): Ultra = maxed knobs "
                "only, no upscaling");
        }
    }
    // Called once from a main-thread hook after IL2CPP is initialized
    // (Patches::Send, next to QuitFix::Start/TextFix::Start).
    static void Start() {
        if (!apiReady || InterlockedCompareExchange(&started, 1, 0) != 0) {
            return;
        }
        __try {
            if (!ResolveShared()) {
                return;
            }
            ResolveGraphics();
            LoadSelected();
            if (codeSlot < 0) {
                void* probe[4] = {Method(cGraphic, "OnEnable", 0), Method(cTmpUgui, "OnEnable", 0),
                                  Method(cButton, "Press", 0),
                                  Method(cCanvasRegistry, "PerformUpdate", 0)};
                FindCodeSlot(probe, 4);
            }
            bool hooks =
                HookMethod(Method(cTmpUgui, "OnEnable", 0), reinterpret_cast<void*>(TmpOnEnable),
                           reinterpret_cast<void**>(&tmpOnEnableOriginal),
                           "Ultra TextMeshProUGUI.OnEnable") &&
                HookMethod(Method(cButton, "Press", 0), reinterpret_cast<void*>(ButtonPress),
                           reinterpret_cast<void**>(&buttonPressOriginal), "Ultra Button.Press") &&
                HookMethod(Method(cCanvasRegistry, "PerformUpdate", 0),
                           reinterpret_cast<void*>(PerformUpdate),
                           reinterpret_cast<void**>(&performUpdateOriginal),
                           "Ultra CanvasUpdateRegistry.PerformUpdate");
            hooksActive = hooks;
            Log("[Ultra] %s; selected=%d", hooks ? "ready" : "hooks failed", selected);
            if (hooks && selected) {
                ApplyKnobs();
                ApplyScale(true);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Ultra] startup fault; Ultra disabled");
        }
    }
}
