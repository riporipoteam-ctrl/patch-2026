// Ultra-only volumetric clouds over Rec Room's own skybox. The active
// RenderSettings.skybox material is inspected first: when it uses Unity's
// built-in Skybox/Procedural shader, its live settings (_SkyTint, _GroundColor,
// _AtmosphereThickness, _Exposure, sun size/disk and the directional sun) are
// baked into an equirectangular sky with the same Preetham model, and only the
// cloud layer is replaced by raymarched volumetric clouds. Non-procedural
// skyboxes are left untouched. The original shader, texture and exposure are
// restored when quality leaves Ultra or when any step fails.
//
// Lifecycle: the generated Texture2D is marked DontUnloadUnusedAsset and both it
// and the Skybox/Panoramic shader are rooted with persistent GCHANDLEs so they
// survive UiRuntime scene resets; the panorama is rebuilt when the room's sky
// changes or the game still releases it. The room material is captured only
// after it has been stable for a moment, and every apply is verified by reading
// the material back and rolled back on failure.
namespace Themes {
    namespace UltraSky {
        static const int skyWidth = 1024;
        static const int skyHeight = 512;
        static const float skyPi = 3.14159265358979f;
        static void *skyTexClass = nullptr, *skyMatClass = nullptr, *skyShaderClass = nullptr,
                    *skyRenderSettingsClass = nullptr, *skyObjectClass = nullptr;
        static void *skyTexCtor = nullptr, *skyTexLoadRaw = nullptr, *skyTexApply = nullptr;
        static void* skyShaderFind = nullptr;
        static void *skyGetShader = nullptr, *skySetShader = nullptr;
        static void *skyGetMainTexture = nullptr, *skySetMainTexture = nullptr;
        static void *skyGetSkybox = nullptr, *skySetHideFlags = nullptr;
        static void *skyMatGetColor = nullptr, *skyMatGetFloat = nullptr, *skySetFloat = nullptr;
        static void *skyGetName = nullptr, *skyRenderGetSun = nullptr;
        static void *skyComponentClass = nullptr, *skyTransformClass = nullptr,
                    *skyLightClass = nullptr;
        static void *skyComponentGetTransform = nullptr, *skyTransformGetForward = nullptr,
                    *skyLightGetColor = nullptr, *skyLightGetIntensity = nullptr;
        static void *skyTexture = nullptr, *skyShader = nullptr;
        static void *skyMaterial = nullptr, *skyOriginalShader = nullptr, *skyOriginalTexture = nullptr;
        static uintptr_t skyTextureHandle = 0, skyShaderHandle = 0, skyMaterialHandle = 0,
                         skyOrigShaderHandle = 0, skyOrigTexHandle = 0;
        static int skyApplyArgc = 0, skyTexCtorArgc = 0;
        static bool skyResolved = false, skyUnavailable = false, skyApplied = false;
        static int skyFaults = 0;
        static void* skyLastSeen = nullptr;
        static ULONGLONG skyLastTick = 0, skyResumeTick = 0, skyLastSeenTick = 0;
        static float skyOriginalExposure = 1.f;
        static bool skyParamsValid = false;
        struct SkyProcedural {
            float skyTint[3];
            float ground[3];
            float atmosphere;
            float exposure;
            float sunSize;
            float sunConv;
            float sunDisk;
            float sunDir[3];
            float lightCol[3];
        };
        static SkyProcedural skyParams;

        static inline float SkyClamp01(float v) {
            return v < 0.f ? 0.f : (v > 1.f ? 1.f : v);
        }
        static inline float SkyMix(float a, float b, float t) {
            return a + (b - a) * t;
        }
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
            uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u +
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
        static float skySunX = 0.4468f, skySunY = 0.3345f, skySunZ = 0.8297f;

