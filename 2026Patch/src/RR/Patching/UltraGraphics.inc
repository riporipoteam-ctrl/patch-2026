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
        static void* mQualityNames = nullptr;
        static void* mQualityLevel = nullptr;
        static void* mSetQualityLevel = nullptr;
        static int mSetQualityArgc = 0;
        static int highQualityIndex = -1;
        static bool qualityNamesTried = false;
        static void *cRadioModel = nullptr, *mRadioSelected = nullptr;
        struct RadioSource {
            void* model = nullptr;
        };
        static RadioSource radioSources[3];
        static void *cQualityToggle = nullptr, *mNativeMapping = nullptr;
        static void *mSettingsQuality = nullptr, *mHardwareOverride = nullptr;
        static void *mQualitySupported = nullptr, *mEnumToString = nullptr;
        static void* nativeControllers[3]{};
        static void (*qualityClickOriginal)(void*, void*) = nullptr;
        // Forward the exact zero-argument virtual callback. This is observation,
        // never a second click, a synthetic Toggle or a forced hardware override.
        static void QualityClick(void* self, void* method) {
            void* model = self ? At<void*>(self, 0x10) : nullptr;
            bool valid = model && !strcmp(ClassName(objectClass(model)), "SettingsModel");
            int before = valid ? Unbox<int32_t>(Call(mSettingsQuality, model, {}), -1) : -1;
            int mapping = Unbox<int32_t>(Call(mNativeMapping, self, {}), -1);
            bool blocked = valid && Unbox<bool>(Call(mHardwareOverride, model, {}), false);
            bool supported = Unbox<bool>(Call(mQualitySupported, self, {}), false);
            Log("[Ultra] native quality click received mapping=%d settingsBefore=%d hardwareOverride=%d "
                "platformSupported=%d",
                mapping, before, blocked, supported);
            qualityClickOriginal(self, method);
            int after = valid ? Unbox<int32_t>(Call(mSettingsQuality, model, {}), -1) : -1;
            Log("[Ultra] native quality click forwarded settingsAfter=%d engineLevel=%d", after,
                Unbox<int32_t>(Call(mQualityLevel, nullptr, {}), -1));
        }
        static ULONGLONG lastSelectionLog = 0;
        static ULONGLONG lastSyncTick = 0;

        // Ultra is fixed-quality, at native resolution regardless of frame time.
        static float appliedScale = -1.f;
        static double frameEmaMs = 16.7; // diagnostics only; never controls quality
        static ULONGLONG lastFrameTick = 0, lastReassertTick = 0;
        static ULONGLONG lastEffectiveLog = 0, lastApplyLog = 0;

        // Finite high-quality targets, not invented hardware-dependent "maximums".
        // Getter/setter readback distinguishes missing, rejected and clamped APIs.
        enum class Kind { Integer, Float, Boolean };
        struct Knob {
            const char* name;
            Kind kind;
            const double target;
            void* get = nullptr;
            void* set = nullptr;
            bool rejected = false;
            double strongest = 0;
            bool hasStrongest = false;
        };
        static Knob knobs[] = {
            {"antiAliasing", Kind::Integer, 8},
            {"pixelLightCount", Kind::Integer, 8},
            {"shadows", Kind::Integer, 2}, // All
            {"shadowDistance", Kind::Float, 300},
            {"shadowResolution", Kind::Integer, 3}, // VeryHigh
            {"shadowCascades", Kind::Integer, 4},
            {"shadowProjection", Kind::Integer, 1}, // CloseFit for crisper shadows
            {"lodBias", Kind::Float, 6},
            {"anisotropicFiltering", Kind::Integer, 2}, // ForceEnable
            {"masterTextureLimit", Kind::Integer, 0},
            {"softParticles", Kind::Boolean, 1},
            {"realtimeReflectionProbes", Kind::Boolean, 1},
            {"vSyncCount", Kind::Integer, 1},
            {"targetFrameRate", Kind::Integer, -1},
            {"maximumLODLevel", Kind::Integer, 0}, // highest-detail LOD allowed
            {"billboardsFaceCameraPosition", Kind::Boolean, 1},
        };
        static void* mGraphicsApi = nullptr;
        static void* rsClass = nullptr;
        static void *mAmbientGet = nullptr, *mAmbientSet = nullptr;
        static void *mReflectionGet = nullptr, *mReflectionSet = nullptr;
        static bool atmoCaptured = false, atmoChanged = false, atmoReflectionChanged = false;
        static double atmoAmbientOriginal = 1.0, atmoReflectionOriginal = 1.0;
        static void *mWidthScale = nullptr, *mHeightScale = nullptr;
        static int lastQuality = -1;
        static double savedVsync = -999, savedFps = -999;

        static void* mResizeBuffers = nullptr; // ScalableBufferManager.ResizeBuffers(float,float)
        static void *cCamera = nullptr, *mCameraMain = nullptr, *mSetAllowDynamic = nullptr;
        static void* mGetAllowDynamic = nullptr;
        static void *mGetAllowMSAA = nullptr, *mSetAllowMSAA = nullptr, *mGetAllowHDR = nullptr,
                    *mSetAllowHDR = nullptr;
        static void* lockedCamera = nullptr;
        static bool savedCameraDynamic = false;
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

        // Optional URP asset access stays separate from the native selection path.
        // Values are finite quality floors; biases/mode enums have no numeric
        // quality ordering and are inspected without guessing a better value.
        struct PipelineKnob {
            const char* name;
            Kind kind;
            double floor;
            void *get = nullptr, *set = nullptr;
            double original = 0, owned = 0;
            bool captured = false, changed = false, rejected = false;
        };
        static PipelineKnob pipelineKnobs[] = {
            {"msaaSampleCount", Kind::Integer, 8},
            {"renderScale", Kind::Float, 1},
            {"shadowDistance", Kind::Float, 300},
            {"shadowCascadeCount", Kind::Integer, 4},
            {"shadowDepthBias", Kind::Float, -1},
            {"shadowNormalBias", Kind::Float, -1},
            {"supportsSoftShadows", Kind::Boolean, 1},
            {"supportsHDR", Kind::Boolean, 1},
            {"additionalLightsShadowmapResolution", Kind::Integer, 4096},
            {"mainLightShadowmapResolution", Kind::Integer, 4096},
            {"additionalLightsRenderingMode", Kind::Integer, -1},
            {"useSRPBatcher", Kind::Boolean, 1},
            {"supportsCameraDepthTexture", Kind::Boolean, 1},
            {"supportsCameraOpaqueTexture", Kind::Boolean, 1},
            {"supportsMainLightShadows", Kind::Boolean, 1},
            {"supportsAdditionalLightShadows", Kind::Boolean, 1},
            {"reflectionProbeBlending", Kind::Boolean, 1},
            {"reflectionProbeBoxProjection", Kind::Boolean, 1},
            {"maxAdditionalLightsCount", Kind::Integer, 8},
            {"supportsLightCookies", Kind::Boolean, 1},
            {"supportsMixedLighting", Kind::Boolean, 1},
            {"colorGradingLutSize", Kind::Integer, 64},
        };
        static void *mCurrentPipeline = nullptr, *pipelineAsset = nullptr;
        static void* pipelineClass = nullptr;
        // A pipeline asset is shared across scenes. Its single independent root
        // survives UI cache resets, so a scene unload never lowers active Ultra.
        static uintptr_t pipelineHandle = 0;
        static bool pipelineSkipLogged = false;
        static void* BoundedMethod(void* klass, const char* name, uint32_t argc) {
            if (!klass || !classMethods || !methodName || !methodParamCount || !methodIsGeneric) {
                return nullptr;
            }
            void* iterator = nullptr;
            for (int i = 0; i < 512; ++i) {
                void* method = classMethods(klass, &iterator);
                if (!method) {
                    break;
                }
                if (!strcmp(methodName(method), name) && methodParamCount(method) == argc &&
                    !methodIsGeneric(method)) {
                    return method;
                }
            }
            return nullptr;
        }
        static bool PipelineRead(PipelineKnob& k, double& value) {
            bool ok = false;
            void* box = Call(k.get, pipelineAsset, {}, &ok);
            if (!ok || !box) {
                return false;
            }
            value = k.kind == Kind::Float     ? Unbox<float>(box, 0.f)
                    : k.kind == Kind::Boolean ? (Unbox<bool>(box, false) ? 1 : 0)
                                              : Unbox<int32_t>(box, 0);
            return std::isfinite(value);
        }
        static bool PipelineWrite(PipelineKnob& k, double value) {
            int32_t integer = static_cast<int32_t>(value);
            float real = static_cast<float>(value);
            bool boolean = value != 0, ok = false;
            void* arg = k.kind == Kind::Float     ? static_cast<void*>(&real)
                        : k.kind == Kind::Boolean ? static_cast<void*>(&boolean)
                                                  : static_cast<void*>(&integer);
            Call(k.set, pipelineAsset, {arg}, &ok);
            return ok;
        }
        static void RestorePipeline() {
            if (pipelineAsset && Alive(pipelineAsset)) {
                for (auto& k : pipelineKnobs) {
                    double current = 0;
                    if (k.changed && PipelineRead(k, current) && fabs(current - k.owned) < .001) {
                        bool ok = PipelineWrite(k, k.original);
                        double after = 0;
                        bool read = PipelineRead(k, after);
                        Log("[Ultra] URP restore %s requested=%g invokeOk=%d readOk=%d effective=%g", k.name,
                            k.original, ok, read, after);
                    }
                }
            }
            pipelineAsset = nullptr;
            if (pipelineHandle) {
                UiRuntime::Release(&pipelineHandle);
                pipelineHandle = 0;
            }
            for (auto& k : pipelineKnobs) {
                k.get = k.set = nullptr;
                k.captured = k.changed = k.rejected = false;
            }
        }
        static void ApplyPipeline() {
            if (!mCurrentPipeline || !pipelineClass) {
                return;
            }
            bool ok = false;
            void* asset = Call(mCurrentPipeline, nullptr, {}, &ok);
            if (!ok || !asset || objectClass(asset) != pipelineClass) {
                if (!pipelineSkipLogged) {
                    Log("[Ultra] URP skipped: getterOk=%d asset=%d exactSupportedClass=%d", ok, !!asset,
                        asset && objectClass(asset) == pipelineClass);
                    pipelineSkipLogged = true;
                }
                if (pipelineAsset) {
                    RestorePipeline();
                }
                return;
            }
            pipelineSkipLogged = false;
            if (asset != pipelineAsset) {
                RestorePipeline();
                if (!asset || objectClass(asset) != pipelineClass) {
                    return; // Unknown/custom render pipelines remain native.
                }
                bool rooted = false;
                void* box = Call(UiRuntime::allocHandle, nullptr, {asset}, &rooted);
                pipelineHandle = rooted ? Unbox<uintptr_t>(box, 0) : 0;
                if (!pipelineHandle) {
                    return;
                }
                pipelineAsset = asset;
                for (auto& k : pipelineKnobs) {
                    char name[96]{};
                    snprintf(name, sizeof(name), "get_%s", k.name);
                    k.get = BoundedMethod(pipelineClass, name, 0);
                    snprintf(name, sizeof(name), "set_%s", k.name);
                    k.set = BoundedMethod(pipelineClass, name, 1);
                    k.captured = PipelineRead(k, k.original);
                    Log("[Ultra] URP probe %s readable=%d writable=%d stock=%g%s", k.name, k.captured,
                        !!k.set, k.original, k.floor < 0 ? " (preserved: no numeric quality ordering)" : "");
                }
            }
            if (!pipelineAsset) {
                return;
            }
            for (auto& k : pipelineKnobs) {
                if (!k.captured || !k.set || k.rejected || k.floor < 0) {
                    continue;
                }
                double before = 0, after = 0;
                if (!PipelineRead(k, before)) {
                    k.rejected = true;
                    continue;
                }
                // Native render scale is explicit policy. All other changes
                // preserve a stock/game value already higher than our floor.
                double target =
                    !strcmp(k.name, "renderScale") ? 1.5 : (std::max)((std::max)(before, k.floor), k.original);
                if (k.changed && strcmp(k.name, "renderScale")) {
                    target = (std::max)(target, k.owned);
                }
                if (fabs(before - target) < .001) {
                    continue;
                }
                bool wrote = PipelineWrite(k, target);
                bool read = PipelineRead(k, after);
                if (!wrote || !read || fabs(after - target) > .001) {
                    // Reject clamped writes; return the exact pre-write value.
                    bool rollback = PipelineWrite(k, before);
                    double restored = 0;
                    bool rollbackRead = PipelineRead(k, restored);
                    k.rejected = true;
                    Log("[Ultra] URP rejected %s requested=%g readback=%g invokeOk=%d; rollback requested=%g "
                        "invokeOk=%d readOk=%d effective=%g",
                        k.name, target, after, wrote, before, rollback, rollbackRead, restored);
                    continue;
                }
                k.changed = true;
                k.owned = after;
                Log("[Ultra] URP applied %s before=%g requested=%g effective=%g", k.name, before, target,
                    after);
            }
        }
        static void PipelineEffective(const char* phase) {
            if (!pipelineAsset) {
                return;
            }
            for (auto& k : pipelineKnobs) {
                double value = 0;
                bool ok = PipelineRead(k, value);
                Log("[Ultra] URP effective phase=%s %s=%g readable=%d writable=%d rejected=%d", phase, k.name,
                    value, ok, !!k.set, k.rejected);
            }
        }

        // ---- applying Ultra ----------------------------------------------------------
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
            Log("[Ultra] effective phase=%s qualityLevel=%d requestedScale=1.50 lastAcceptedScale=%.2f "
                "factors=%.3f/%.3f "
                "frameEmaMs=%.2f mode=fixed-native (diagnostics only)",
                phase, level, appliedScale, Unbox<float>(Call(mWidthScale, nullptr, {}), -1.f),
                Unbox<float>(Call(mHeightScale, nullptr, {}), -1.f), frameEmaMs);
            Log("[Ultra] effective graphicsDeviceType=%d",
                Unbox<int32_t>(Call(mGraphicsApi, nullptr, {}), -1));
            PipelineEffective(phase);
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
                bool lowerIsBetter =
                    !strcmp(knob.name, "masterTextureLimit") || !strcmp(knob.name, "maximumLODLevel");
                bool pacing = !strcmp(knob.name, "vSyncCount") || !strcmp(knob.name, "targetFrameRate");
                double target = pacing          ? knob.target
                                : lowerIsBetter ? (std::min)(before, knob.target)
                                                : (std::max)(before, knob.target);
                if (!pacing && knob.hasStrongest) {
                    target = lowerIsBetter ? (std::min)(target, knob.strongest)
                                           : (std::max)(target, knob.strongest);
                }
                if (!pacing) {
                    knob.strongest = target;
                    knob.hasStrongest = true;
                }
                if (fabs(before - target) < 0.001) {
                    continue;
                }
                bool ok = false;
                Write(knob, target, ok);
                double after = 0;
                if (!ok || !Read(knob, after) || fabs(after - target) > 0.001) {
                    bool rollback = false;
                    Write(knob, before, rollback);
                    knob.rejected = true;
                    Log("[Ultra] dropped %s requested=%g readback=%g invokeOk=%d (unsupported/clamped)",
                        knob.name, target, after, ok);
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
        // Opt the main camera OUT of dynamic resolution as well as requesting
        // native global factors. Keep its previous flag for native Low/Medium.
        // The remembered camera is cleared before scene roots are released.
        static void RestoreCameraResolution() {
            if (lockedCamera && Alive(lockedCamera) && mSetAllowDynamic && mGetAllowDynamic &&
                !Unbox<bool>(Call(mGetAllowDynamic, lockedCamera, {}), true)) {
                Call(mSetAllowDynamic, lockedCamera, {&savedCameraDynamic});
            }
            lockedCamera = nullptr;
        }
        static void LockCameraResolution() {
            if (!mCameraMain || !mSetAllowDynamic || !mGetAllowDynamic) {
                return;
            }
            void* cam = Call(mCameraMain, nullptr, {});
            if (!cam) {
                return;
            }
            bool changedCamera = cam != lockedCamera;
            if (changedCamera) {
                bool readOk = false;
                void* boxed = Call(mGetAllowDynamic, cam, {}, &readOk);
                if (!readOk || !boxed) {
                    return;
                }
                bool wasDynamic = Unbox<bool>(boxed, false);
                if (!UiRuntime::Remember(cam)) {
                    return;
                }
                RestoreCameraResolution();
                savedCameraDynamic = wasDynamic;
                lockedCamera = cam;
            }
            bool no = false;
            bool ok = false;
            Call(mSetAllowDynamic, cam, {&no}, &ok);
            if (mSetAllowMSAA) {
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
            if (changedCamera) {
                Log("[Ultra] main camera native lock: invokeOk=%d allowDynamicResolution=%d", ok,
                    Unbox<bool>(Call(mGetAllowDynamic, cam, {}), true));
            }
        }
        static void ApplyScale(bool force) {
            if (!mResizeBuffers) {
                return; // stripped from this build: maxed knobs only, logged at startup
            }
            float scale = 1.0f; // invariant: no sub-native request exists in this feature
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
                float width = Unbox<float>(Call(mWidthScale, nullptr, {}), -1.f);
                float height = Unbox<float>(Call(mHeightScale, nullptr, {}), -1.f);
                if (width <= 0.f || height <= 0.f || fabsf(width - scale) > 0.001f ||
                    fabsf(height - scale) > 0.001f) {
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
        static void ApplyAtmosphere() {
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
            double target = atmoAmbientOriginal > 1.45 ? atmoAmbientOriginal : 1.45;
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
                bool rok = false;
                void* rbox = Call(mReflectionGet, nullptr, {}, &rok);
                double rcur = rok && rbox ? Unbox<float>(rbox, -1.f) : -1.0;
                double rtarget = atmoReflectionOriginal > 1.25 ? atmoReflectionOriginal : 1.25;
                if (rcur >= 0.0 && std::fabs(rcur - rtarget) > 0.01) {
                    float value = float(rtarget);
                    bool ok = false;
                    Call(mReflectionSet, nullptr, {&value}, &ok);
                    bool back = false;
                    void* bbox = Call(mReflectionGet, nullptr, {}, &back);
                    double after = back && bbox ? Unbox<float>(bbox, -1.f) : -1.0;
                    if (ok && after >= 0.0 && std::fabs(after - rtarget) < 0.02) {
                        if (!atmoReflectionChanged) {
                            Log("[Ultra] reflectionIntensity %g -> %g", rcur, after);
                        }
                        atmoReflectionChanged = true;
                    }
                }
            }
        }
        static void RestoreAtmosphere() {
            if (!atmoCaptured) {
                atmoChanged = atmoReflectionChanged = false;
                return;
            }
            if (atmoChanged && mAmbientSet) {
                float value = float(atmoAmbientOriginal);
                bool ok = false;
                Call(mAmbientSet, nullptr, {&value}, &ok);
                Log("[Ultra] ambientIntensity restored invokeOk=%d", ok);
            }
            if (atmoReflectionChanged && mReflectionSet) {
                float value = float(atmoReflectionOriginal);
                bool ok = false;
                Call(mReflectionSet, nullptr, {&value}, &ok);
                Log("[Ultra] reflectionIntensity restored invokeOk=%d", ok);
            }
            atmoChanged = atmoReflectionChanged = false;
        }
        static void SelectUltra() {
            selected = true;
            for (auto& knob : knobs) {
                knob.hasStrongest = false;
            }
            Effective("native-High-before-Ultra");
            savedVsync = savedFps = -999;
            Read(knobs[11], savedVsync);
            Read(knobs[12], savedFps);
            Log("[Ultra] fixed quality selected: native scale=1.00, no adaptive lowering");
            frameEmaMs = 16.7;
            LockCameraResolution();
            ApplyKnobs();
            ApplyPipeline();
            ApplyAtmosphere();
            ApplyScale(true);
            Effective("Ultra-after-apply");
            lastEffectiveLog = GetTickCount64();
        }
        static void DeselectUltra() {
            if (!selected) {
                return;
            }
            selected = false;
            RestorePipeline();
            RestoreAtmosphere();
            // Native Low/Medium owns quality knobs. Restore only our process-wide
            // pacing override, and only if nobody has changed it since our write.
            for (int i = 11; i <= 12; ++i) {
                double value = 0, saved = i == 11 ? savedVsync : savedFps;
                if (saved != -999 && Read(knobs[i], value) && value == knobs[i].target) {
                    bool ok = false;
                    Write(knobs[i], saved, ok);
                }
            }
            RestoreCameraResolution();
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
            for (size_t i = 0; i < 3; ++i) {
                radioSources[i] = {};
                VisitLocalComponents(stockOptions[i], [&](void* component) {
                    void* model = ModelOf(component, cRadioModel);
                    if (!model || !UiRuntime::Remember(model)) {
                        return false;
                    }
                    radioSources[i].model = model;
                    return true;
                });
                VisitLocalComponents(stockOptions[i], [&](void* component) {
                    if (objectClass(component) != cQualityToggle || !UiRuntime::Remember(component)) {
                        return false;
                    }
                    nativeControllers[i] = component;
                    bool ok = false;
                    void* mapping = Call(mNativeMapping, component, {}, &ok);
                    void* enumName = ok && mapping ? Call(mEnumToString, mapping, {}) : nullptr;
                    char name[128]{};
                    NameAscii(enumName, name, sizeof(name));
                    Log("[Ultra] stock option=%zu controller=GraphicsQualityToggleImpl mapping=%d name=%s", i,
                        Unbox<int32_t>(mapping, -1), name);
                    // The serialized High controller is authoritative even if
                    // its enum is mapped differently on another native platform.
                    if (i == 2 && enumName) {
                        void* names = Call(mQualityNames, nullptr, {});
                        size_t count = (std::min)(ArrayLen(names), size_t(64));
                        for (size_t n = 0; n < count; ++n) {
                            char candidate[128]{};
                            NameAscii(ArrayAt(names, n), candidate, sizeof(candidate));
                            if (!strcmp(name, candidate)) {
                                highQualityIndex = int(n);
                                Log("[Ultra] serialized stock High maps to engine index=%d",
                                    highQualityIndex);
                                break;
                            }
                        }
                    }
                    return true;
                });
                Log("[Ultra] stock radio source option=%zu nativeModel=%d", i, !!radioSources[i].model);
            }
            option = highOption;
            optionLabel = high;
            if (!StrEq(TmpText(high), L"Ultra")) {
                SetText(high, "Ultra");
                Log("[Ultra] Graphics Quality: relabelled stock High to Ultra (three native options)");
            }
            return true;
        }

        // The client converts RecRoomQualitySetting to its enum name, searches
        // QualitySettings.names and passes the matching array index to
        // SetQualityLevel (0x1087045-0x108713F / 0x1094026-0x1094173).
        // The stock menu's High maps to RecRoomQualitySetting.Ultra, not a
        // Unity quality named High. Never assume enum ordinal == engine index.
        static void DiscoverQualityIndex() {
            if (qualityNamesTried || !mQualityNames) {
                return;
            }
            bool ok = false;
            void* names = Call(mQualityNames, nullptr, {}, &ok);
            size_t length = ArrayLen(names);
            if (!ok || !length || length > 64) {
                return; // startup may precede QualitySettings initialization
            }
            qualityNamesTried = true;
            int matches = 0;
            int current = Unbox<int32_t>(Call(mQualityLevel, nullptr, {}), -1);
            for (size_t i = 0; i < length; ++i) {
                void* name = ArrayAt(names, i);
                char text[128]{};
                NameAscii(name, text, sizeof(text));
                Log("[Ultra] native quality index=%zu name=%s current=%d", i, text, int(i) == current);
                if (StrEq(name, L"Ultra")) {
                    highQualityIndex = static_cast<int>(i);
                    ++matches;
                }
            }
            // Retain compatibility with a named High if no enum-name match is
            // present. The serialized native controller mapping below can also
            // resolve a build whose engine names differ from the enum names.
            if (!matches) {
                for (size_t i = 0; i < length; ++i) {
                    if (StrEq(ArrayAt(names, i), L"High")) {
                        highQualityIndex = static_cast<int>(i);
                        ++matches;
                    }
                }
            }
            if (matches != 1) {
                highQualityIndex = -1;
            }
            Log("[Ultra] native quality-name discovery count=%zu HighIndex=%d currentLevel=%d "
                "mapping=RecRoomQualitySetting.Ultra-to-engine-name",
                length, highQualityIndex, current);
        }
        static void SyncSelection() {
            DiscoverQualityIndex();
            bool qualityOk = false;
            void* levelBox = Call(mQualityLevel, nullptr, {}, &qualityOk);
            if (qualityOk && levelBox && highQualityIndex >= 0) {
                int level = Unbox<int32_t>(levelBox, -1);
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
                if (GetTickCount64() - lastSelectionLog >= 10000) {
                    lastSelectionLog = GetTickCount64();
                    Effective(selected ? "native-High-active" : "native-other-quality");
                }
            }
            // Pooled labels may be rewritten without another title enable event.
            // Only touch the rooted label while it still names this quality entry.
            if (!option || !optionLabel || !Alive(option) || !Alive(optionLabel)) {
                if (qualityOk && levelBox && highQualityIndex >= 0) {
                    return;
                }
                if (GetTickCount64() - lastSelectionLog >= 10000) {
                    lastSelectionLog = GetTickCount64();
                    Effective("selection-unresolved-no-native-High-name-or-UI");
                }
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
            if (qualityOk && levelBox && highQualityIndex >= 0) {
                return;
            }
            for (size_t i = 0; i < 3; ++i) {
                void* controller = nativeControllers[i];
                if (!controller || !Alive(controller)) {
                    continue;
                }
                // +0x10 is the SettingsModel read by OnModelChanged/OnButtonClicked
                // at 0x21FAA25 / 0x21FA975; validate its exact runtime class.
                void* model = At<void*>(controller, 0x10);
                if (!model || strcmp(ClassName(objectClass(model)), "SettingsModel")) {
                    continue;
                }
                bool ok = false;
                void* current = Call(mSettingsQuality, model, {}, &ok);
                void* high = nativeControllers[2] ? Call(mNativeMapping, nativeControllers[2], {}) : nullptr;
                if (ok && current && high) {
                    bool active = Unbox<int32_t>(current, -1) == Unbox<int32_t>(high, -2);
                    if (active != selected) {
                        Log("[Ultra] selection source=SettingsModel.QualitySetting high=%d current=%d",
                            Unbox<int32_t>(high, -2), Unbox<int32_t>(current, -1));
                        if (active) {
                            SelectUltra();
                        } else {
                            DeselectUltra();
                        }
                    }
                    return;
                }
            }
            for (size_t i = 0; i < stockOptions.size(); ++i) {
                void* stock = stockOptions[i];
                bool on = false, known = false;
                if (i < 3 && radioSources[i].model && mRadioSelected) {
                    void* boxed = Call(mRadioSelected, radioSources[i].model, {}, &known);
                    on = known && Unbox<bool>(boxed, false);
                }
                if (!known) {
                    on = IndicatorOn(stock);
                }
                if (on) {
                    if (GetTickCount64() - lastSelectionLog >= 10000) {
                        lastSelectionLog = GetTickCount64();
                        Effective(stock == option ? "radio-High-active" : "radio-other-active");
                    }
                    if ((stock == option) != selected) {
                        Log("[Ultra] selection source=%s option=%zu",
                            known ? "native-radio-model" : "indicator", i);
                    }
                    if (stock == option && !selected) {
                        SelectUltra();
                    } else if (stock != option && selected) {
                        DeselectUltra();
                    }
                    return;
                }
            }
            if (GetTickCount64() - lastSelectionLog >= 10000) {
                lastSelectionLog = GetTickCount64();
                Effective("selection-unresolved-no-active-radio");
            }
        }

        // ---- fixed-quality maintenance (main thread, EventSystem.Update) --------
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
                ApplyPipeline();
                ApplyAtmosphere();
                LockCameraResolution();
                // Native scene/preset code may reset buffer factors independently
                // of our cached requested scale. Reassert on this slow timer.
                float width = Unbox<float>(Call(mWidthScale, nullptr, {}), appliedScale);
                float height = Unbox<float>(Call(mHeightScale, nullptr, {}), appliedScale);
                if (fabsf(width - appliedScale) > 0.001f || fabsf(height - appliedScale) > 0.001f) {
                    ApplyScale(true);
                }
                if (now - lastEffectiveLog >= 10000) {
                    lastEffectiveLog = now;
                    Effective("steady");
                }
            }
        }

        static void Clear() {
            if (radioClearCard) {
                radioClearCard(); // drop card pointers before roots release; playback untouched
            }
            if (UiRuntime::faulted) {
                RestorePipeline();
            }
            pendingLabel = option = optionLabel = nullptr;
            buildTries = 0;
            stockOptions.clear();
            for (auto& source : radioSources) {
                source = {};
            }
            for (auto& controller : nativeControllers) {
                controller = nullptr;
            }
            qualityNamesTried = false;
            highQualityIndex = -1;
            // Keep the last native choice across scene loads, as the game does.
            lastSyncTick = 0;
            lastFrameTick = lastReassertTick = 0;
            lockedCamera = nullptr;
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
                    bool done = !Alive(label) || ++buildTries > 20 || BuildOption(label);
                    if (radioBuildCard && Alive(label)) {
                        radioBuildCard(label); // null unless radio enabled (default OFF)
                    }
                    if (done && pendingLabel == label) {
                        pendingLabel = nullptr;
                    }
                }
                if (GetTickCount64() - lastSyncTick >= 250) {
                    lastSyncTick = GetTickCount64();
                    SyncSelection();
                }
                Tick();
                if (radioPump) {
                    radioPump(); // Radio (default OFF = null); own SEH + 250 ms throttle inside
                }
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
            void* graphics =
                core ? classFromName(core, "UnityEngine.Rendering", "GraphicsSettings") : nullptr;
            mCurrentPipeline = BoundedMethod(graphics, "get_currentRenderPipeline", 0);
            void* urp = Image("Unity.RenderPipelines.Universal.Runtime");
            pipelineClass =
                urp ? classFromName(urp, "UnityEngine.Rendering.Universal", "UniversalRenderPipelineAsset")
                    : nullptr;
            Log("[Ultra] URP currentPipelineGetter=%d assetClass=%d", !!mCurrentPipeline, !!pipelineClass);
            void* appImage = Image("Assembly-CSharp");
            cQualityToggle = appImage ? classFromName(appImage, "", "GraphicsQualityToggleImpl") : nullptr;
            mNativeMapping = Method(cQualityToggle, "ZIQSHKWGPXM", 0);
            mQualitySupported = Method(cQualityToggle, "FKCIOOAYCSX", 0);
            void* settings = appImage ? classFromName(appImage, "", "SettingsModel") : nullptr;
            mSettingsQuality = Method(settings, "get_QualitySetting", 0);
            mHardwareOverride = Method(settings, "get_QualitySettingsHardwareOverriden", 0);
            void* corlib = Image("mscorlib");
            mEnumToString = Method(corlib ? classFromName(corlib, "System", "Enum") : nullptr, "ToString", 0);
            if (cQualityToggle && mNativeMapping && mSettingsQuality && mHardwareOverride &&
                mQualitySupported) {
                HookMethod(Method(cQualityToggle, "OnButtonClicked", 0),
                           reinterpret_cast<void*>(QualityClick),
                           reinterpret_cast<void**>(&qualityClickOriginal),
                           "Ultra native quality click observation");
            }
            mQualityLevel = Method(quality, "GetQualityLevel", 0);
            mSetQualityLevel = Method(quality, "SetQualityLevel", 1);
            mSetQualityArgc = mSetQualityLevel ? 1 : 0;
            if (!mSetQualityLevel) {
                mSetQualityLevel = Method(quality, "SetQualityLevel", 2);
                mSetQualityArgc = mSetQualityLevel ? 2 : 0;
            }
            mQualityNames = Method(quality, "get_names", 0);
            void* rui = Image("RecRoom.RRUI.Data.Runtime");
            cRadioModel = rui ? classFromName(rui, "RRUI.Data", "DynamicRadioButtonModel") : nullptr;
            mRadioSelected = Method(cRadioModel, "get_IsSelected", 0);
            void* info = core ? classFromName(core, "UnityEngine", "SystemInfo") : nullptr;
            mGraphicsApi = Method(info, "get_graphicsDeviceType", 0);
            rsClass = classFromName(core, "UnityEngine", "RenderSettings");
            mAmbientGet = Method(rsClass, "get_ambientIntensity", 0);
            mAmbientSet = Method(rsClass, "set_ambientIntensity", 1);
            mReflectionGet = Method(rsClass, "get_reflectionIntensity", 0);
            mReflectionSet = Method(rsClass, "set_reflectionIntensity", 1);
            Log("[Ultra] RenderSettings ambient=%d/%d reflection=%d/%d", !!mAmbientGet,
                !!mAmbientSet, !!mReflectionGet, !!mReflectionSet);
            void* scaler = core ? classFromName(core, "UnityEngine", "ScalableBufferManager") : nullptr;
            mResizeBuffers = Method(scaler, "ResizeBuffers", 2);
            mWidthScale = Method(scaler, "get_widthScaleFactor", 0);
            mHeightScale = Method(scaler, "get_heightScaleFactor", 0);
            cCamera = core ? classFromName(core, "UnityEngine", "Camera") : nullptr;
            mCameraMain = Method(cCamera, "get_main", 0);
            mSetAllowDynamic = Method(cCamera, "set_allowDynamicResolution", 1);
            mGetAllowDynamic = Method(cCamera, "get_allowDynamicResolution", 0);
            mGetAllowMSAA = Method(cCamera, "get_allowMSAA", 0);
            mSetAllowMSAA = Method(cCamera, "set_allowMSAA", 1);
            mGetAllowHDR = Method(cCamera, "get_allowHDR", 0);
            mSetAllowHDR = Method(cCamera, "set_allowHDR", 1);
            Log("[Ultra] camera flags msaa=%d hdr=%d allowDynamic=%d", !!mSetAllowMSAA,
                !!mSetAllowHDR, !!mSetAllowDynamic);
            void* cApp = core ? classFromName(core, "UnityEngine", "Application") : nullptr;
            mAppFocused = Method(cApp, "get_isFocused", 0);
            void* cScreen = core ? classFromName(core, "UnityEngine", "Screen") : nullptr;
            mScreenWidth = Method(cScreen, "get_width", 0);
            mScreenHeight = Method(cScreen, "get_height", 0);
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
                Log("[Ultra] ready=1 mode=replace-stock-High (native selection); legacy UltraGraphics "
                    "ignored");
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                UiRuntime::Fault();
                Log("[Ultra] startup fault; Ultra disabled");
            }
        }
    }

}
