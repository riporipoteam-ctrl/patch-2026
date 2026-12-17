// Ultra-only raymarched volumetric sky: an equirectangular cloud panorama
// (1024x512) produced by marching a 3D fBm cumulus volume with Beer-Lambert
// extinction, a directional sun optical-depth march, Henyey-Greenstein forward
// scattering and ACES tonemapping. While native Ultra is selected the panorama is
// shown through the module's own Skybox/Panoramic material, installed with
// RenderSettings.skybox; that material is owned here, so no game material is ever
// mutated. When native quality leaves Ultra the room's own skybox material is put
// back.
//
// Lifecycle: the generated Texture2D, the shader and our skybox material are
// rooted with persistent GCHANDLEs and survive UiRuntime scene resets. The game
// material that was showing before ours is rooted per scene. A new skybox is only
// swapped in after it has been stable for a moment, so room-load sky churn does
// not race the install. Faults roll back and retry with backoff instead of
// disabling the feature on the first fault.
namespace Themes {
    namespace UltraSky {
        static const int skyWidth = 1024;
        static const int skyHeight = 512;
        static const float skyPi = 3.14159265358979f;
        static void *skyTexClass = nullptr, *skyMatClass = nullptr, *skyShaderClass = nullptr,
                    *skyRenderSettingsClass = nullptr;
        static void *skyTexCtor = nullptr, *skyTexLoadRaw = nullptr, *skyTexApply = nullptr;
        static void *skyShaderFind = nullptr, *skyMatCtor = nullptr;
        static void *skySetMainTexture = nullptr, *skyGetSkybox = nullptr, *skySetSkybox = nullptr;
        static void *skyTexture = nullptr, *skyShader = nullptr;
        static void *skyMaterial = nullptr, *skyOriginal = nullptr;
        static uintptr_t skyTextureHandle = 0, skyShaderHandle = 0, skyMaterialHandle = 0,
                         skyOrigMatHandle = 0;
        static int skyApplyArgc = 0;
        static bool skyResolved = false, skyUnavailable = false, skyInstalled = false;
        static int skyFaults = 0;
        static void *skyLastSeen = nullptr;
        static ULONGLONG skyLastTick = 0, skyResumeTick = 0, skyLastSeenTick = 0;

        static inline float SkyClamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }
        static inline float SkyMix(float a, float b, float t) { return a + (b - a) * t; }
        static inline float SkySmooth(float a, float b, float x) {
            float t = SkyClamp01((x - a) / (b - a));
            return t * t * (3.f - 2.f * t);
        }
        static inline float SkyTone(float x) {
            if (x < 0.f) {
                return 0.f;
            }
            x *= 0.92f;
            float y = x * (2.51f * x + 0.03f) / (x * (2.43f * x + 0.59f) + 0.14f);
            return SkyClamp01(y);
        }
        static float SkyHash(int x, int y, int z) {
            uint32_t h = static_cast<uint32_t>(x) * 374761393u +
                         static_cast<uint32_t>(y) * 668265263u +
                         static_cast<uint32_t>(z) * 2147483647u;
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= h >> 16;
            return static_cast<float>(h & 0xFFFFFFu) / 16777215.f;
        }
        static float SkyNoise(float x, float y, float z) {
            int xi = static_cast<int>(std::floor(x)), yi = static_cast<int>(std::floor(y)),
                zi = static_cast<int>(std::floor(z));
            float fx = x - float(xi), fy = y - float(yi), fz = z - float(zi);
            float ux = fx * fx * (3.f - 2.f * fx), uy = fy * fy * (3.f - 2.f * fy),
                  uz = fz * fz * (3.f - 2.f * fz);
            float c000 = SkyHash(xi, yi, zi), c100 = SkyHash(xi + 1, yi, zi);
            float c010 = SkyHash(xi, yi + 1, zi), c110 = SkyHash(xi + 1, yi + 1, zi);
            float c001 = SkyHash(xi, yi, zi + 1), c101 = SkyHash(xi + 1, yi, zi + 1);
            float c011 = SkyHash(xi, yi + 1, zi + 1), c111 = SkyHash(xi + 1, yi + 1, zi + 1);
            float x00 = SkyMix(c000, c100, ux), x10 = SkyMix(c010, c110, ux);
            float x01 = SkyMix(c001, c101, ux), x11 = SkyMix(c011, c111, ux);
            return SkyMix(SkyMix(x00, x10, uy), SkyMix(x01, x11, uy), uz);
        }
        static float SkyFbm(float x, float y, float z, int octaves) {
            float sum = 0.f, amp = 0.5f, norm = 0.f;
            for (int i = 0; i < octaves; ++i) {
                sum += amp * SkyNoise(x, y, z);
                norm += amp;
                x = x * 2.02f + 13.7f;
                y = y * 2.02f + 7.3f;
                z = z * 2.02f + 3.1f;
                amp *= 0.5f;
            }
            return sum / norm;
        }

