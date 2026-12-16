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
        static constexpr float kScaleMin = 0.45f;
        static constexpr float kScaleMax = 1.00f;
        static constexpr float kScaleStep = 0.10f;
        static float renderScale = kScaleStart;
        static float appliedScale = -1.f;
        static double frameEmaMs = 16.7;
        static ULONGLONG lastFrameTick = 0, lastEvalTick = 0, lastReassertTick = 0;
        static ULONGLONG lastEffectiveLog = 0;
        static int fastWindows = 0, slowWindows = 0, performanceTier = 0;
        static float scaleFloor = 0.60f;
        static ULONGLONG lastTierTick = 0, lastApplyLog = 0;

        // Finite high-quality targets, not invented hardware-dependent "maximums".
        // Getter/setter readback distinguishes missing, rejected and clamped APIs.
        enum class Kind { Integer, Float, Boolean };
        struct Knob {
            const char* name;
            Kind kind;
            double target;
            void* get = nullptr;
            void* set = nullptr;
            bool rejected = false;
        };
        static Knob knobs[] = {
            {"antiAliasing", Kind::Integer, 8},
            {"pixelLightCount", Kind::Integer, 8},
            {"shadows", Kind::Integer, 2}, // All
            {"shadowDistance", Kind::Float, 300},
            {"shadowResolution", Kind::Integer, 3}, // VeryHigh
            {"shadowCascades", Kind::Integer, 4},
            {"lodBias", Kind::Float, 4},
            {"anisotropicFiltering", Kind::Integer, 2}, // ForceEnable
            {"masterTextureLimit", Kind::Integer, 0},
            {"softParticles", Kind::Boolean, 1},
            {"realtimeReflectionProbes", Kind::Boolean, 1},
            {"vSyncCount", Kind::Integer, 0},
            {"targetFrameRate", Kind::Integer, -1},
        };
        static void *mQualityLevel = nullptr, *mGpuMemory = nullptr, *mGraphicsApi = nullptr;
        static void *mWidthScale = nullptr, *mHeightScale = nullptr;
        static int lastQuality = -1;
        static double savedVsync = -999, savedFps = -999;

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
        static bool Read(Knob& knob, double& value) {
            bool ok = false;
            void* boxed = Call(knob.get, nullptr, {}, &ok);
            if (!ok || !boxed) {
                return false;
            }
            if (knob.kind == Kind::Float) {
                value = Unbox<float>(boxed, 0.f);
            } else if (knob.kind == Kind::Boolean) {
                value = Unbox<bool>(boxed, false) ? 1 : 0;
            } else {
                value = Unbox<int32_t>(boxed, 0);
            }
            return std::isfinite(value);
        }
        static void Write(Knob& knob, double value, bool& ok) {
            int32_t integer = static_cast<int32_t>(value);
            float real = static_cast<float>(value);
            bool boolean = value != 0;
            void* arg = knob.kind == Kind::Float     ? static_cast<void*>(&real)
                        : knob.kind == Kind::Boolean ? static_cast<void*>(&boolean)
                                                     : static_cast<void*>(&integer);
            Call(knob.set, nullptr, {arg}, &ok);
        }
        static void Effective(const char* phase) {
            int level = Unbox<int32_t>(Call(mQualityLevel, nullptr, {}), -1);
            Log("[Ultra] effective phase=%s qualityLevel=%d requestedScale=%.2f factors=%.3f/%.3f "
                "frameEmaMs=%.2f tier=%d (frame-time proxy, not GPU time)",
                phase, level, appliedScale, Unbox<float>(Call(mWidthScale, nullptr, {}), -1.f),
                Unbox<float>(Call(mHeightScale, nullptr, {}), -1.f), frameEmaMs, performanceTier);
            Log("[Ultra] effective graphicsDeviceType=%d",
                Unbox<int32_t>(Call(mGraphicsApi, nullptr, {}), -1));
            for (auto& knob : knobs) {
                double value = 0;
                bool ok = Read(knob, value);
                Log("[Ultra] effective %s=%g readable=%d target=%g writable=%d rejected=%d", knob.name, value,
                    ok, knob.target, !!knob.set, knob.rejected);
            }
        }
        static void ApplyKnobs() {
            bool canLog = GetTickCount64() - lastApplyLog >= 5000;
            bool changed = false;
            for (auto& knob : knobs) {
                if (!knob.set || !knob.get || knob.rejected) {
                    continue; // no unverifiable writes or repeated failed managed calls
                }
                double before = 0;
                if (!Read(knob, before)) {
                    knob.rejected = true;
                    Log("[Ultra] dropped %s: getter failed", knob.name);
                    continue;
                }
                if (fabs(before - knob.target) < 0.001) {
                    continue;
                }
                bool ok = false;
                Write(knob, knob.target, ok);
                double after = 0;
                if (!ok || !Read(knob, after) || fabs(after - knob.target) > 0.001) {
                    knob.rejected = true;
                    Log("[Ultra] dropped %s requested=%g readback=%g invokeOk=%d (unsupported/clamped)",
                        knob.name, knob.target, after, ok);
                } else {
                    changed = true;
                    if (canLog) {
                        Log("[Ultra] applied %s %g -> %g", knob.name, before, after);
                    }
                }
            }
            if (changed && canLog) {
                lastApplyLog = GetTickCount64();
            }
        }
        static void SetPerformanceTier(int tier, const char* reason) {
            if (tier == performanceTier) {
                return;
            }
            performanceTier = tier;
            // Runtime-supported knobs only. Strong machines always recover the
            // complete Ultra targets; missing/clamped setters remain retired.
            knobs[0].target = tier >= 2 ? 2 : tier == 1 ? 4 : 8;
            knobs[1].target = tier == 3 ? 1 : tier == 2 ? 2 : tier == 1 ? 4 : 8;
            knobs[3].target = tier == 3 ? 30 : tier == 2 ? 60 : tier == 1 ? 150 : 300;
            knobs[5].target = tier >= 2 ? 2 : 4;
            knobs[6].target = tier == 3 ? 1 : tier == 2 ? 1.5 : tier == 1 ? 2 : 4;
            lastApplyLog = 0;
            ApplyKnobs();
            Log("[Ultra] performance tier=%d reason=%s frameEmaMs=%.2f scale=%.2f "
                "targets: aa=%g lights=%g shadowDistance=%g cascades=%g lod=%g",
                tier, reason, frameEmaMs, renderScale, knobs[0].target, knobs[1].target, knobs[3].target,
                knobs[5].target, knobs[6].target);
        }
        static float ScaleFloor(int memoryMb) {
            return memoryMb > 0 && memoryMb <= 2048   ? kScaleMin
                   : memoryMb > 0 && memoryMb <= 4096 ? 0.50f
                                                      : 0.60f;
        }
        static void Adapt(ULONGLONG now, bool scaleAllowed) {
            if (frameEmaMs > 19.2) { // sustained below ~52 fps; target is ~60
                fastWindows = 0;
                if (++slowWindows >= 2) {
                    slowWindows = 0;
                    if (scaleAllowed && renderScale > scaleFloor + 0.001f) {
                        renderScale = (std::max)(scaleFloor, renderScale - kScaleStep);
                    }
                    if ((renderScale <= scaleFloor + 0.001f || frameEmaMs > 33.3 || !mResizeBuffers ||
                         !scaleAllowed) &&
                        performanceTier < 3 && now - lastTierTick >= 2000) {
                        lastTierTick = now;
                        SetPerformanceTier(performanceTier + 1, "sustained-pressure");
                    }
                }
            } else if (frameEmaMs < 16.8) { // stable ~60 fps; probe recovery even under driver caps
                slowWindows = 0;
                if (++fastWindows >= 2) {
                    fastWindows = 0;
                    if (performanceTier > 0 && now - lastTierTick >= 2000) {
                        lastTierTick = now;
                        SetPerformanceTier(performanceTier - 1, "headroom-restored");
                    } else if (performanceTier == 0 && scaleAllowed) {
                        renderScale = (std::min)(kScaleMax, renderScale + kScaleStep);
                    }
                }
            } else {
                slowWindows = fastWindows = 0;
            }
        }
        static float InitialScale(int memoryMb) {
            return memoryMb > 0 && memoryMb <= 2048   ? 0.65f
                   : memoryMb > 0 && memoryMb <= 4096 ? 0.75f
                                                      : kScaleStart;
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
            AllowDynamicResolution();
            bool ok = false;
            Call(mResizeBuffers, nullptr, {&scale, &scale}, &ok);
            if (!ok) {
                Log("[Ultra] ResizeBuffers failed; disabling scaler for this process");
                mResizeBuffers = nullptr;
                return;
            }
            if (ok) {
                appliedScale = scale;
                float width = Unbox<float>(Call(mWidthScale, nullptr, {}), -1.f);
                float height = Unbox<float>(Call(mHeightScale, nullptr, {}), -1.f);
                if (width <= 0.f || height <= 0.f || fabsf(width - scale) > 0.04f ||
                    fabsf(height - scale) > 0.04f) {
                    float native = 1.f;
                    Call(mResizeBuffers, nullptr, {&native, &native});
                    mResizeBuffers = nullptr;
                    appliedScale = -1.f;
                    Log("[Ultra] dropped scaler: requested=%.2f factors=%.3f/%.3f; "
                        "restored native request (API unavailable/ignored)",
                        scale, width, height);
                    return;
                }
                Log("[Ultra] scale requested=%.2f factors=%.3f/%.3f (render-path effect unverified)", scale,
                    Unbox<float>(Call(mWidthScale, nullptr, {}), -1.f),
                    Unbox<float>(Call(mHeightScale, nullptr, {}), -1.f));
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
            Effective("native-High-before-Ultra");
            savedVsync = savedFps = -999;
            Read(knobs[11], savedVsync);
            Read(knobs[12], savedFps);
            int memoryMb = Unbox<int32_t>(Call(mGpuMemory, nullptr, {}), 0);
            renderScale = InitialScale(memoryMb);
            scaleFloor = ScaleFloor(memoryMb);
            SetPerformanceTier(0, "Ultra-selected");
            Log("[Ultra] initial scale=%.2f floor=%.2f graphicsMemoryMB=%d (capacity hint, not GPU speed)",
                renderScale, scaleFloor, memoryMb);
            frameEmaMs = 16.7;
            fastWindows = slowWindows = 0;
            ApplyKnobs();
            ApplyScale(true);
            Effective("Ultra-after-apply");
            lastEffectiveLog = GetTickCount64();
        }
        static void DeselectUltra() {
            if (!selected) {
                return;
            }
            selected = false;
            // Native Low/Medium owns quality knobs. Restore only our process-wide
            // pacing override, and only if nobody has changed it since our write.
            for (int i = 11; i <= 12; ++i) {
                double value = 0, saved = i == 11 ? savedVsync : savedFps;
                if (saved != -999 && Read(knobs[i], value) && value == knobs[i].target) {
                    bool ok = false;
                    Write(knobs[i], saved, ok);
                }
            }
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
            // All managed reads/writes stay on the 500 ms slow path. The frame
            // path above is timestamps/arithmetic only, with no managed boxing.
            if (now - lastReassertTick >= 500) {
                lastReassertTick = now;
                // Minimized / unfocused / 0-size swapchain: never ResizeBuffers or re-assert
                // knobs into an unavailable surface. Native loading policy is untouched.
                if ((mAppFocused && !Unbox<bool>(Call(mAppFocused, nullptr, {}), true)) ||
                    (mScreenWidth && Unbox<int32_t>(Call(mScreenWidth, nullptr, {}), 1) <= 0) ||
                    (mScreenHeight && Unbox<int32_t>(Call(mScreenHeight, nullptr, {}), 1) <= 0)) {
                    lastEvalTick = now;
                    lastFrameTick = 0; // frame EMA must not learn the minimized gap
                    return;
                }
                if (appliedScale < 0.f) {
                    ApplyScale(true);
                }
                int quality = Unbox<int32_t>(Call(mQualityLevel, nullptr, {}), -1);
                if (quality != lastQuality) {
                    lastQuality = quality;
                    Effective("quality-change-before-reassert");
                }
                ApplyKnobs();
                AllowDynamicResolution();
                // Native scene/preset code may reset buffer factors independently
                // of our cached requested scale. Reassert on this slow timer.
                float width = Unbox<float>(Call(mWidthScale, nullptr, {}), appliedScale);
                float height = Unbox<float>(Call(mHeightScale, nullptr, {}), appliedScale);
                if (fabsf(width - appliedScale) > 0.009f || fabsf(height - appliedScale) > 0.009f) {
                    ApplyScale(true);
                }
                if (now - lastEffectiveLog >= 10000) {
                    lastEffectiveLog = now;
                    Effective("steady");
                }
            }
            if (now - lastEvalTick < 500) {
                return;
            }
            lastEvalTick = now;
            Adapt(now, !VrActive());
            ApplyScale(false);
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
            void* app = core ? classFromName(core, "UnityEngine", "Application") : nullptr;
            for (auto& knob : knobs) {
                void* owner = !strcmp(knob.name, "targetFrameRate") ? app : quality;
                char getter[80]{}, setter[80]{};
                snprintf(getter, sizeof(getter), "get_%s", knob.name);
                snprintf(setter, sizeof(setter), "set_%s", knob.name);
                knob.get = Method(owner, getter, 0);
                knob.set = Method(owner, setter, 1);
                if (!strcmp(knob.name, "masterTextureLimit") && !knob.get) {
                    knob.get = Method(owner, "get_globalTextureMipmapLimit", 0);
                    knob.set = Method(owner, "set_globalTextureMipmapLimit", 1);
                }
                Log("[Ultra] API %s read=%d write=%d%s", knob.name, !!knob.get, !!knob.set,
                    knob.get && knob.set ? "" : " (dropped: unavailable)");
            }
            mQualityLevel = Method(quality, "GetQualityLevel", 0);
            void* info = core ? classFromName(core, "UnityEngine", "SystemInfo") : nullptr;
            mGpuMemory = Method(info, "get_graphicsMemorySize", 0);
            mGraphicsApi = Method(info, "get_graphicsDeviceType", 0);
            void* scaler = core ? classFromName(core, "UnityEngine", "ScalableBufferManager") : nullptr;
            mResizeBuffers = Method(scaler, "ResizeBuffers", 2);
            mWidthScale = Method(scaler, "get_widthScaleFactor", 0);
            mHeightScale = Method(scaler, "get_heightScaleFactor", 0);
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
            if (!mResizeBuffers) {
                Log("[Ultra] ScalableBufferManager unavailable: readback-supported quality overrides "
                    "only, no validated scaling");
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
