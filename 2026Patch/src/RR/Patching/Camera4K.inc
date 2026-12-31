// 4K share-camera capture (owner order 2026-12-31: in-game photos are
// ~730p trash, wants 4K). Included inside namespace RR::Patches after
// UiRuntime.inc, reusing the Themes IL2CPP helpers (Image/Method/Call/
// HookMethod/codeSlot). Camera4K::Start is called from Patches::Send after
// TextFix::Start, which resolves codeSlot.
//
// Diagnosis this is built on: no patch code touched the camera before, so
// capture size/quality were whatever the stock 2026 client chose. The
// server stores uploads byte-for-byte (16 MiB cap), but the img worker
// crushes a bare sharecamera fetch to a 512px tile and snaps explicit
// widths to <=2048, so even a large original would display small. The
// capture fix here plus the img/api companion change close both ends.
//
// Strategy, fail-open at every step (any doubt forwards the original call
// with the original arguments):
//  1. RenderTexture creation (ctor + GetTemporary): a photo-shaped target
//     (Camera4KLogic::PhotoShaped) is created at 3840 wide instead, so the
//     camera renders real 4K detail with identical framing/aspect. Only
//     while such a target exists (camera equipped/preview) does the GPU
//     pay for 4K; ordinary gameplay rendering is untouched.
//  2. Texture2D.ReadPixels: when the active target is the upscaled 4K
//     surface but the destination texture/rect still describe the stock
//     size, resize the destination and read the full frame. Without this
//     the photo would be a stock-size corner crop of the 4K frame.
//  3. ImageConversion.EncodeToJPG: log texture size + quality (the proof
//     line) and raise quality to 95 for photo-size textures.
//  4. ScreenCapture: bump superSize so a screenshot path also lands >=4K.
// Every hook logs under [Camera4K]; the encode line is the before/after
// evidence (stock size/quality on an observe run, 3840x2160 q95 after).
// FLUXREC_DISABLE_CAMERA4K=1 disables; FLUXREC_CAMERA_4K_OBSERVE=1 logs
// only and changes nothing (use it to measure the stock capture first).
#include "Camera4KLogic.h"

namespace Camera4K {
    using namespace Themes;
    namespace Logic = Camera4KLogic;

    static volatile LONG started = 0;
    static bool observeOnly = false;
    static int maxTextureSize = 0;
    static void *mTexWidth = nullptr, *mTexHeight = nullptr, *mRtActive = nullptr;
    static void *mTexResize = nullptr, *mScreenWidth = nullptr;
    static void *mCaptureAsTexture1 = nullptr, *mCaptureFile2 = nullptr;

    static int TexDim(void* method, void* tex) {
        bool ok = false;
        void* boxed = Call(method, tex, {}, &ok);
        return ok ? Unbox<int32_t>(boxed, 0) : 0;
    }
    static LONG rtLogCount = 0;
    static void LogRt(const char* what, int w, int h, int outW, int outH) {
        const LONG n = InterlockedIncrement(&rtLogCount);
        if (n <= 20 || n % 100 == 0) {
            Log("[Camera4K] %s %dx%d -> %dx%d observe=%d count=%ld", what, w, h, outW, outH, observeOnly,
                n);
        }
    }
    // Returns the size to actually create. Observe mode and non-photo
    // surfaces return the stock size unchanged.
    static Logic::Size CaptureSize(const char* what, int w, int h) {
        Logic::Size out = Logic::UpscaledSize(w, h, maxTextureSize);
        if (out.width != w || out.height != h) {
            LogRt(what, w, h, observeOnly ? w : out.width, observeOnly ? h : out.height);
            if (observeOnly) {
                return {w, h};
            }
        }
        return out;
    }