        // ---- volumetric cloud model (metres, spherical cloud shell) ----------
        static const float skyEarthR = 6371000.f;
        static const float skyCloudBase = 850.f;
        static const float skyCloudTop = 2600.f;
        static const float skySunX = 0.4468f, skySunY = 0.3345f, skySunZ = 0.8297f;

        static float SkyDensity(float px, float py, float pz) {
            float hfrac = (py - skyCloudBase) / (skyCloudTop - skyCloudBase);
            if (hfrac <= 0.f || hfrac >= 1.f) {
                return 0.f;
            }
            float cover = SkyFbm(px * 0.000020f + 3.1f, 7.3f, pz * 0.000020f + 1.9f, 3);
            float coverMask = SkySmooth(0.43f, 0.61f, cover);
            if (coverMask <= 0.001f) {
                return 0.f;
            }
            float profile = SkySmooth(0.f, 0.16f, hfrac) * SkySmooth(1.f, 0.46f, hfrac);
            float base = SkyFbm(px * 0.00040f, py * 0.00056f, pz * 0.00040f, 3);
            float detail = SkyFbm(px * 0.00145f, py * 0.00170f, pz * 0.00145f, 2);
            float shape = base * 0.78f + detail * 0.22f;
            float d = (shape * coverMask * 2.05f - 0.52f) * profile;
            return SkyClamp01(d);
        }
        static void SkyCloudColor(float dx, float dy, float dz, float& outR, float& outG, float& outB,
                                  float& outA) {
            outR = outG = outB = outA = 0.f;
            if (dy <= 0.004f) {
                return;
            }
            float b = dy * skyEarthR;
            float disc0 = b * b + 2.f * skyEarthR * skyCloudBase;
            float disc1 = b * b + 2.f * skyEarthR * skyCloudTop;
            float t0 = -b + std::sqrt(disc0 > 0.f ? disc0 : 0.f);
            float t1 = -b + std::sqrt(disc1 > 0.f ? disc1 : 0.f);
            if (t1 > 90000.f) {
                t1 = 90000.f;
            }
            if (!(t1 > t0)) {
                return;
            }
            const int steps = 14;
            float dt = (t1 - t0) / float(steps);
            float cosSun = dx * skySunX + dy * skySunY + dz * skySunZ;
            if (cosSun < 0.f) {
                cosSun = 0.f;
            }
            const float g = 0.72f;
            float denom = 1.f + g * g - 2.f * g * cosSun;
            float phase = (1.f - g * g) / (denom * std::sqrt(denom));
            float sunPhase = 0.34f + 0.92f * phase;
            if (sunPhase > 3.1f) {
                sunPhase = 3.1f;
            }
            float jitter = SkyHash(int(dx * 8191.f) & 1023, int(dy * 8191.f) & 1023, 17);
            float t = t0 + dt * jitter;
            float trans = 1.f;
            float accR = 0.f, accG = 0.f, accB = 0.f;
            const float lightDist[3] = {180.f, 480.f, 950.f};
            for (int i = 0; i < steps; ++i, t += dt) {
                float px = dx * t, pz = dz * t;
                float py = dy * t + (t * t) / (2.f * skyEarthR);
                float dens = SkyDensity(px, py, pz);
                if (dens <= 0.004f) {
                    continue;
                }
                float tau = 0.f;
                for (int j = 0; j < 3; ++j) {
                    float q = lightDist[j];
                    tau += SkyDensity(px + skySunX * q, py + skySunY * q, pz + skySunZ * q);
                }
                float sunT = std::exp(-tau * 0.95f);
                float hfrac = (py - skyCloudBase) / (skyCloudTop - skyCloudBase);
                float amb = 0.20f + 0.22f * SkyClamp01(hfrac);
                float lit = sunT * (2.30f * sunPhase) + amb;
                float rr = lit * 1.00f + 0.055f;
                float gg = lit * 0.965f + 0.075f;
                float bb = lit * 0.915f + 0.115f;
                float stepT = std::exp(-dens * dt * 0.0011f);
                float alpha = 1.f - stepT;
                accR += trans * alpha * rr;
                accG += trans * alpha * gg;
                accB += trans * alpha * bb;
                trans *= stepT;
                if (trans < 0.03f) {
                    break;
                }
            }
            outA = 1.f - trans;
            outR = accR;
            outG = accG;
            outB = accB;
        }

