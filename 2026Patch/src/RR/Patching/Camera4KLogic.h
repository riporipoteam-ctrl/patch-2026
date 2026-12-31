// Pure size/URL decisions for the 4K share-camera capture (Camera4K.inc).
// No Windows/IL2CPP dependencies so the logic harness can compile and test
// this header directly on any host. Keep every threshold here, not in the
// hook bodies, so the harness tests the exact shipped decisions.
#pragma once

#include <cstdint>
#include <string>

// Included inside namespace RR::Patches by Camera4K.inc, and at global
// scope by the host harness; keep the namespace relative.
namespace Camera4KLogic {

    // Owner target: true 3840x2160 capture, not an upscale of a small photo.
    static constexpr int kTargetWidth = 3840;
    static constexpr int kTargetHeight = 2160;
    // JPEG quality for a full-size photo encode. Stock client quality is
    // unknown until the [Camera4K] encode log lands on a real PC; 95 keeps
    // a 4K photo around 2-5 MB, well under the server's 16 MiB upload cap.
    static constexpr int kPhotoJpegQuality = 95;

    // A render target / texture is treated as the share-camera photo surface
    // only when it is photo-shaped: 16:9-ish, at least 960 wide (below that
    // it is a thumbnail/preview), and no larger than 1600x900. The owner
    // reports ~730p captures, so the stock surface sits inside this window;
    // a 1920x1080 target is deliberately excluded because mirrors, video
    // and screen-share surfaces also use it and upscaling those to 4K would
    // tax every frame they render. If the encode log proves the stock
    // capture is larger, widen this window from that evidence.
    inline bool PhotoShaped(int width, int height) {
        if (width < 960 || width > 1600 || height < 500 || height > 900) {
            return false;
        }
        const double aspect = static_cast<double>(width) / static_cast<double>(height);
        return aspect >= 1.55 && aspect <= 1.85;
    }

    struct Size {
        int width;
        int height;
    };

    // Scale a photo-shaped surface to the 4K target preserving aspect,
    // capped by the device's max texture size (honest cap: if the GPU
    // reports less than 3840, the capture is that size, never a fake 4K).
    // Returns the input unchanged when it is not photo-shaped or already
    // at/above target.
    inline Size UpscaledSize(int width, int height, int maxTextureSize) {
        if (!PhotoShaped(width, height)) {
            return {width, height};
        }
        int capW = kTargetWidth;
        int capH = kTargetHeight;
        if (maxTextureSize > 0 && maxTextureSize < capW) {
            capW = maxTextureSize;
        }
        if (maxTextureSize > 0 && maxTextureSize < capH) {
            capH = maxTextureSize;
        }
        double scale = static_cast<double>(capW) / static_cast<double>(width);
        const double scaleH = static_cast<double>(capH) / static_cast<double>(height);
        if (scaleH < scale) {
            scale = scaleH;
        }
        if (scale <= 1.0) {
            return {width, height};
        }
        int outW = static_cast<int>(width * scale + 0.5);
        int outH = static_cast<int>(height * scale + 0.5);
        outW &= ~1; // even dimensions for the encoder/upload path
        outH &= ~1;
        if (outW > capW) {
            outW = capW & ~1;
        }
        if (outH > capH) {
            outH = capH & ~1;
        }
        return {outW, outH};
    }

    // ScreenCapture superSize factor needed for a >=3840-wide screenshot
    // from a screen of the given width. 1 means leave the call untouched.
    inline int SuperSizeFor(int screenWidth, int requested) {
        if (screenWidth <= 0 || screenWidth >= kTargetWidth) {
            return requested < 1 ? 1 : requested;
        }
        int needed = (kTargetWidth + screenWidth - 1) / screenWidth;
        if (needed > 4) {
            needed = 4;
        }
        return requested > needed ? requested : needed;
    }

    // In-game full-photo views fetch the img worker with an explicit large
    // width/height; tiles fetch bare or small and must stay small for Watch
    // speed. Rewrite only a sharecamera GET that already asks for >=720 so
    // the full view receives the stored 4K original (the img worker serves
    // the original untouched when the requested width covers it), while
    // tile traffic is byte-identical. Returns true when rewritten.
    inline bool RewritePhotoUrl(std::string& url) {
        if (url.find("/sharecamera/") == std::string::npos) {
            return false;
        }
        const size_t query = url.find('?');
        if (query == std::string::npos) {
            return false;
        }
        auto paramValue = [&](const char* name, size_t& valuePos, size_t& valueLen) -> int {
            const std::string needle = std::string(name) + "=";
            size_t pos = query + 1;
            while (pos < url.size()) {
                size_t end = url.find('&', pos);
                if (end == std::string::npos) {
                    end = url.size();
                }
                if (url.compare(pos, needle.size(), needle) == 0) {
                    valuePos = pos + needle.size();
                    valueLen = end - valuePos;
                    int value = 0;
                    bool any = false;
                    for (size_t i = valuePos; i < end && url[i] >= '0' && url[i] <= '9'; ++i) {
                        value = value * 10 + (url[i] - '0');
                        any = true;
                    }
                    return any ? value : -1;
                }
                pos = end + 1;
            }
            return -1;
        };
        size_t widthPos = 0, widthLen = 0, heightPos = 0, heightLen = 0;
        const int width = paramValue("width", widthPos, widthLen);
        const int height = paramValue("height", heightPos, heightLen);
        if (width < 720 && height < 720) {
            return false;
        }
        // Drop height first (later position handling stays valid), then set
        // width=3840. Forcing both dimensions would distort a non-16:9
        // original; width alone preserves aspect on the img worker.
        if (height >= 0) {
            size_t start = heightPos - 7; // "height="
            size_t end = heightPos + heightLen;
            if (start > query + 1 && url[start - 1] == '&') {
                start -= 1;
            } else if (end < url.size() && url[end] == '&') {
                end += 1;
            }
            url.erase(start, end - start);
            // Positions after the erased span shift; re-locate width.
            widthPos = 0;
            widthLen = 0;
            paramValue("width", widthPos, widthLen);
        }
        if (width >= 0 && widthLen > 0) {
            url.replace(widthPos, widthLen, std::to_string(kTargetWidth));
        } else {
            url += (url.back() == '?' || url.back() == '&') ? "" : "&";
            url += "width=" + std::to_string(kTargetWidth);
        }
        return true;
    }

} // namespace Camera4KLogic