        static float SkyDensity(float px, float py, float pz) {
            float hfrac = (py - skyCloudBase) / (skyCloudTop - skyCloudBase);
            if (hfrac <= 0.f || hfrac >= 1.f) {
                return 0.f;
            }
            float cover = SkyFbm(px * 0.00011f + 3.1f, 7.3f, pz * 0.00011f + 1.9f, 3);
            float coverMask = SkySmooth(0.34f, 0.51f, cover);
            if (coverMask <= 0.001f) {
                return 0.f;
            }
            float profile = SkySmooth(0.f, 0.16f, hfrac) * SkySmooth(1.f, 0.46f, hfrac);
            float base = SkyFbm(px * 0.00050f, py * 0.00070f, pz * 0.00050f, 4);
            float detail = SkyFbm(px * 0.0020f, py * 0.0023f, pz * 0.0020f, 3);
            float shape = base * 0.68f + detail * 0.32f;
            float d = (shape * coverMask * 3.40f - 0.80f) * profile;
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
                float sunT = std::exp(-tau * 1.15f);
                float hfrac = (py - skyCloudBase) / (skyCloudTop - skyCloudBase);
                float amb = 0.17f + 0.20f * SkyClamp01(hfrac);
                float lit = sunT * (2.70f * sunPhase) + amb;
                float rr = lit * 1.00f + 0.025f;
                float gg = lit * 0.98f + 0.040f;
                float bb = lit * 0.95f + 0.070f;
                float stepT = std::exp(-dens * dt * 0.0014f);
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

        // ---- stock Skybox/Procedural bake (Unity built-in shader math) -------
        static inline float SkyPScale(float inCos) {
            float x = 1.f - inCos;
            return 0.25f *
                   std::exp(-0.00287f + x * (0.459f + x * (3.83f + x * (-6.80f + x * 5.25f))));
        }
        static void SkyProceduralColor(float dx, float dy, float dz, const SkyProcedural& p,
                                       float& outR, float& outG, float& outB) {
            float tintGamma[3];
            const float defW[3] = {0.65f, 0.57f, 0.475f};
            float invW[3];
            for (int c = 0; c < 3; ++c) {
                tintGamma[c] = std::pow(p.skyTint[c] > 0.f ? p.skyTint[c] : 0.f, 1.f / 2.2f);
                float w = (defW[c] - 0.15f) + 0.30f * (1.f - tintGamma[c]);
                if (w < 0.05f) {
                    w = 0.05f;
                }
                invW[c] = 1.f / std::pow(w, 4.f);
            }
            float kR = 0.0025f * std::pow(p.atmosphere > 0.f ? p.atmosphere : 0.f, 2.5f);
            float kKrESun = kR * 20.f;
            float kKr4PI = kR * 4.f * skyPi;
            const float kKmESun = 0.02f;
            const float kKm4PI = 0.001f * 4.f * skyPi;
            const float outer = 1.025f;
            const float inner = 1.f;
            const float outer2 = outer * outer;
            const float camH = 0.0001f;
            const float sScale = 40.f;
            const float sScaleOver = 160.f;
            const float* L = p.sunDir;
            const float camY = inner + camH;
            float cIn[3] = {0.f, 0.f, 0.f}, cOut[3] = {0.f, 0.f, 0.f};
            if (dy >= 0.f) {
                float farDist = std::sqrt(outer2 + dy * dy - inner) - inner * dy;
                float depth = std::exp(sScaleOver * (-camH));
                float startAngle = dy * camY / camY;
                float startOffset = depth * SkyPScale(startAngle);
                float sampleLength = farDist * 0.5f;
                float scaledLength = sampleLength * sScale;
                float sx = dx * sampleLength, sy = dy * sampleLength, sz = dz * sampleLength;
                float px = sx * 0.5f, py = camY + sy * 0.5f, pz = sz * 0.5f;
                float front[3] = {0.f, 0.f, 0.f};
                for (int i = 0; i < 2; ++i) {
                    float h = std::sqrt(px * px + py * py + pz * pz);
                    depth = std::exp(sScaleOver * (inner - h));
                    float lightAngle = (L[0] * px + L[1] * py + L[2] * pz) / h;
                    float cameraAngle = (dx * px + dy * py + dz * pz) / h;
                    float scatter = startOffset + depth * (SkyPScale(lightAngle) - SkyPScale(cameraAngle));
                    if (scatter < 0.f) {
                        scatter = 0.f;
                    } else if (scatter > 50.f) {
                        scatter = 50.f;
                    }
                    for (int c = 0; c < 3; ++c) {
                        float att = std::exp(-scatter * (invW[c] * kKr4PI + kKm4PI));
                        front[c] += att * (depth * scaledLength);
                    }
                    px += sx;
                    py += sy;
                    pz += sz;
                }
                for (int c = 0; c < 3; ++c) {
                    cIn[c] = front[c] * (invW[c] * kKrESun);
                    cOut[c] = front[c] * kKmESun;
                }
            } else {
                float minD = dy < -0.001f ? dy : -0.001f;
                float farDist = (-camH) / minD;
                float posX = dx * farDist, posY = camY + dy * farDist, posZ = dz * farDist;
                float depth = std::exp((-camH) * 4.f);
                float cameraAngle = -(dx * posX + dy * posY + dz * posZ);
                float lightAngle = L[0] * posX + L[1] * posY + L[2] * posZ;
                float cameraScale = SkyPScale(cameraAngle);
                float lightScale = SkyPScale(lightAngle);
                float cameraOffset = depth * cameraScale;
                float temp = lightScale + cameraScale;
                float sampleLength = farDist * 0.5f;
                float scaledLength = sampleLength * sScale;
                float px = dx * sampleLength * 0.5f;
                float py = camY + dy * sampleLength * 0.5f;
                float pz = dz * sampleLength * 0.5f;
                float h = std::sqrt(px * px + py * py + pz * pz);
                depth = std::exp(sScaleOver * (inner - h));
                float scatter = depth * temp - cameraOffset;
                if (scatter < 0.f) {
                    scatter = 0.f;
                } else if (scatter > 50.f) {
                    scatter = 50.f;
                }
                for (int c = 0; c < 3; ++c) {
                    float att = std::exp(-scatter * (invW[c] * kKr4PI + kKm4PI));
                    cIn[c] = att * (depth * scaledLength) * (invW[c] * kKrESun + kKmESun);
                    cOut[c] = att < 0.f ? 0.f : (att > 1.f ? 1.f : att);
                }
            }
            float eyeCos = L[0] * dx + L[1] * dy + L[2] * dz;
            float rayleigh = 0.75f + 0.75f * eyeCos * eyeCos;
            float skyCol[3], groundCol[3], col[3];
            for (int c = 0; c < 3; ++c) {
                skyCol[c] = p.exposure * (cIn[c] * rayleigh);
                groundCol[c] = p.exposure * (cIn[c] + p.ground[c] * cOut[c]);
            }
            float yv = (-dy) / 0.02f;
            float blend = SkyClamp01(yv);
            for (int c = 0; c < 3; ++c) {
                col[c] = skyCol[c] * (1.f - blend) + groundCol[c] * blend;
            }
            if (p.sunDisk > 0.5f && yv < 0.f) {
                float lcLen = std::sqrt(p.lightCol[0] * p.lightCol[0] + p.lightCol[1] * p.lightCol[1] +
                                        p.lightCol[2] * p.lightCol[2]);
                float li = lcLen < 0.25f ? 0.25f : (lcLen > 1.f ? 1.f : lcLen);
                float atten = 0.f;
                if (p.sunDisk < 1.5f) {
                    float ddx = L[0] - dx, ddy = L[1] - dy, ddz = L[2] - dz;
                    float dist = std::sqrt(ddx * ddx + ddy * ddy + ddz * ddz);
                    float spot = 1.f - SkySmooth(0.f, p.sunSize > 1e-4f ? p.sunSize : 1e-4f, dist);
                    atten = spot * spot;
                    for (int c = 0; c < 3; ++c) {
                        float sc = 27.f * SkyClamp01(cOut[c] * 8000.f);
                        col[c] += sc * p.lightCol[c] / li * atten;
                    }
                } else {
                    float dotLD = L[0] * dx + L[1] * dy + L[2] * dz;
                    if (dotLD < 0.f) {
                        dotLD = 0.f;
                    }
                    float focused = std::pow(dotLD, p.sunConv > 0.1f ? p.sunConv : 0.1f);
                    float ec = -focused;
                    float temp = 1.f + 0.9801f - 2.f * (-0.99f) * ec;
                    if (temp < 1e-4f) {
                        temp = 1e-4f;
                    }
                    float expn = std::pow(p.sunSize > 0.f ? p.sunSize : 0.f, 0.65f) * 10.f;
                    temp = std::pow(temp, expn);
                    if (temp < 1e-6f) {
                        temp = 1e-6f;
                    }
                    atten = 1.5f * ((1.f - 0.9801f) / (2.f + 0.9801f)) * (1.f + ec * ec) / temp;
                    for (int c = 0; c < 3; ++c) {
                        float sc = 15.f * SkyClamp01(cOut[c]);
                        col[c] += sc * p.lightCol[c] / li * atten;
                    }
                }
            }
            outR = col[0];
            outG = col[1];
            outB = col[2];
        }
        static void SkyPixels(std::vector<unsigned char>& pixels, const SkyProcedural& p) {
            pixels.resize(size_t(skyWidth) * size_t(skyHeight) * 4);
            skySunX = p.sunDir[0];
            skySunY = p.sunDir[1];
            skySunZ = p.sunDir[2];
            for (int y = 0; y < skyHeight; ++y) {
                float v = (float(y) + 0.5f) / float(skyHeight);
                float elev = (v - 0.5f) * skyPi;
                float cl = std::cos(elev), slat = std::sin(elev);
                for (int x = 0; x < skyWidth; ++x) {
                    float u = (float(x) + 0.5f) / float(skyWidth);
                    float lon = (0.5f - u) * 2.f * skyPi;
                    float dx = cl * std::cos(lon), dy = slat, dz = cl * std::sin(lon);
                    float r, g, b;
                    SkyProceduralColor(dx, dy, dz, p, r, g, b);
                    if (dy > 0.004f) {
                        float cr = 0.f, cg = 0.f, cb = 0.f, ca = 0.f;
                        SkyCloudColor(dx, dy, dz, cr, cg, cb, ca);
                        if (ca > 0.001f) {
                            r = r * (1.f - ca) + cr;
                            g = g * (1.f - ca) + cg;
                            b = b * (1.f - ca) + cb;
                        }
                    }
                    r = std::pow(SkyTone(r), 1.f / 2.2f);
                    g = std::pow(SkyTone(g), 1.f / 2.2f);
                    b = std::pow(SkyTone(b), 1.f / 2.2f);
                    size_t i = (size_t(y) * size_t(skyWidth) + size_t(x)) * 4;
                    pixels[i + 0] = (unsigned char)(SkyClamp01(r) * 255.f + 0.5f);
                    pixels[i + 1] = (unsigned char)(SkyClamp01(g) * 255.f + 0.5f);
                    pixels[i + 2] = (unsigned char)(SkyClamp01(b) * 255.f + 0.5f);
                    pixels[i + 3] = 255;
                }
            }
        }

        struct SkyColor4 {
            float r, g, b, a;
        };
        static void SkyNameAscii(void* str, char* out, size_t cap) {
            if (!cap) {
                return;
            }
            out[0] = 0;
            if (!str) {
                return;
            }
            int32_t len = At<int32_t>(str, 0x10);
            const wchar_t* chars = reinterpret_cast<const wchar_t*>((uintptr_t)str + 0x14);
            if (len < 0) {
                len = 0;
            }
            size_t n = 0;
            for (int32_t i = 0; i < len && n + 1 < cap; ++i) {
                wchar_t c = chars[i];
                out[n++] = (c >= 32 && c < 127) ? static_cast<char>(c) : '?';
            }
            out[n] = 0;
        }
        static bool SkyGetColorProp(void* mat, const char* name, float out[3]) {
            if (!skyMatGetColor) {
                return false;
            }
            bool ok = false;
            void* s = stringNew(name);
            if (!s) {
                return false;
            }
            void* boxed = Call(skyMatGetColor, mat, {s}, &ok);
            if (!ok || !boxed) {
                return false;
            }
            const SkyColor4* c =
                reinterpret_cast<const SkyColor4*>(reinterpret_cast<uintptr_t>(boxed) + 0x10);
            out[0] = c->r;
            out[1] = c->g;
            out[2] = c->b;
            return true;
        }
        static bool SkyGetFloatProp(void* mat, const char* name, float& out) {
            if (!skyMatGetFloat) {
                return false;
            }
            bool ok = false;
            void* s = stringNew(name);
            if (!s) {
                return false;
            }
            void* boxed = Call(skyMatGetFloat, mat, {s}, &ok);
            if (!ok || !boxed) {
                return false;
            }
            out = Unbox<float>(boxed, out);
            return true;
        }
        static bool SkySetFloatProp(void* mat, const char* name, float value) {
            if (!skySetFloat) {
                return false;
            }
            bool ok = false;
            void* s = stringNew(name);
            if (!s) {
                return false;
            }
            Call(skySetFloat, mat, {s, &value}, &ok);
            return ok;
        }
        static void SkyReadSun(SkyProcedural& p) {
            if (!skyRenderGetSun) {
                return;
            }
            bool ok = false;
            void* sun = Call(skyRenderGetSun, nullptr, {}, &ok);
            if (!ok || !sun || !Alive(sun)) {
                Log("[UltraSky] no RenderSettings.sun; using default sun direction");
                return;
            }
            bool gotDir = false, gotCol = false;
            if (skyComponentGetTransform && skyTransformGetForward) {
                bool tok = false;
                void* tr = Call(skyComponentGetTransform, sun, {}, &tok);
                if (tok && tr && Alive(tr)) {
                    bool fok = false;
                    void* boxed = Call(skyTransformGetForward, tr, {}, &fok);
                    if (fok && boxed) {
                        const float* v =
                            reinterpret_cast<const float*>(reinterpret_cast<uintptr_t>(boxed) + 0x10);
                        float x = -v[0], y = -v[1], z = -v[2];
                        float len = std::sqrt(x * x + y * y + z * z);
                        if (len > 0.0001f) {
                            p.sunDir[0] = x / len;
                            p.sunDir[1] = y / len;
                            p.sunDir[2] = z / len;
                            gotDir = true;
                        }
                    }
                }
            }
            if (skyLightGetColor) {
                bool cok = false;
                void* boxed = Call(skyLightGetColor, sun, {}, &cok);
                if (cok && boxed) {
                    const SkyColor4* c =
                        reinterpret_cast<const SkyColor4*>(reinterpret_cast<uintptr_t>(boxed) + 0x10);
                    p.lightCol[0] = c->r;
                    p.lightCol[1] = c->g;
                    p.lightCol[2] = c->b;
                    gotCol = true;
                }
            }
            float intensity = 1.f;
            if (skyLightGetIntensity) {
                bool iok = false;
                void* boxed = Call(skyLightGetIntensity, sun, {}, &iok);
                if (iok && boxed) {
                    intensity = Unbox<float>(boxed, 1.f);
                }
            }
            if (gotCol) {
                if (intensity < 0.f) {
                    intensity = 0.f;
                } else if (intensity > 2.f) {
                    intensity = 2.f;
                }
                for (int c = 0; c < 3; ++c) {
                    float v = p.lightCol[c] * intensity;
                    p.lightCol[c] = v < 0.f ? 0.f : (v > 2.f ? 2.f : v);
                }
            }
            Log("[UltraSky] sun dir=%.2f,%.2f,%.2f fromLight=%d light=%.2f,%.2f,%.2f gotCol=%d",
                p.sunDir[0], p.sunDir[1], p.sunDir[2], gotDir ? 1 : 0, p.lightCol[0], p.lightCol[1],
                p.lightCol[2], gotCol ? 1 : 0);
        }
        static bool SkyReadProcedural(void* mat, SkyProcedural& p) {
            std::memset(&p, 0, sizeof(p));
            p.skyTint[0] = p.skyTint[1] = p.skyTint[2] = 0.214f;
            p.ground[0] = 0.369f;
            p.ground[1] = 0.349f;
            p.ground[2] = 0.341f;
            p.atmosphere = 1.f;
            p.exposure = 1.3f;
            p.sunSize = 0.04f;
            p.sunConv = 5.f;
            p.sunDisk = 2.f;
            p.sunDir[0] = 0.4468f;
            p.sunDir[1] = 0.3345f;
            p.sunDir[2] = 0.8297f;
            p.lightCol[0] = 1.f;
            p.lightCol[1] = 0.95f;
            p.lightCol[2] = 0.85f;
            if (!skyGetShader || !skyGetName) {
                return false;
            }
            bool ok = false;
            void* shader = Call(skyGetShader, mat, {}, &ok);
            if (!ok || !shader) {
                Log("[UltraSky] skybox material has no shader; leaving stock sky alone");
                return false;
            }
            bool nok = false;
            void* name = Call(skyGetName, shader, {}, &nok);
            char buf[96];
            SkyNameAscii(nok ? name : nullptr, buf, sizeof(buf));
            bool proc = nok && StrEq(name, L"Skybox/Procedural");
            Log("[UltraSky] skybox shader=\"%s\" procedural=%d", buf, proc ? 1 : 0);
            if (!proc) {
                return false;
            }
            SkyGetColorProp(mat, "_SkyTint", p.skyTint);
            SkyGetColorProp(mat, "_GroundColor", p.ground);
            SkyGetFloatProp(mat, "_AtmosphereThickness", p.atmosphere);
            SkyGetFloatProp(mat, "_Exposure", p.exposure);
            SkyGetFloatProp(mat, "_SunSize", p.sunSize);
            SkyGetFloatProp(mat, "_SunSizeConvergence", p.sunConv);
            SkyGetFloatProp(mat, "_SunDisk", p.sunDisk);
            if (p.atmosphere < 0.f) {
                p.atmosphere = 0.f;
            } else if (p.atmosphere > 5.f) {
                p.atmosphere = 5.f;
            }
            if (p.sunConv < 1.f) {
                p.sunConv = 1.f;
            } else if (p.sunConv > 10.f) {
                p.sunConv = 10.f;
            }
            if (p.sunSize < 0.f) {
                p.sunSize = 0.f;
            } else if (p.sunSize > 1.f) {
                p.sunSize = 1.f;
            }
            SkyReadSun(p);
            Log("[UltraSky] procedural sky tint=%.3f,%.3f,%.3f ground=%.3f,%.3f,%.3f atm=%.2f "
                "exp=%.2f sun=%.2f/%.2f disk=%.0f",
                p.skyTint[0], p.skyTint[1], p.skyTint[2], p.ground[0], p.ground[1], p.ground[2],
                p.atmosphere, p.exposure, p.sunSize, p.sunConv, p.sunDisk);
            return true;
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
            skyObjectClass = classFromName(core, "UnityEngine", "Object");
            skyComponentClass = classFromName(core, "UnityEngine", "Component");
            skyTransformClass = classFromName(core, "UnityEngine", "Transform");
            skyLightClass = classFromName(core, "UnityEngine", "Light");
            if (!skyTexClass || !skyMatClass || !skyShaderClass || !skyRenderSettingsClass) {
                Log("[UltraSky] classes missing tex=%d mat=%d shader=%d rs=%d", !!skyTexClass,
                    !!skyMatClass, !!skyShaderClass, !!skyRenderSettingsClass);
                skyUnavailable = true;
                return false;
            }
            skyTexCtor = Method(skyTexClass, ".ctor", 4);
            skyTexCtorArgc = skyTexCtor ? 4 : 0;
            if (!skyTexCtor) {
                skyTexCtor = Method(skyTexClass, ".ctor", 2);
                skyTexCtorArgc = skyTexCtor ? 2 : 0;
            }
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
            skyMatGetColor = Method(skyMatClass, "GetColor", 1);
            skyMatGetFloat = Method(skyMatClass, "GetFloat", 1);
            skySetFloat = Method(skyMatClass, "SetFloat", 2);
            skyGetName = skyObjectClass ? Method(skyObjectClass, "get_name", 0) : nullptr;
            skyGetSkybox = Method(skyRenderSettingsClass, "get_skybox", 0);
            skyRenderGetSun = Method(skyRenderSettingsClass, "get_sun", 0);
            skySetHideFlags = skyObjectClass ? Method(skyObjectClass, "set_hideFlags", 1) : nullptr;
            skyComponentGetTransform =
                skyComponentClass ? Method(skyComponentClass, "get_transform", 0) : nullptr;
            skyTransformGetForward =
                skyTransformClass ? Method(skyTransformClass, "get_forward", 0) : nullptr;
            skyLightGetColor = skyLightClass ? Method(skyLightClass, "get_color", 0) : nullptr;
            skyLightGetIntensity =
                skyLightClass ? Method(skyLightClass, "get_intensity", 0) : nullptr;
            Log("[UltraSky] API ctor=%d/%d loadRaw=%d apply=%d find=%d shader=%d/%d mainTex=%d/%d "
                "skybox=%d hideFlags=%d props=%d/%d/%d name=%d sun=%d/%d",
                !!skyTexCtor, skyTexCtorArgc, !!skyTexLoadRaw, !!skyTexApply, !!skyShaderFind,
                !!skyGetShader, !!skySetShader, !!skyGetMainTexture, !!skySetMainTexture,
                !!skyGetSkybox, !!skySetHideFlags, !!skyMatGetColor, !!skyMatGetFloat, !!skySetFloat,
                !!skyGetName, !!skyRenderGetSun, !!skyLightGetColor);
            bool ok = skyTexCtor && skyTexLoadRaw && skyTexApply && skyShaderFind && skyGetShader &&
                      skySetShader && skyGetMainTexture && skySetMainTexture && skyGetSkybox;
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
        static void SkyReleaseMaterial() {
            SkyFreeHandle(&skyMaterialHandle);
            SkyFreeHandle(&skyOrigShaderHandle);
            SkyFreeHandle(&skyOrigTexHandle);
            skyMaterial = nullptr;
            skyOriginalShader = nullptr;
            skyOriginalTexture = nullptr;
            skyApplied = false;
            skyLastSeen = nullptr;
            skyLastSeenTick = 0;
        }
        static void SkyDropTexture() {
            skyTexture = nullptr;
            SkyFreeHandle(&skyTextureHandle);
        }
        static bool SkyEnsureShader() {
            if (skyShader && Alive(skyShader)) {
                return true;
            }
            skyShader = nullptr;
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
        static bool SkyBuildTexture(const SkyProcedural& p) {
            if (!SkyResolve() || !UiRuntime::allocHandle) {
                return false;
            }
            ULONGLONG startTick = GetTickCount64();
            if (!SkyEnsureShader()) {
                Log("[UltraSky] Skybox/Panoramic shader not in build; stock sky left in place");
                skyUnavailable = true;
                return false;
            }
            bool ok = false;
            std::vector<unsigned char> pixels;
            SkyPixels(pixels, p);
            void* tex = objectNew(skyTexClass);
            if (!tex) {
                Log("[UltraSky] Texture2D allocation failed; stock sky left in place");
                skyResumeTick = GetTickCount64() + 5000;
                return false;
            }
            int32_t w = skyWidth, h = skyHeight, format = 4;
            bool mips = false;
            if (skyTexCtorArgc == 2) {
                Call(skyTexCtor, tex, {&w, &h}, &ok);
            } else {
                Call(skyTexCtor, tex, {&w, &h, &format, &mips}, &ok);
            }
            if (!ok) {
                Log("[UltraSky] Texture2D ctor failed; stock sky left in place");
                skyResumeTick = GetTickCount64() + 5000;
                return false;
            }
            void* data = pixels.data();
            int32_t length = static_cast<int32_t>(pixels.size());
            Call(skyTexLoadRaw, tex, {&data, &length}, &ok);
            if (!ok) {
                Log("[UltraSky] LoadRawTextureData failed; stock sky left in place");
                skyResumeTick = GetTickCount64() + 5000;
                return false;
            }
            if (skyApplyArgc == 2) {
                bool updateMips = false, noLongerReadable = false;
                Call(skyTexApply, tex, {&updateMips, &noLongerReadable}, &ok);
            } else {
                Call(skyTexApply, tex, {}, &ok);
            }
            if (!ok) {
                Log("[UltraSky] Texture2D.Apply failed; stock sky left in place");
                skyResumeTick = GetTickCount64() + 5000;
                return false;
            }
            if (skySetHideFlags) {
                int32_t flags = 32; // HideFlags.DontUnloadUnusedAsset
                bool flagsOk = false;
                Call(skySetHideFlags, tex, {&flags}, &flagsOk);
            }
            SkyDropTexture();
            if (!SkyRoot(tex, &skyTextureHandle)) {
                Log("[UltraSky] texture root failed; stock sky left in place");
                skyResumeTick = GetTickCount64() + 5000;
                return false;
            }
            skyTexture = tex;
            Log("[UltraSky] baked stock sky + raymarched volumetric clouds in %llu ms",
                GetTickCount64() - startTick);
            return true;
        }
        static bool SkyRestoreMaterial(void* mat) {
            bool shaderOk = false, texOk = false;
            if (skyOriginalShader && Alive(skyOriginalShader)) {
                Call(skySetShader, mat, {skyOriginalShader}, &shaderOk);
            }
            if (skyOriginalTexture && Alive(skyOriginalTexture)) {
                Call(skySetMainTexture, mat, {skyOriginalTexture}, &texOk);
            } else if (!skyOriginalTexture) {
                void* none = nullptr;
                Call(skySetMainTexture, mat, {none}, &texOk);
            }
            SkySetFloatProp(mat, "_Exposure", skyOriginalExposure);
            return shaderOk && (texOk || !skyOriginalTexture);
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
                    if (skyMaterial && Alive(skyMaterial)) {
                        void* cur = Call(skyGetSkybox, nullptr, {}, &ok);
                        if (ok && cur == skyMaterial) {
                            bool restored = SkyRestoreMaterial(skyMaterial);
                            Log("[UltraSky] volumetric clouds removed restore=%d", restored);
                        }
                    }
                    if (skyMaterial || skyApplied || skyLastSeen) {
                        SkyReleaseMaterial();
                    }
                    return;
                }
                if (!skyShader || !Alive(skyShader)) {
                    skyShader = nullptr;
                    if (!SkyEnsureShader()) {
                        return;
                    }
                }
                if (skyTexture && !Alive(skyTexture)) {
                    Log("[UltraSky] cached panorama released by the game; rebuilding");
                    SkyDropTexture();
                }
                void* mat = Call(skyGetSkybox, nullptr, {}, &ok);
                if (!ok || !mat || !Alive(mat)) {
                    return;
                }
                if (mat != skyMaterial) {
                    SkyReleaseMaterial();
                    SkyDropTexture();
                    if (!SkyRoot(mat, &skyMaterialHandle)) {
                        return;
                    }
                    skyMaterial = mat;
                    bool shaderRead = false, texRead = false;
                    void* oldShader = Call(skyGetShader, mat, {}, &shaderRead);
                    void* oldTexture = Call(skyGetMainTexture, mat, {}, &texRead);
                    if (!shaderRead || !oldShader || !Alive(oldShader)) {
                        SkyReleaseMaterial();
                        skyResumeTick = now + 5000;
                        return;
                    }
                    skyOriginalShader = oldShader;
                    if (!SkyRoot(oldShader, &skyOrigShaderHandle)) {
                        SkyReleaseMaterial();
                        skyResumeTick = now + 5000;
                        return;
                    }
                    if (texRead && oldTexture && Alive(oldTexture)) {
                        skyOriginalTexture = oldTexture;
                        SkyRoot(oldTexture, &skyOrigTexHandle);
                    }
                    skyOriginalExposure = 1.f;
                    SkyGetFloatProp(mat, "_Exposure", skyOriginalExposure);
                    skyParamsValid = SkyReadProcedural(mat, skyParams);
                    skyApplied = false;
                    skyLastSeen = nullptr;
                }
                if (!skyMaterial || !Alive(skyMaterial)) {
                    SkyReleaseMaterial();
                    return;
                }
                // Let a room-load skybox settle before mutating the material.
                if (mat != skyLastSeen) {
                    skyLastSeen = mat;
                    skyLastSeenTick = now;
                    return;
                }
                if (!skyLastSeenTick || now - skyLastSeenTick < 1200) {
                    return;
                }
                if (!skyParamsValid) {
                    return;
                }
                if (!skyTexture && !SkyBuildTexture(skyParams)) {
                    return;
                }
                bool shaderRead = false, texRead = false;
                void* curShader = Call(skyGetShader, mat, {}, &shaderRead);
                void* curTexture = Call(skyGetMainTexture, mat, {}, &texRead);
                if (shaderRead && texRead && curShader == skyShader && curTexture == skyTexture) {
                    if (!skyApplied) {
                        Log("[UltraSky] procedural sky + volumetric clouds active on Ultra");
                        skyApplied = true;
                    }
                    skyFaults = 0;
                    return;
                }
                bool setShaderOk = false, setTexOk = false;
                Call(skySetShader, mat, {skyShader}, &setShaderOk);
                SkySetFloatProp(mat, "_Exposure", 1.f);
                Call(skySetMainTexture, mat, {skyTexture}, &setTexOk);
                bool verifyShader = false, verifyTex = false;
                if (setShaderOk && setTexOk) {
                    void* checkShader = Call(skyGetShader, mat, {}, &verifyShader);
                    void* checkTex = Call(skyGetMainTexture, mat, {}, &verifyTex);
                    if (verifyShader && verifyTex && checkShader == skyShader && checkTex == skyTexture) {
                        Log("[UltraSky] procedural sky + volumetric clouds applied on Ultra");
                        skyApplied = true;
                        skyFaults = 0;
                        return;
                    }
                }
                bool restored = SkyRestoreMaterial(mat);
                skyApplied = false;
                Log("[UltraSky] apply failed shader=%d texture=%d verify=%d/%d; stock sky restored=%d",
                    setShaderOk, setTexOk, verifyShader, verifyTex, restored);
                skyResumeTick = now + 5000;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                skyFaults++;
                skyMaterial = nullptr;
                skyOriginalShader = nullptr;
                skyOriginalTexture = nullptr;
                skyApplied = false;
                skyLastSeen = nullptr;
                skyLastSeenTick = 0;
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
            // The baked panorama belongs to the old room's sky; the next room
            // rebuilds it from its own Skybox/Procedural settings.
            SkyReleaseMaterial();
            SkyDropTexture();
            skyParamsValid = false;
            skyLastTick = 0;
        }
    }
}
