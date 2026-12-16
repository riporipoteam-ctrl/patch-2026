// Native Ultra radio and adaptive spatial scaling; no temporal reconstruction.
// All retained Unity objects are rooted by UiRuntime until scene invalidation.
namespace Themes {
    namespace Ultra {
        // ---- state ---------------------------------------------------------------
        static volatile LONG started = 0;
        static bool hooksActive = false;
        static bool selected = false;
        static int buildTries = 0;
        static void* pendingLabel = nullptr; // a "Graphics Quality" label that just enabled
        static void* option = nullptr;       // our cloned "Ultra" option GameObject
        static void* optionLabel = nullptr;
        static void* row = nullptr;             // Transform holding Low/Medium/High/Ultra
        static std::vector<void*> stockOptions; // Low/Medium/High option GameObjects
        static std::vector<void*> stockLabels;
        static bool haveLabelColors = false;
        static Color selectedLabelColor{0.91f, 0.36f, 0.18f, 1.f};
        static Color unselectedLabelColor{1.f, 1.f, 1.f, 1.f};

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
        static void *mSetInteractable = nullptr, *mForceRebuild = nullptr;
        static void *tToggleU = nullptr, *tCanvasGroup = nullptr;
        static void *mScreenWidth = nullptr, *mScreenHeight = nullptr, *mAppFocused = nullptr;