        static void SkyPixels(std::vector<unsigned char>& pixels) {
            pixels.resize(size_t(skyWidth) * size_t(skyHeight) * 4);
            for (int y = 0; y < skyHeight; ++y) {
                float v = (float(y) + 0.5f) / float(skyHeight);
                float lat = (v - 0.5f) * skyPi;
                float cl = std::cos(lat), slat = std::sin(lat);
                for (int x = 0; x < skyWidth; ++x) {
                    float u = (float(x) + 0.5f) / float(skyWidth);
                    float lon = u * 2.f * skyPi;
                    float dx = cl * std::cos(lon), dy = slat, dz = cl * std::sin(lon);
                    float up = dy > 0.f ? dy : 0.f;
                    float horizon = std::pow(1.f - up, 4.5f);
                    float r = SkyMix(0.055f, 0.72f, horizon);
                    float g = SkyMix(0.150f, 0.78f, horizon);
                    float b = SkyMix(0.440f, 0.86f, horizon);
                    float sd = dx * skySunX + dy * skySunY + dz * skySunZ;
                    float sdPos = sd > 0.f ? sd : 0.f;
                    float sun = std::pow(sdPos, 3200.f) * 6.f + std::pow(sdPos, 140.f) * 0.55f +
                                std::pow(sdPos, 8.f) * 0.16f;
                    r += sun;
                    g += sun * 0.86f;
                    b += sun * 0.62f;
                    float warm = std::pow(sdPos, 5.f) * std::pow(1.f - up, 6.f);
                    r += warm * 0.34f;
                    g += warm * 0.20f;
                    b += warm * 0.06f;
                    if (dy > 0.004f) {
                        float cr = 0.f, cg = 0.f, cb = 0.f, ca = 0.f;
                        SkyCloudColor(dx, dy, dz, cr, cg, cb, ca);
                        float keep = 1.f - ca;
                        r = r * keep + cr;
                        g = g * keep + cg;
                        b = b * keep + cb;
                        if (dy > 0.10f) {
                            float t2 = 1.f / (dy + 0.25f);
                            float u2 = dx * t2 * 0.9f + 3.7f;
                            float v2 = dz * t2 * 0.9f + 1.3f;
                            float wisp = SkyFbm(u2 * 1.8f, 5.1f, v2 * 1.8f, 3);
                            float wa = SkySmooth(0.58f, 0.80f, wisp) * 0.22f *
                                       SkySmooth(0.08f, 0.35f, dy) * keep;
                            r = SkyMix(r, 0.97f, wa);
                            g = SkyMix(g, 0.98f, wa);
                            b = SkyMix(b, 1.00f, wa);
                        }
                    }
                    if (dy < 0.f) {
                        float down = SkySmooth(0.f, 0.30f, -dy);
                        r = SkyMix(r, 0.16f, down);
                        g = SkyMix(g, 0.18f, down);
                        b = SkyMix(b, 0.23f, down);
                    } else if (dy < 0.06f) {
                        float haze = SkySmooth(0.06f, 0.0f, dy) * 0.32f;
                        r = SkyMix(r, 0.80f, haze);
                        g = SkyMix(g, 0.84f, haze);
                        b = SkyMix(b, 0.88f, haze);
                    }
                    r = SkyTone(r);
                    g = SkyTone(g);
                    b = SkyTone(b);
                    size_t i = (size_t(y) * size_t(skyWidth) + size_t(x)) * 4;
                    pixels[i + 0] = (unsigned char)(r * 255.f + 0.5f);
                    pixels[i + 1] = (unsigned char)(g * 255.f + 0.5f);
                    pixels[i + 2] = (unsigned char)(b * 255.f + 0.5f);
                    pixels[i + 3] = 255;
                }
            }
        }

