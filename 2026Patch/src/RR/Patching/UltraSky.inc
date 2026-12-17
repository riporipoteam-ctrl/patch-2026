// Ultra-only procedural panoramic sky: a high-resolution equirectangular cloud
// panorama with a low sun, layered fBm clouds and cirrus, generated once on the
// CPU and applied to the current skybox material as Skybox/Panoramic. The
// original shader/texture are restored whenever native quality leaves Ultra.
namespace Themes {
    namespace UltraSky {
        static const int skyWidth = 1024;
        static const int skyHeight = 512;
        static void *skyTexClass = nullptr, *skyMatClass = nullptr, *skyShaderClass = nullptr,
                    *skyRenderSettingsClass = nullptr;
        static void *skyTexCtor = nullptr, *skyTexLoadRaw = nullptr, *skyTexApply = nullptr;
        static void *skyShaderFind = nullptr, *skyGetShader = nullptr, *skySetShader = nullptr;
        static void *skyGetMainTexture = nullptr, *skySetMainTexture = nullptr, *skyGetSkybox = nullptr;
        static void *skyTexture = nullptr, *skyShader = nullptr;
        static void *skyMaterial = nullptr, *skyOriginalShader = nullptr, *skyOriginalTexture = nullptr;
        static uintptr_t skyTextureHandle = 0;
        static int skyApplyArgc = 0;
        static bool skyResolved = false, skyUnavailable = false, skyApplied = false;
        static ULONGLONG skyLastTick = 0;