        static void (*buttonPressOriginal)(void*, void*) = nullptr;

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
        static void* LabelUnder(void* go, const wchar_t* text) {
            void* labels = ComponentsIn(go, tTmpText);
            for (size_t i = 0; i < ArrayLen(labels); ++i) {
                void* label = ArrayAt(labels, i);
                if (StrEq(TmpText(label), text)) {
                    return label;
                }
            }
            return nullptr;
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
                    if (StrEq(text, L"High")) {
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

        // DLL-relative patch INI; preserve all operator settings.
        static void LoadSelected() {
            selected =
                GetPrivateProfileIntW(L"config", L"UltraGraphics", 0, UiRuntime::IniPath().c_str()) != 0;
        }
        static void SaveSelected() {
            if (!WritePrivateProfileStringW(L"config", L"UltraGraphics", selected ? L"1" : L"0",
                                            UiRuntime::IniPath().c_str())) {
                Log("[Ultra] could not persist UltraGraphics");
            }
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
            Log("[Ultra] selected: maxed knobs, adaptive render scale %.2f-%.2f (upscaling %s)", kScaleMin,
                kScaleMax, mResizeBuffers ? "on" : "unavailable in this build");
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
                    if (setAlpha) {
                        Call(setAlpha, ArrayAt(cgs, i), {&one});
                    }
                    void* setCgInteractable = Method(cgCls, "set_interactable", 1);
                    if (setCgInteractable) {
                        Call(setCgInteractable, ArrayAt(cgs, i), {&yes});
                    }
                    if (setBlocks) {
                        Call(setBlocks, ArrayAt(cgs, i), {&yes});
                    }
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
            row = rowT;
            stockOptions.clear();
            stockLabels.clear();
            void* labels[3] = {low, medium, high};
            for (void* label : labels) {
                if (!label) {
                    continue;
                }
                if (void* opt = OptionOf(label, rowT)) {
                    if (!UiRuntime::Remember(opt) || !UiRuntime::Remember(label)) {
                        return false;
                    }
                    stockOptions.push_back(opt);
                    stockLabels.push_back(label);
                }
            }
            void* highOption = OptionOf(high, rowT);
            if (!highOption) {
                Log("[Ultra] High option not found");
                return false;
            }
            // Card discovery tolerates decoration outside the option. The clone
            // itself must still satisfy the stricter mutation preflight before
            // StripGameBehaviours or any recursive component enumerator runs.
            int optionBudget = 96;
            if (!SmallTree(highOption, 0, optionBudget)) {
                if (buildTries <= 1 || buildTries == 20) {
                    Log("[Ultra] High option exceeds mutation subtree bounds");
                }
                return false;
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
                    if (!UiRuntime::Remember(childGo)) {
                        return false;
                    }
                    option = childGo;
                    optionLabel = LabelUnder(option, L"Ultra");
                    if (!UiRuntime::Remember(optionLabel)) {
                        return false;
                    }
                    EnsureClickable(option); // page rebuild may have re-greyed/disabled it
                    if (optionLabel && !StrEq(TmpText(optionLabel), L"Ultra")) {
                        SetText(optionLabel, "Ultra");
                    }
                    RefreshIndicators();
                    Log("[Ultra] adopted existing Ultra option");
                    return true;
                }
            }
            void* clone = Clone(highOption);
            if (!clone) {
                Log("[Ultra] cloning High option failed");
                return false;
            }
            if (!UiRuntime::Remember(clone)) {
                return false;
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
            if (!UiRuntime::Remember(optionLabel)) {
                return false;
            }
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
            return true;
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
            pendingLabel = option = optionLabel = row = nullptr;
            buildTries = 0;
            stockOptions.clear();
            stockLabels.clear();
            haveLabelColors = false;
            lastFrameTick = lastEvalTick = lastReassertTick = 0;
            appliedScale = -1.f;
        }
        static void Observe(void* label, void* value) {
            if (hooksActive && UiRuntime::OnOwnerThread() && StrEq(value, L"Graphics Quality") &&
                UiRuntime::Remember(label)) {
                if (pendingLabel != label) {
                    buildTries = 0;
                }
                pendingLabel = label;
            }
        }
        static bool Route(void* component) {
            void* go = GameObjectOf(component);
            if (go == option) {
                SelectUltra();
                return true;
            }
            if (selected) {
                for (void* stock : stockOptions) {
                    if (go == stock) {
                        DeselectUltra();
                        break;
                    }
                }
            }
            return false;
        }
        static void ButtonPress(void* button, void* method) {
            __try {
                if (hooksActive && UiRuntime::Ready() && Route(button)) {
                    return;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                UiRuntime::Fault();
            }
            buttonPressOriginal(button, method);
        }
        static void (*toggleOriginal)(void*, bool, void*) = nullptr;
        static void ToggleSet(void* toggle, bool on, void* method) {
            __try {
                if (on && hooksActive && UiRuntime::Ready()) {
                    Route(toggle);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                UiRuntime::Fault();
            }
            toggleOriginal(toggle, on, method);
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
            if (!cRectTransform) {
                cRectTransform = classFromName(core, "UnityEngine", "RectTransform");
            }
            if (!cGraphic) {
                cGraphic = classFromName(ui, "UnityEngine.UI", "Graphic");
            }
            if (!cImage) {
                cImage = classFromName(ui, "UnityEngine.UI", "Image");
            }
            if (!cRawImage) {
                cRawImage = classFromName(ui, "UnityEngine.UI", "RawImage");
            }
            if (!cButton) {
                cButton = classFromName(ui, "UnityEngine.UI", "Button");
            }
            if (!cSelectable) {
                cSelectable = classFromName(ui, "UnityEngine.UI", "Selectable");
            }
            if (!cCanvasRegistry) {
                cCanvasRegistry = classFromName(ui, "UnityEngine.UI", "CanvasUpdateRegistry");
            }
            if (!cTmpText) {
                cTmpText = classFromName(tmp, "TMPro", "TMP_Text");
            }
            if (!cTmpUgui) {
                cTmpUgui = classFromName(tmp, "TMPro", "TextMeshProUGUI");
            }

            if (fCachedPtr < 0) {
                fCachedPtr = FieldOffset(cObject, "m_CachedPtr");
            }
            if (fColor < 0) {
                fColor = FieldOffset(cGraphic, "m_Color");
            }
            if (fFontColor < 0) {
                fFontColor = FieldOffset(cTmpText, "m_fontColor");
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
            if (!mSetParent) {
                mSetParent = Method(cTransform, "SetParent", 2);
            }
            if (!mGetSibling) {
                mGetSibling = Method(cTransform, "GetSiblingIndex", 0);
            }
            if (!mSetSibling) {
                mSetSibling = Method(cTransform, "SetSiblingIndex", 1);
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
            if (!mSetActive) {
                mSetActive = Method(cGameObject, "SetActive", 1);
            }
            if (!mGetComponents) {
                mGetComponents = Method(cGameObject, "GetComponentsInternal", 6);
            }
            if (!mAddComponent) {
                mAddComponent = Method(cGameObject, "AddComponent", 1);
            }
            if (!mSetName) {
                mSetName = Method(cObject, "set_name", 1);
            }
            if (!mGetName) {
                mGetName = Method(cObject, "get_name", 0);
            }
            if (!mClone) {
                mClone = Method(cObject, "Internal_CloneSingle", 1);
            }
            if (!mDestroy) {
                mDestroy = Method(cObject, "Destroy", 1);
            }
            if (!mDestroyImmediate) {
                mDestroyImmediate = Method(cObject, "DestroyImmediate", 1);
            }
            if (!mTmpSetText) {
                mTmpSetText = Method(cTmpText, "set_text", 1);
            }
            if (!mTmpSetColor) {
                mTmpSetColor = Method(cTmpText, "set_color", 1);
            }
            if (!mSetColor) {
                mSetColor = Method(cGraphic, "set_color", 1);
            }
            if (!mSetTransition) {
                mSetTransition = Method(cSelectable, "set_transition", 1);
            }
            // TypeOf is defined later in Themes.inc; inline it here.
            if (!tGraphic && cGraphic) {
                tGraphic = typeObject(classType(cGraphic));
            }
            if (!tComponent && cComponent) {
                tComponent = typeObject(classType(cComponent));
            }
            if (!tTmpText && cTmpText) {
                tTmpText = typeObject(classType(cTmpText));
            }
            if (!tButton && cButton) {
                tButton = typeObject(classType(cButton));
            }
            mGetActiveSelf = Method(cGameObject, "get_activeSelf", 0);
            mSetInteractable = Method(cSelectable, "set_interactable", 1);
            void* cToggle = classFromName(ui, "UnityEngine.UI", "Toggle");
            if (cToggle) {
                tToggleU = typeObject(classType(cToggle));
            }
            void* cCanvasGroup = classFromName(core, "UnityEngine", "CanvasGroup");
            if (cCanvasGroup) {
                tCanvasGroup = typeObject(classType(cCanvasGroup));
            }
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
                LoadSelected();
                if (codeSlot != 11) {
                    return; // measured native body slot only
                }
                bool hooks = HookMethod(Method(cButton, "Press", 0), reinterpret_cast<void*>(ButtonPress),
                                        reinterpret_cast<void**>(&buttonPressOriginal), "Ultra Button.Press");
                void* ui = Image("UnityEngine.UI");
                void* toggle = ui ? classFromName(ui, "UnityEngine.UI", "Toggle") : nullptr;
                hooks = HookMethod(Method(toggle, "set_isOn", 1), reinterpret_cast<void*>(ToggleSet),
                                   reinterpret_cast<void**>(&toggleOriginal), "Ultra Toggle.set_isOn") &&
                        hooks;
                hooksActive = hooks;
                UiRuntime::clearUltra = &Clear;
                UiRuntime::pumpUltra = &Pump;
                Log("[Ultra] ready=%d selected=%d", hooks, selected);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                UiRuntime::Fault();
                Log("[Ultra] startup fault; Ultra disabled");
            }
        }
    }

}