    // ---- RenderTexture constructors (instance, hidden MethodInfo last) ----
    static void (*rtCtor3Original)(void*, int, int, int, void*) = nullptr;
    static void RtCtor3(void* self, int w, int h, int depth, void* method) {
        __try {
            Logic::Size s = CaptureSize("RenderTexture.ctor3", w, h);
            w = s.width;
            h = s.height;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] RenderTexture.ctor3 fault; stock size retained");
        }
        rtCtor3Original(self, w, h, depth, method);
    }
    static void (*rtCtor4Original)(void*, int, int, int, int, void*) = nullptr;
    static void RtCtor4(void* self, int w, int h, int depth, int format, void* method) {
        __try {
            Logic::Size s = CaptureSize("RenderTexture.ctor4", w, h);
            w = s.width;
            h = s.height;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] RenderTexture.ctor4 fault; stock size retained");
        }
        rtCtor4Original(self, w, h, depth, format, method);
    }
    static void (*rtCtor5Original)(void*, int, int, int, int, int, void*) = nullptr;
    static void RtCtor5(void* self, int w, int h, int depth, int format, int aa, void* method) {
        __try {
            Logic::Size s = CaptureSize("RenderTexture.ctor5", w, h);
            w = s.width;
            h = s.height;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] RenderTexture.ctor5 fault; stock size retained");
        }
        rtCtor5Original(self, w, h, depth, format, aa, method);
    }

    // ---- RenderTexture.GetTemporary (static) ----
    static void* (*rtTemp3Original)(int, int, int, void*) = nullptr;
    static void* RtTemp3(int w, int h, int depth, void* method) {
        __try {
            Logic::Size s = CaptureSize("RenderTexture.GetTemporary3", w, h);
            w = s.width;
            h = s.height;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] GetTemporary3 fault; stock size retained");
        }
        return rtTemp3Original(w, h, depth, method);
    }
    static void* (*rtTemp4Original)(int, int, int, int, void*) = nullptr;
    static void* RtTemp4(int w, int h, int depth, int format, void* method) {
        __try {
            Logic::Size s = CaptureSize("RenderTexture.GetTemporary4", w, h);
            w = s.width;
            h = s.height;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] GetTemporary4 fault; stock size retained");
        }
        return rtTemp4Original(w, h, depth, format, method);
    }
    static void* (*rtTemp5Original)(int, int, int, int, int, void*) = nullptr;
    static void* RtTemp5(int w, int h, int depth, int format, int readWrite, void* method) {
        __try {
            Logic::Size s = CaptureSize("RenderTexture.GetTemporary5", w, h);
            w = s.width;
            h = s.height;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] GetTemporary5 fault; stock size retained");
        }
        return rtTemp5Original(w, h, depth, format, readWrite, method);
    }
    static void* (*rtTemp6Original)(int, int, int, int, int, int, void*) = nullptr;
    static void* RtTemp6(int w, int h, int depth, int format, int readWrite, int aa, void* method) {
        __try {
            Logic::Size s = CaptureSize("RenderTexture.GetTemporary6", w, h);
            w = s.width;
            h = s.height;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] GetTemporary6 fault; stock size retained");
        }
        return rtTemp6Original(w, h, depth, format, readWrite, aa, method);
    }

    // ---- Texture2D.ReadPixels ----
    // Rect is a 16-byte struct, passed by hidden reference on Windows x64.
    struct Rect {
        float x, y, width, height;
    };
    static_assert(sizeof(Rect) == 16, "Unity Rect ABI");
    static LONG readLogCount = 0;
    static void PrepareReadPixels(void* tex, Rect* rect, int* destX, int* destY) {
        if (!tex || !rect || observeOnly) {
            return;
        }
        void* active = mRtActive ? Call(mRtActive, nullptr, {}) : nullptr;
        if (!active) {
            return; // backbuffer read: never invent pixels beyond the screen
        }
        const int activeW = TexDim(mTexWidth, active);
        const int activeH = TexDim(mTexHeight, active);
        const int texW = TexDim(mTexWidth, tex);
        const int texH = TexDim(mTexHeight, tex);
        const bool stockRect =
            Logic::PhotoShaped(static_cast<int>(rect->width + 0.5f), static_cast<int>(rect->height + 0.5f));
        if (activeW < 3072 || !stockRect || texW >= activeW) {
            return;
        }
        // The active surface is our upscaled 4K target and the caller still
        // describes the stock frame: grow the destination to the full
        // frame and read all of it, same framing the stock read intended.
        int32_t newW = activeW, newH = activeH;
        bool ok = false;
        if (mTexResize) {
            Call(mTexResize, tex, {&newW, &newH}, &ok);
        }
        const LONG n = InterlockedIncrement(&readLogCount);
        if (n <= 20 || n % 100 == 0) {
            Log("[Camera4K] ReadPixels active=%dx%d dest=%dx%d rect=%.0fx%.0f resizeOk=%d count=%ld",
                activeW, activeH, texW, texH, rect->width, rect->height, ok, n);
        }
        if (!ok) {
            return; // destination could not grow; stock read, no crop games
        }
        rect->x = 0;
        rect->y = 0;
        rect->width = static_cast<float>(activeW);
        rect->height = static_cast<float>(activeH);
        *destX = 0;
        *destY = 0;
    }
    static void (*readPixels3Original)(void*, Rect*, int, int, void*) = nullptr;
    static void ReadPixels3(void* self, Rect* rect, int destX, int destY, void* method) {
        Rect copy = rect ? *rect : Rect{};
        __try {
            PrepareReadPixels(self, &copy, &destX, &destY);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] ReadPixels3 fault; stock read retained");
            copy = rect ? *rect : Rect{};
        }
        readPixels3Original(self, &copy, destX, destY, method);
    }
    static void (*readPixels4Original)(void*, Rect*, int, int, bool, void*) = nullptr;
    static void ReadPixels4(void* self, Rect* rect, int destX, int destY, bool mipmaps, void* method) {
        Rect copy = rect ? *rect : Rect{};
        __try {
            PrepareReadPixels(self, &copy, &destX, &destY);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] ReadPixels4 fault; stock read retained");
            copy = rect ? *rect : Rect{};
        }
        readPixels4Original(self, &copy, destX, destY, mipmaps, method);
    }

    // ---- ImageConversion encode (static): proof line + JPEG quality ----
    static size_t ByteArrayLen(void* array) {
        if (!array) {
            return 0;
        }
        const uint64_t length =
            *reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(array) + RR::Offsets::ByteArray::Length);
        return length <= 64ull * 1024 * 1024 ? static_cast<size_t>(length) : 0;
    }
    static void* (*encodeJpgOriginal)(void*, int, void*) = nullptr;
    static void* EncodeJpg(void* tex, int quality, void* method) {
        int w = 0, h = 0, applied = quality;
        __try {
            w = TexDim(mTexWidth, tex);
            h = TexDim(mTexHeight, tex);
            if (!observeOnly && w >= 960 && applied < Logic::kPhotoJpegQuality) {
                applied = Logic::kPhotoJpegQuality;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] EncodeToJPG probe fault; stock quality retained");
            applied = quality;
        }
        void* result = encodeJpgOriginal(tex, applied, method);
        __try {
            Log("[Camera4K] EncodeToJPG tex=%dx%d quality=%d->%d bytes=%zu observe=%d", w, h, quality,
                applied, ByteArrayLen(result), observeOnly);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return result;
    }
    static void* (*encodePngOriginal)(void*, void*) = nullptr;
    static void* EncodePng(void* tex, void* method) {
        int w = 0, h = 0;
        __try {
            w = TexDim(mTexWidth, tex);
            h = TexDim(mTexHeight, tex);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        void* result = encodePngOriginal(tex, method);
        __try {
            // PNG at 4K can exceed the 16 MiB upload cap; this line is how
            // we learn whether the stock photo path encodes PNG or JPEG.
            Log("[Camera4K] EncodeToPNG tex=%dx%d bytes=%zu observe=%d", w, h, ByteArrayLen(result),
                observeOnly);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return result;
    }

    // ---- ScreenCapture (static) ----
    static int ScreenWidth() {
        bool ok = false;
        void* boxed = mScreenWidth ? Call(mScreenWidth, nullptr, {}, &ok) : nullptr;
        return ok ? Unbox<int32_t>(boxed, 0) : 0;
    }
    static void* (*captureAsTexture0Original)(void*) = nullptr;
    static void* (*captureAsTexture1Original)(int, void*) = nullptr;
    static void* CaptureAsTexture1(int superSize, void* method) {
        int applied = superSize;
        __try {
            if (!observeOnly) {
                applied = Logic::SuperSizeFor(ScreenWidth(), superSize);
            }
            Log("[Camera4K] CaptureScreenshotAsTexture superSize=%d->%d screen=%d observe=%d", superSize,
                applied, ScreenWidth(), observeOnly);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            applied = superSize;
        }
        return captureAsTexture1Original(applied, method);
    }
    static void* CaptureAsTexture0(void* method) {
        __try {
            const int factor = observeOnly ? 1 : Logic::SuperSizeFor(ScreenWidth(), 1);
            if (factor > 1 && mCaptureAsTexture1) {
                int32_t arg = factor;
                bool ok = false;
                void* result = Call(mCaptureAsTexture1, nullptr, {&arg}, &ok);
                Log("[Camera4K] CaptureScreenshotAsTexture() superSize=1->%d ok=%d", factor, ok);
                if (ok && result) {
                    return result;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] CaptureScreenshotAsTexture() fault; stock capture retained");
        }
        return captureAsTexture0Original(method);
    }
    static void (*captureFile1Original)(void*, void*) = nullptr;
    static void (*captureFile2Original)(void*, int, void*) = nullptr;
    static void CaptureFile2(void* filename, int superSize, void* method) {
        int applied = superSize;
        __try {
            if (!observeOnly) {
                applied = Logic::SuperSizeFor(ScreenWidth(), superSize);
            }
            Log("[Camera4K] CaptureScreenshot superSize=%d->%d screen=%d observe=%d", superSize, applied,
                ScreenWidth(), observeOnly);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            applied = superSize;
        }
        captureFile2Original(filename, applied, method);
    }
    static void CaptureFile1(void* filename, void* method) {
        __try {
            const int factor = observeOnly ? 1 : Logic::SuperSizeFor(ScreenWidth(), 1);
            if (factor > 1 && mCaptureFile2) {
                int32_t arg = factor;
                bool ok = false;
                Call(mCaptureFile2, nullptr, {filename, &arg}, &ok);
                Log("[Camera4K] CaptureScreenshot() superSize=1->%d ok=%d", factor, ok);
                if (ok) {
                    return;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] CaptureScreenshot() fault; stock capture retained");
        }
        captureFile1Original(filename, method);
    }

    // Full-view sharecamera fetches ask for an explicit large size; tiles
    // ask bare/small and stay byte-identical for Watch speed. Called from
    // Patches::Send on the already-parsed URL string.
    static bool RewritePhotoUrl(std::string& url) {
        if (observeOnly) {
            return false;
        }
        __try {
            if (Logic::RewritePhotoUrl(url)) {
                static LONG logged = 0;
                if (InterlockedIncrement(&logged) <= 5) {
                    Log("[Camera4K] sharecamera full-view fetch rewritten to width=%d",
                        Logic::kTargetWidth);
                }
                return true;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return false;
    }

    static void Start() {
        if (UiRuntime::Disabled(L"FLUXREC_DISABLE_CAMERA4K")) {
            Log("[Camera4K] disabled by FLUXREC_DISABLE_CAMERA4K");
            return;
        }
        if (!apiReady || InterlockedCompareExchange(&started, 1, 0) != 0) {
            return;
        }
        __try {
            observeOnly = UiRuntime::Disabled(L"FLUXREC_CAMERA_4K_OBSERVE");
            if (codeSlot != 11) {
                Log("[Camera4K] code slot=%d, measured slot 11 required; camera hooks off", codeSlot);
                return;
            }
            void* core = Image("UnityEngine.CoreModule");
            void* rt = core ? classFromName(core, "UnityEngine", "RenderTexture") : nullptr;
            void* tex2d = core ? classFromName(core, "UnityEngine", "Texture2D") : nullptr;
            void* texture = core ? classFromName(core, "UnityEngine", "Texture") : nullptr;
            void* info = core ? classFromName(core, "UnityEngine", "SystemInfo") : nullptr;
            void* screen = core ? classFromName(core, "UnityEngine", "Screen") : nullptr;
            mTexWidth = Method(texture, "get_width", 0);
            mTexHeight = Method(texture, "get_height", 0);
            mRtActive = Method(rt, "get_active", 0);
            mTexResize = Method(tex2d, "Resize", 2);
            if (!mTexResize) {
                mTexResize = Method(tex2d, "Reinitialize", 2);
            }
            mScreenWidth = Method(screen, "get_width", 0);
            void* mMaxTex = Method(info, "get_maxTextureSize", 0);
            if (mMaxTex) {
                bool ok = false;
                void* boxed = Call(mMaxTex, nullptr, {}, &ok);
                maxTextureSize = ok ? Unbox<int32_t>(boxed, 0) : 0;
            }
            void* imgConvImage = Image("UnityEngine.ImageConversionModule");
            void* imgConv =
                imgConvImage ? classFromName(imgConvImage, "UnityEngine", "ImageConversion") : nullptr;
            void* captureImage = Image("UnityEngine.ScreenCaptureModule");
            void* capture =
                captureImage ? classFromName(captureImage, "UnityEngine", "ScreenCapture") : nullptr;
            if (!capture && core) {
                capture = classFromName(core, "UnityEngine", "ScreenCapture");
            }
            mCaptureAsTexture1 = Method(capture, "CaptureScreenshotAsTexture", 1);
            mCaptureFile2 = Method(capture, "CaptureScreenshot", 2);

            int hooked = 0, wanted = 0;
            auto hook = [&](void* method, void* callback, void** original, const char* name) {
                ++wanted;
                if (HookMethod(method, callback, original, name)) {
                    ++hooked;
                }
            };
            hook(Method(rt, ".ctor", 3), reinterpret_cast<void*>(&RtCtor3),
                 reinterpret_cast<void**>(&rtCtor3Original), "RenderTexture.ctor3");
            hook(Method(rt, ".ctor", 4), reinterpret_cast<void*>(&RtCtor4),
                 reinterpret_cast<void**>(&rtCtor4Original), "RenderTexture.ctor4");
            hook(Method(rt, ".ctor", 5), reinterpret_cast<void*>(&RtCtor5),
                 reinterpret_cast<void**>(&rtCtor5Original), "RenderTexture.ctor5");
            hook(Method(rt, "GetTemporary", 3), reinterpret_cast<void*>(&RtTemp3),
                 reinterpret_cast<void**>(&rtTemp3Original), "RenderTexture.GetTemporary3");
            hook(Method(rt, "GetTemporary", 4), reinterpret_cast<void*>(&RtTemp4),
                 reinterpret_cast<void**>(&rtTemp4Original), "RenderTexture.GetTemporary4");
            hook(Method(rt, "GetTemporary", 5), reinterpret_cast<void*>(&RtTemp5),
                 reinterpret_cast<void**>(&rtTemp5Original), "RenderTexture.GetTemporary5");
            hook(Method(rt, "GetTemporary", 6), reinterpret_cast<void*>(&RtTemp6),
                 reinterpret_cast<void**>(&rtTemp6Original), "RenderTexture.GetTemporary6");
            hook(Method(tex2d, "ReadPixels", 3), reinterpret_cast<void*>(&ReadPixels3),
                 reinterpret_cast<void**>(&readPixels3Original), "Texture2D.ReadPixels3");
            hook(Method(tex2d, "ReadPixels", 4), reinterpret_cast<void*>(&ReadPixels4),
                 reinterpret_cast<void**>(&readPixels4Original), "Texture2D.ReadPixels4");
            hook(Method(imgConv, "EncodeToJPG", 2), reinterpret_cast<void*>(&EncodeJpg),
                 reinterpret_cast<void**>(&encodeJpgOriginal), "ImageConversion.EncodeToJPG");
            hook(Method(imgConv, "EncodeToPNG", 1), reinterpret_cast<void*>(&EncodePng),
                 reinterpret_cast<void**>(&encodePngOriginal), "ImageConversion.EncodeToPNG");
            hook(Method(capture, "CaptureScreenshotAsTexture", 0),
                 reinterpret_cast<void*>(&CaptureAsTexture0),
                 reinterpret_cast<void**>(&captureAsTexture0Original), "ScreenCapture.AsTexture0");
            hook(mCaptureAsTexture1, reinterpret_cast<void*>(&CaptureAsTexture1),
                 reinterpret_cast<void**>(&captureAsTexture1Original), "ScreenCapture.AsTexture1");
            hook(Method(capture, "CaptureScreenshot", 1), reinterpret_cast<void*>(&CaptureFile1),
                 reinterpret_cast<void**>(&captureFile1Original), "ScreenCapture.File1");
            hook(mCaptureFile2, reinterpret_cast<void*>(&CaptureFile2),
                 reinterpret_cast<void**>(&captureFile2Original), "ScreenCapture.File2");
            Log("[Camera4K] ready hooked=%d/%d observe=%d maxTextureSize=%d target=%dx%d quality=%d",
                hooked, wanted, observeOnly, maxTextureSize, Logic::kTargetWidth, Logic::kTargetHeight,
                Logic::kPhotoJpegQuality);
            if (maxTextureSize > 0 && maxTextureSize < Logic::kTargetWidth) {
                Log("[Camera4K] device caps textures at %d; capture will be %d wide, not 3840",
                    maxTextureSize, maxTextureSize);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Camera4K] startup fault; camera hooks off, stock capture retained");
        }
    }
}