        static inline float SkyClamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }
        static inline float SkyMix(float a, float b, float t) { return a + (b - a) * t; }
        static inline float SkySmooth(float a, float b, float x) {
            float t = SkyClamp01((x - a) / (b - a));
            return t * t * (3.f - 2.f * t);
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
        static void SkyPixels(std::vector<unsigned char>& pixels) {
            pixels.resize(size_t(skyWidth) * size_t(skyHeight) * 4);
            const float pi = 3.14159265358979f;
            float sunX = 0.42f, sunY = 0.30f, sunZ = 0.86f;
            float sunLen = std::sqrt(sunX * sunX + sunY * sunY + sunZ * sunZ);
            sunX /= sunLen;
            sunY /= sunLen;
            sunZ /= sunLen;
            for (int y = 0; y < skyHeight; ++y) {
                float v = (float(y) + 0.5f) / float(skyHeight);
                float lat = (v - 0.5f) * pi;
                float cl = std::cos(lat), slat = std::sin(lat);
                for (int x = 0; x < skyWidth; ++x) {
                    float u = (float(x) + 0.5f) / float(skyWidth);
                    float lon = u * 2.f * pi;
                    float dx = cl * std::cos(lon), dy = slat, dz = cl * std::sin(lon);
                    float up = SkyClamp01(dy);
                    float horizon = std::pow(1.f - up, 4.f);
                    float r = SkyMix(0.07f, 0.78f, horizon);
                    float g = SkyMix(0.19f, 0.80f, horizon);
                    float b = SkyMix(0.46f, 0.82f, horizon);
                    float sd = dx * sunX + dy * sunY + dz * sunZ;
                    if (sd < 0.f) {
                        sd = 0.f;
                    }
                    float sun = std::pow(sd, 3000.f) * 5.f + std::pow(sd, 120.f) * 0.45f +
                                std::pow(sd, 6.f) * 0.14f;
                    r += sun;
                    g += sun * 0.84f;
                    b += sun * 0.60f;
                    float w1 = 0.f, w2 = 0.f;
                    if (dy > 0.01f) {
                        float t = 1.f / (dy + 0.10f);
                        float cu = dx * t * 0.55f, cv = dz * t * 0.55f;
                        w1 = SkyFbm(cu * 0.7f + 4.3f, cv * 0.7f + 1.7f, 2.1f, 3);
                        w2 = SkyFbm(cu * 0.7f + 9.1f, cv * 0.7f + 5.6f, 7.7f, 3);
                        cu += (w1 - 0.5f) * 1.25f;
                        cv += (w2 - 0.5f) * 1.25f;
                        float base = SkyFbm(cu, cv, 1.3f, 5);
                        float detail = SkyFbm(cu * 3.6f, cv * 3.6f, 4.9f, 3);
                        float density = SkySmooth(0.47f, 0.70f, base + (detail - 0.5f) * 0.22f);
                        if (density > 0.001f) {
                            float lightSample =
                                SkyFbm(cu + sunX * 0.45f, cv + sunZ * 0.45f, 1.3f, 4);
                            float lit = SkyClamp01(0.55f + (base - lightSample) * 3.4f);
                            lit = SkyClamp01(lit * (0.75f + 0.5f * std::pow(sd, 3.f)));
                            float cr = SkyMix(0.30f, 1.08f, lit);
                            float cg = SkyMix(0.35f, 1.02f, lit);
                            float cb = SkyMix(0.46f, 0.98f, lit);
                            float alpha = density * SkySmooth(0.02f, 0.16f, dy);
                            r = SkyMix(r, cr, alpha);
                            g = SkyMix(g, cg, alpha);
                            b = SkyMix(b, cb, alpha);
                        }
                        if (dy > 0.08f) {
                            float t2 = 1.f / (dy + 0.35f);
                            float u2 = dx * t2 * 0.32f + w1 * 0.6f;
                            float v2 = dz * t2 * 0.32f + w2 * 0.6f;
                            float wisp = SkyFbm(u2 * 2.2f, v2 * 2.2f, 9.4f, 4);
                            float wa = SkySmooth(0.58f, 0.82f, wisp) * 0.28f *
                                       SkySmooth(0.05f, 0.30f, dy);
                            r = SkyMix(r, 0.98f, wa);
                            g = SkyMix(g, 0.99f, wa);
                            b = SkyMix(b, 1.0f, wa);
                        }
                    }
                    if (dy < 0.f) {
                        float down = SkySmooth(0.f, 0.35f, -dy);
                        r = SkyMix(r, 0.17f, down);
                        g = SkyMix(g, 0.19f, down);
                        b = SkyMix(b, 0.24f, down);
                    }
                    size_t i = (size_t(y) * size_t(skyWidth) + size_t(x)) * 4;
                    pixels[i + 0] = (unsigned char)(SkyClamp01(r) * 255.f + 0.5f);
                    pixels[i + 1] = (unsigned char)(SkyClamp01(g) * 255.f + 0.5f);
                    pixels[i + 2] = (unsigned char)(SkyClamp01(b) * 255.f + 0.5f);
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
            skyGetShader = Method(skyMatClass, "get_shader", 0);
            skySetShader = Method(skyMatClass, "set_shader", 1);
            skyGetMainTexture = Method(skyMatClass, "get_mainTexture", 0);
            skySetMainTexture = Method(skyMatClass, "set_mainTexture", 1);
            skyGetSkybox = Method(skyRenderSettingsClass, "get_skybox", 0);
            Log("[UltraSky] API ctor=%d loadRaw=%d apply=%d find=%d shader=%d/%d mainTex=%d/%d skybox=%d",
                !!skyTexCtor, !!skyTexLoadRaw, !!skyTexApply, !!skyShaderFind, !!skyGetShader,
                !!skySetShader, !!skyGetMainTexture, !!skySetMainTexture, !!skyGetSkybox);
            bool ok = skyTexCtor && skyTexLoadRaw && skyTexApply && skyShaderFind && skyGetShader &&
                      skySetShader && skyGetMainTexture && skySetMainTexture && skyGetSkybox;
            if (!ok) {
                skyUnavailable = true;
            }
            return ok;
        }
        static bool SkyBuildTexture() {
            if (skyTexture) {
                return true;
            }
            if (!SkyResolve() || !UiRuntime::allocHandle) {
                return false;
            }
            ULONGLONG startTick = GetTickCount64();
            void* shaderName = stringNew("Skybox/Panoramic");
            bool ok = false;
            void* shader = shaderName ? Call(skyShaderFind, nullptr, {shaderName}, &ok) : nullptr;
            if (!ok || !shader) {
                Log("[UltraSky] Skybox/Panoramic shader not in build; sky untouched");
                skyUnavailable = true;
                return false;
            }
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
            bool rooted = false;
            void* boxed = Call(UiRuntime::allocHandle, nullptr, {tex}, &rooted);
            skyTextureHandle = rooted ? Unbox<uintptr_t>(boxed, 0) : 0;
            if (!skyTextureHandle) {
                Log("[UltraSky] texture root failed; sky untouched");
                skyUnavailable = true;
                return false;
            }
            (void)skyTextureHandle;
            skyTexture = tex;
            skyShader = shader;
            Log("[UltraSky] generated %dx%d cloud panorama in %llu ms", skyWidth, skyHeight,
                GetTickCount64() - startTick);
            return true;
        }
        static void Pump() {
            if (skyUnavailable || !UiRuntime::Ready()) {
                return;
            }
            ULONGLONG now = GetTickCount64();
            if (now - skyLastTick < 500) {
                return;
            }
            skyLastTick = now;
            __try {
                if (Ultra::selected) {
                    if (!skyTexture && !SkyBuildTexture()) {
                        return;
                    }
                    if (!skyMaterial || !Alive(skyMaterial)) {
                        bool ok = false;
                        void* mat = Call(skyGetSkybox, nullptr, {}, &ok);
                        if (!ok || !mat) {
                            skyUnavailable = true;
                            Log("[UltraSky] no skybox material; sky untouched");
                            return;
                        }
                        bool getOk = false;
                        void* oldShader = Call(skyGetShader, mat, {}, &getOk);
                        bool texOk = false;
                        void* oldTexture = Call(skyGetMainTexture, mat, {}, &texOk);
                        if (!getOk) {
                            skyUnavailable = true;
                            Log("[UltraSky] skybox shader unreadable; sky untouched");
                            return;
                        }
                        skyMaterial = mat;
                        skyOriginalShader = oldShader;
                        skyOriginalTexture = texOk ? oldTexture : nullptr;
                    }
                    bool shaderOk = false, texOk = false;
                    void* currentShader = Call(skyGetShader, skyMaterial, {}, &shaderOk);
                    void* currentTexture = Call(skyGetMainTexture, skyMaterial, {}, &texOk);
                    if (shaderOk && texOk && currentShader == skyShader && currentTexture == skyTexture) {
                        skyApplied = true;
                        return;
                    }
                    bool ok = false, ok2 = false;
                    Call(skySetShader, skyMaterial, {skyShader}, &ok);
                    Call(skySetMainTexture, skyMaterial, {skyTexture}, &ok2);
                    if (ok && ok2) {
                        if (!skyApplied) {
                            Log("[UltraSky] volumetric cloud sky applied on Ultra");
                        }
                        skyApplied = true;
                    } else {
                        Log("[UltraSky] apply failed shader=%d texture=%d", ok, ok2);
                    }
                } else if (skyMaterial) {
                    if (Alive(skyMaterial)) {
                        bool ok = false, ok2 = false;
                        if (skyOriginalShader) {
                            Call(skySetShader, skyMaterial, {skyOriginalShader}, &ok);
                        }
                        if (skyOriginalTexture) {
                            Call(skySetMainTexture, skyMaterial, {skyOriginalTexture}, &ok2);
                        } else {
                            void* none = nullptr;
                            Call(skySetMainTexture, skyMaterial, {none}, &ok2);
                        }
                        Log("[UltraSky] original sky restored shader=%d texture=%d", ok, ok2);
                    }
                    skyMaterial = nullptr;
                    skyOriginalShader = nullptr;
                    skyOriginalTexture = nullptr;
                    skyApplied = false;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                skyUnavailable = true;
                Log("[UltraSky] fault; sky feature disabled for this process");
            }
        }
        static void Clear() {
            skyMaterial = nullptr;
            skyOriginalShader = nullptr;
            skyOriginalTexture = nullptr;
            skyApplied = false;
            skyLastTick = 0;
        }
    }
}