        static bool SkyResolve() {
            if (skyResolved) {
                return !skyUnavailable;
            }
            skyResolved = true;
            void* core = Image("UnityEngine.CoreModule");
            if (!core) {
                skyUnavailable = true;
                return false;
            }
            skyTexClass = classFromName(core, "UnityEngine", "Texture2D");
            skyMatClass = classFromName(core, "UnityEngine", "Material");
            skyShaderClass = classFromName(core, "UnityEngine", "Shader");
            skyRenderSettingsClass = classFromName(core, "UnityEngine", "RenderSettings");
            if (!skyTexClass || !skyMatClass || !skyShaderClass || !skyRenderSettingsClass) {
                Log("[UltraSky] classes missing tex=%d mat=%d shader=%d rs=%d", !!skyTexClass,
                    !!skyMatClass, !!skyShaderClass, !!skyRenderSettingsClass);
                skyUnavailable = true;
                return false;
            }
            skyTexCtor = Method(skyTexClass, ".ctor", 4);
            skyTexLoadRaw = Method(skyTexClass, "LoadRawTextureData", 2);
            skyTexApply = Method(skyTexClass, "Apply", 2);
            skyApplyArgc = skyTexApply ? 2 : 0;
            if (!skyTexApply) {
                skyTexApply = Method(skyTexClass, "Apply", 0);
            }
            skyShaderFind = Method(skyShaderClass, "Find", 1);
            skyMatCtor = Method(skyMatClass, ".ctor", 1);
            skySetMainTexture = Method(skyMatClass, "set_mainTexture", 1);
            skyGetSkybox = Method(skyRenderSettingsClass, "get_skybox", 0);
            skySetSkybox = Method(skyRenderSettingsClass, "set_skybox", 1);
            Log("[UltraSky] API ctor=%d loadRaw=%d apply=%d find=%d matCtor=%d mainTex=%d "
                "skybox=%d/%d",
                !!skyTexCtor, !!skyTexLoadRaw, !!skyTexApply, !!skyShaderFind, !!skyMatCtor,
                !!skySetMainTexture, !!skyGetSkybox, !!skySetSkybox);
            bool ok = skyTexCtor && skyTexLoadRaw && skyTexApply && skyShaderFind && skyMatCtor &&
                      skySetMainTexture && skyGetSkybox && skySetSkybox;
            if (!ok) {
                skyUnavailable = true;
            }
            return ok;
        }
        static void SkyFreeHandle(uintptr_t* handle) {
            if (*handle && UiRuntime::freeHandle) {
                __try {
                    Call(UiRuntime::freeHandle, handle, {});
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                }
            }
            *handle = 0;
        }
        static bool SkyRoot(void* object, uintptr_t* handle) {
            if (!object || !UiRuntime::allocHandle) {
                return false;
            }
            bool ok = false;
            void* boxed = Call(UiRuntime::allocHandle, nullptr, {object}, &ok);
            uintptr_t h = ok ? Unbox<uintptr_t>(boxed, 0) : 0;
            if (!h) {
                return false;
            }
            SkyFreeHandle(handle);
            *handle = h;
            return true;
        }
        static bool SkyEnsureShader() {
            if (skyShader && Alive(skyShader)) {
                return true;
            }
            if (!SkyResolve() || !skyShaderFind) {
                return false;
            }
            void* shaderName = stringNew("Skybox/Panoramic");
            bool ok = false;
            void* shader = shaderName ? Call(skyShaderFind, nullptr, {shaderName}, &ok) : nullptr;
            if (!ok || !shader || !Alive(shader) || !SkyRoot(shader, &skyShaderHandle)) {
                return false;
            }
            skyShader = shader;
            return true;
        }
        static bool SkyBuildTexture() {
            if (skyTexture) {
                return true;
            }
            if (!SkyResolve() || !UiRuntime::allocHandle) {
                return false;
            }
            ULONGLONG startTick = GetTickCount64();
            if (!SkyEnsureShader()) {
                Log("[UltraSky] Skybox/Panoramic shader not in build; sky untouched");
                skyUnavailable = true;
                return false;
            }
            bool ok = false;
            std::vector<unsigned char> pixels;
            SkyPixels(pixels);
            void* tex = objectNew(skyTexClass);
            if (!tex) {
                skyUnavailable = true;
                return false;
            }
            int32_t w = skyWidth, h = skyHeight, format = 4;
            bool mips = false;
            Call(skyTexCtor, tex, {&w, &h, &format, &mips}, &ok);
            if (!ok) {
                Log("[UltraSky] Texture2D ctor failed; sky untouched");
                skyUnavailable = true;
                return false;
            }
            void* data = pixels.data();
            int32_t length = static_cast<int32_t>(pixels.size());
            Call(skyTexLoadRaw, tex, {&data, &length}, &ok);
            if (!ok) {
                Log("[UltraSky] LoadRawTextureData failed; sky untouched");
                skyUnavailable = true;
                return false;
            }
            if (skyApplyArgc == 2) {
                bool updateMips = false, noLongerReadable = false;
                Call(skyTexApply, tex, {&updateMips, &noLongerReadable}, &ok);
            } else {
                Call(skyTexApply, tex, {}, &ok);
            }
            if (!ok) {
                Log("[UltraSky] Texture2D.Apply failed; sky untouched");
                skyUnavailable = true;
                return false;
            }
            if (!SkyRoot(tex, &skyTextureHandle)) {
                Log("[UltraSky] texture root failed; sky untouched");
                skyUnavailable = true;
                return false;
            }
            skyTexture = tex;
            Log("[UltraSky] raymarched %dx%d volumetric cloud panorama in %llu ms", skyWidth,
                skyHeight, GetTickCount64() - startTick);
            return true;
        }
        static bool SkyBuildMaterial() {
            if (!SkyResolve() || !skyShader || !skyTexture) {
                return false;
            }
            void* mat = objectNew(skyMatClass);
            if (!mat) {
                Log("[UltraSky] skybox Material allocation failed");
                return false;
            }
            bool ok = false;
            Call(skyMatCtor, mat, {skyShader}, &ok);
            if (!ok || !mat || !Alive(mat)) {
                Log("[UltraSky] skybox Material ctor failed; sky untouched");
                skyUnavailable = true;
                return false;
            }
            if (!SkyRoot(mat, &skyMaterialHandle)) {
                Log("[UltraSky] skybox Material root failed; sky untouched");
                skyUnavailable = true;
                return false;
            }
            skyMaterial = mat;
            bool texOk = false;
            Call(skySetMainTexture, skyMaterial, {skyTexture}, &texOk);
            if (!texOk) {
                Log("[UltraSky] skybox Material mainTexture failed; sky untouched");
                skyUnavailable = true;
                return false;
            }
            Log("[UltraSky] built own volumetric skybox material");
            return true;
        }
        static void Pump() {
            if (skyUnavailable || !UiRuntime::Ready()) {
                return;
            }
            ULONGLONG now = GetTickCount64();
            if (now < skyResumeTick || now - skyLastTick < 500) {
                return;
            }
            skyLastTick = now;
            __try {
                bool ok = false;
                if (!Ultra::selected) {
                    if (skyInstalled || skyOriginal) {
                        void* cur = Call(skyGetSkybox, nullptr, {}, &ok);
                        if (ok && cur == skyMaterial) {
                            void* orig =
                                (skyOriginal && Alive(skyOriginal)) ? skyOriginal : nullptr;
                            bool restored = false;
                            Call(skySetSkybox, nullptr, {orig}, &restored);
                            Log("[UltraSky] volumetric sky removed restore=%d", restored);
                        }
                        SkyFreeHandle(&skyOrigMatHandle);
                        skyOriginal = nullptr;
                        skyInstalled = false;
                        skyLastSeen = nullptr;
                    }
                    return;
                }
                if (!skyTexture) {
                    if (!SkyBuildTexture()) {
                        return;
                    }
                    if (skyMaterial && Alive(skyMaterial)) {
                        bool rebind = false;
                        Call(skySetMainTexture, skyMaterial, {skyTexture}, &rebind);
                        Log("[UltraSky] panorama rebuilt after scene change; material rebind=%d",
                            rebind);
                    }
                }
                if (!Alive(skyTexture) || !SkyEnsureShader()) {
                    bool texAlive = skyTexture && Alive(skyTexture);
                    bool shaderAlive = skyShader && Alive(skyShader);
                    Log("[UltraSky] cached sky objects lost tex=%d shader=%d; rebuilding panorama",
                        texAlive, shaderAlive);
                    skyTexture = nullptr;
                    return;
                }
                if (!skyMaterial || !Alive(skyMaterial)) {
                    skyMaterial = nullptr;
                    if (!SkyBuildMaterial()) {
                        return;
                    }
                }
                void* cur = Call(skyGetSkybox, nullptr, {}, &ok);
                if (!ok) {
                    return;
                }
                if (cur == skyMaterial) {
                    if (!skyInstalled) {
                        Log("[UltraSky] raymarched volumetric cloud sky active on Ultra");
                        skyInstalled = true;
                    }
                    skyFaults = 0;
                    return;
                }
                // Let a room-load skybox settle before swapping our material in.
                if (cur != skyLastSeen) {
                    skyLastSeen = cur;
                    skyLastSeenTick = now;
                    return;
                }
                if (!skyLastSeenTick || now - skyLastSeenTick < 1200) {
                    return;
                }
                SkyFreeHandle(&skyOrigMatHandle);
                skyOriginal = (cur && Alive(cur)) ? cur : nullptr;
                if (skyOriginal && !SkyRoot(skyOriginal, &skyOrigMatHandle)) {
                    skyOriginal = nullptr;
                }
                bool setOk = false;
                Call(skySetSkybox, nullptr, {skyMaterial}, &setOk);
                if (setOk) {
                    Log("[UltraSky] raymarched volumetric cloud sky applied on Ultra");
                    skyInstalled = true;
                    skyLastSeen = nullptr;
                    skyFaults = 0;
                } else {
                    Log("[UltraSky] skybox swap failed; will retry");
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                skyFaults++;
                // After a native fault do not call back into managed code; drop the
                // per-scene references (their roots are released on the next build)
                // and retry after a growing cooldown.
                skyMaterial = nullptr;
                skyOriginal = nullptr;
                skyInstalled = false;
                skyLastSeen = nullptr;
                if (skyFaults >= 8) {
                    skyUnavailable = true;
                    Log("[UltraSky] fault #%d; cloud sky disabled after repeated faults",
                        skyFaults);
                } else {
                    ULONGLONG cooldown = 3000ull << (skyFaults > 4 ? 4 : skyFaults - 1);
                    if (cooldown > 45000ull) {
                        cooldown = 45000ull;
                    }
                    skyResumeTick = GetTickCount64() + cooldown;
                    Log("[UltraSky] fault #%d; retrying in %llu ms", skyFaults, cooldown);
                }
            }
        }
        static void Clear() {
            // Our own skybox material and panorama persist across scene resets;
            // only the borrowed game material from the old scene is released.
            SkyFreeHandle(&skyOrigMatHandle);
            skyOriginal = nullptr;
            skyInstalled = false;
            skyLastSeen = nullptr;
            skyLastSeenTick = 0;
            skyLastTick = 0;
        }
    }
}
