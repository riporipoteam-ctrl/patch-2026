// Flux Rec themes for the 2026 client (included inside namespace RR::Patches,
// after Gate/Api/classMethods/methodName/objectClass/stringNew are defined).
//
// Native port of the plugin-era FluxThemes/FluxUi design:
//  - Settings > Visuals gets a "Themes" card right under Graphics Quality, cloned
//    from the game's own Graphics Quality card (same look, same radio buttons).
//  - Recolouring is EVENT-DRIVEN, never a per-frame scan: Graphic.OnEnable and
//    TextMeshProUGUI.OnEnable remap the serialized colour as each graphic appears,
//    Graphic.set_color remaps the game's own accent writes, and one
//    FindObjectsOfType pass runs only when the player picks a theme.
//  - Everything is resolved BY NAME through the il2cpp API in UnityPlayer's table
//    (slot map read from the live, decrypted UnityPlayer of 20260323.14), so no
//    hand-found UI RVAs are needed.
//  - The pick is stored in %LOCALAPPDATA%\FluxRec\theme.txt.

namespace Themes {
    // ---- il2cpp API (UnityPlayer ApiTable slots, verified on 20260323.14) ----
    static void* (*domainGet)() = nullptr;                                    // 19
    static void* (*assemblyOpen)(void*, const char*) = nullptr;               // 142
    static void* (*assemblyImage)(void*) = nullptr;                           // 15
    static void* (*classFromName)(void*, const char*, const char*) = nullptr; // 104
    static void* (*fieldFromName)(void*, const char*) = nullptr;              // 86
    static void* (*runtimeInvoke)(void*, void*, void**, void**) = nullptr;    // 125
    static void* (*classType)(void*) = nullptr;                               // 89
    static void* (*typeObject)(void*) = nullptr;                              // 116
    static bool (*methodIsGeneric)(void*) = nullptr;
    static uint32_t (*methodParamCount)(void*) = nullptr;

    static bool apiReady = false;
    static volatile LONG started = 0;
    static bool active = false;

    struct Color {
        float r, g, b, a;
    };

    // classes
    static void *cObject, *cComponent, *cGameObject, *cTransform, *cGraphic, *cImage, *cRawImage, *cTmpText,
        *cTmpUgui, *cButton, *cSelectable, *cCanvasRegistry, *cRectTransform;
    // fields (offsets)
    static int32_t fCachedPtr = -1, fColor = -1, fSprite = -1, fImageType = -1, fFontColor = -1,
                   fFontColor32 = -1, fText = -1;
    // methods (MethodInfo*)
    static void *mGetGameObject, *mGetTransform, *mGetParent, *mSetParent, *mGetSibling, *mSetSibling,
        *mChildCount, *mGetChild, *mGoTransform, *mSetActive, *mSetName, *mGetName, *mClone, *mDestroy,
        *mDestroyImmediate, *mGetComponents, *mAddComponent, *mTmpSetText, *mTmpSetColor, *mSetColor,
        *mSetTransition, *mFindObjects, *mGetRect, *mRawGetTexture;
    static void *tGraphic, *tComponent, *tTmpText, *tButton;

    // hooks
    static void (*graphicOnEnableOriginal)(void*, void*) = nullptr;
    static void (*tmpOnEnableOriginal)(void*, void*) = nullptr;
    static void (*setColorOriginal)(void*, Color, void*) = nullptr;
    static void (*buttonPressOriginal)(void*, void*) = nullptr;
    static void (*performUpdateOriginal)(void*, void*) = nullptr;

    // THEMES_V9: only Light (the stock 2026 UI, untouched) and Dark (full recolour).
    static const char* const Names[] = {"Light", "Dark"};
    static constexpr int NameCount = 2;
    static int current = 0;
    static void* pendingLabel = nullptr; // a "Graphics Quality" label that just enabled
    static void* card = nullptr;         // our cloned card GameObject
    static std::vector<void*> options;   // option GameObjects
    static void* mFindAll = nullptr;
    static int pendingPick = -1;
    // Radio (Update 50) chain: Ultra's Pump calls radioBuildCard with the
    // Graphics Quality label and radioPump after Tick; Ultra::Clear calls
    // radioClearCard before UiRuntime releases roots. All stay inert
    // (false/-1/null) unless Radio::Start enables radio (default OFF), so
    // the disabled path adds no resolution, card, hook, or pump work.
    static bool radioEnabled = false;
    static int radioPendingPick = -1; // 0 = Off, 1..9 = stations 42..50
    static void (*radioPump)() = nullptr;
    static void (*radioBuildCard)(void*) = nullptr;
    static void (*radioClearCard)() = nullptr;
    static void (*radioSceneReset)() = nullptr; // v1.1.68: scene-unload state reset
    static std::map<void*, std::pair<Color, Color>> tracked; // graphic -> (original, applied)
    static bool inSetColor = false;

    // ---- helpers ----------------------------------------------------------
    template <class T> static T& At(void* obj, int32_t off) {
        return *reinterpret_cast<T*>(reinterpret_cast<uintptr_t>(obj) + off);
    }
    // Il2CppClass/FieldInfo are not laid out like stock IL2CPP in this client (MethodInfo's
    // code pointer is slot 11), so names and offsets go through the API table.
    static const char* ClassName(void* klass) {
        using Fn = const char* (*)(void*);
        static Fn f = reinterpret_cast<Fn>(Api(112));
        const char* r = (klass && f) ? f(klass) : nullptr;
        return r ? r : "";
    }
    static const char* ClassNs(void* klass) {
        using Fn = const char* (*)(void*);
        static Fn f = reinterpret_cast<Fn>(Api(113));
        const char* r = (klass && f) ? f(klass) : nullptr;
        return r ? r : "";
    }
    static bool Alive(void* obj) {
        return obj && fCachedPtr >= 0 && At<void*>(obj, fCachedPtr) != nullptr;
    }

    static void* Image(const char* assembly) {
        void* a = assemblyOpen(domainGet(), assembly);
        return a ? assemblyImage(a) : nullptr;
    }
    static int32_t FieldOffset(void* klass, const char* name) {
        void* f = klass ? fieldFromName(klass, name) : nullptr;
        using Fn = size_t (*)(void*);
        static Fn off = reinterpret_cast<Fn>(Api(63));
        return f ? (off ? int32_t(off(f)) : *reinterpret_cast<int32_t*>((uintptr_t)f + 0x18)) : -1;
    }
    // Non-generic method by name and parameter count (overload-safe for the calls used here).
    static void* Method(void* klass, const char* name, uint32_t argc) {
        if (!klass) {
            return nullptr;
        }
        void* it = nullptr;
        while (void* m = classMethods(klass, &it)) {
            if (!strcmp(methodName(m), name) && methodParamCount(m) == argc && !methodIsGeneric(m)) {
                return m;
            }
        }
        return nullptr;
    }
    static void* Call(void* method, void* obj, std::initializer_list<void*> args, bool* ok = nullptr) {
        void* params[8]{};
        size_t n = 0;
        for (void* a : args) {
            params[n++] = a;
        }
        void* exc = nullptr;
        void* result = method ? runtimeInvoke(method, obj, params, &exc) : nullptr;
        if (ok) {
            *ok = method && !exc;
        }
        if (exc) {
            LogVerbose("[Theme] managed exception in %s", methodName(method));
        }
        return result;
    }
    template <class T> static T Unbox(void* boxed, T fallback) {
        return boxed ? *reinterpret_cast<T*>((uintptr_t)boxed + 0x10) : fallback;
    }
    static void* Str(const char* s) {
        return stringNew(s);
    }
    static bool StrEq(void* s, const wchar_t* w) {
        if (!s) {
            return false;
        }
        int32_t len = At<int32_t>(s, 0x10);
        const wchar_t* chars = reinterpret_cast<const wchar_t*>((uintptr_t)s + 0x14);
        size_t wl = wcslen(w);
        if ((size_t)len < wl) {
            return false;
        }
        // trim trailing whitespace only
        int32_t end = len;
        while (end > 0 && (chars[end - 1] == L' ' || chars[end - 1] == L'\n' || chars[end - 1] == L'\r')) {
            --end;
        }
        return (size_t)end == wl && _wcsnicmp(chars, w, wl) == 0;
    }
    static bool StrStarts(void* s, const wchar_t* w) {
        if (!s) {
            return false;
        }
        int32_t len = At<int32_t>(s, 0x10);
        size_t wl = wcslen(w);
        return (size_t)len >= wl &&
               wcsncmp(reinterpret_cast<const wchar_t*>((uintptr_t)s + 0x14), w, wl) == 0;
    }
    // Case-insensitive substring test on an Il2CppString.
    static bool StrHas(void* s, const wchar_t* w) {
        if (!s) {
            return false;
        }
        int32_t len = At<int32_t>(s, 0x10);
        const wchar_t* chars = reinterpret_cast<const wchar_t*>((uintptr_t)s + 0x14);
        int32_t wl = int32_t(wcslen(w));
        for (int32_t i = 0; i + wl <= len && len < 4096; ++i) {
            if (_wcsnicmp(chars + i, w, wl) == 0) {
                return true;
            }
        }
        return false;
    }
    static bool StrSame(void* a, void* b) {
        if (!a || !b) {
            return false;
        }
        int32_t la = At<int32_t>(a, 0x10), lb = At<int32_t>(b, 0x10);
        return la == lb && la < 4096 &&
               wmemcmp(reinterpret_cast<const wchar_t*>((uintptr_t)a + 0x14),
                       reinterpret_cast<const wchar_t*>((uintptr_t)b + 0x14), size_t(la)) == 0;
    }
    static void* Transform(void* component) {
        return Call(mGetTransform, component, {});
    }
    static void* GameObjectOf(void* component) {
        return Call(mGetGameObject, component, {});
    }
    // On-screen size of a UI graphic (RectTransform.rect width/height); 0 when unknown.
    static void SizeOf(void* graphic, float& w, float& h) {
        w = h = 0;
        if (!mGetRect) {
            return;
        }
        void* t = Call(mGetTransform, graphic, {});
        if (!t || objectClass(t) != cRectTransform) {
            return;
        }
        void* boxed = Call(mGetRect, t, {});
        if (!boxed) {
            return;
        }
        w = At<float>(boxed, 0x18);
        h = At<float>(boxed, 0x1C);
    }
    static void NameAscii(void* name, char* buf, int cap) {
        buf[0] = 0;
        if (!name) {
            return;
        }
        int32_t len = (std::min)(At<int32_t>(name, 0x10), cap - 1);
        const wchar_t* w = reinterpret_cast<const wchar_t*>((uintptr_t)name + 0x14);
        for (int32_t i = 0; i < len; ++i) {
            buf[i] = w[i] < 128 ? char(w[i]) : '?';
        }
        buf[len < 0 ? 0 : len] = 0;
    }
    static void* TransformParent(void* t) {
        return Call(mGetParent, t, {});
    }
    // Components of a type under a GameObject (recursive, inactive included) as an Il2CppArray.
    static void* ComponentsIn(void* go, void* type, bool recursive = true) {
        bool asArray = true, inactive = true, reverse = false;
        return Call(mGetComponents, go, {type, &asArray, &recursive, &inactive, &reverse, nullptr});
    }
    static size_t ArrayLen(void* arr) {
        return arr ? At<size_t>(arr, 0x18) : 0;
    }
    static void* ArrayAt(void* arr, size_t i) {
        return At<void*>(arr, 0x20 + int32_t(i * 8));
    }

    static void* TmpText(void* tmp) {
        return fText >= 0 ? At<void*>(tmp, fText) : nullptr;
    }
    static void* LabelUnder(void* go, const wchar_t* text) {
        void* arr = ComponentsIn(go, tTmpText);
        for (size_t i = 0; i < ArrayLen(arr); ++i) {
            if (StrEq(TmpText(ArrayAt(arr, i)), text)) {
                return ArrayAt(arr, i);
            }
        }
        return nullptr;
    }
    static bool IsChildOf(void* t, void* ancestor) {
        for (int i = 0; t && i < 64; ++i, t = TransformParent(t)) {
            if (t == ancestor) {
                return true;
            }
        }
        return false;
    }

    // ---- colour mapping (same roles as the plugin's FluxThemes.Map) ---------
    static void ToHsv(const Color& c, float& h, float& s, float& v) {
        float mx = (std::max)({c.r, c.g, c.b}), mn = (std::min)({c.r, c.g, c.b}), d = mx - mn;
        v = mx;
        s = mx > 0 ? d / mx : 0;
        h = 0;
        if (d > 0) {
            if (mx == c.r) {
                h = fmodf((c.g - c.b) / d, 6.f);
            } else if (mx == c.g) {
                h = (c.b - c.r) / d + 2.f;
            } else {
                h = (c.r - c.g) / d + 4.f;
            }
            h /= 6.f;
            if (h < 0) {
                h += 1.f;
            }
        }
    }
    static Color FromHsv(float h, float s, float v, float a) {
        h = fmodf(h, 1.f);
        if (h < 0) {
            h += 1.f;
        }
        s = (std::max)(0.f, (std::min)(1.f, s));
        v = (std::max)(0.f, (std::min)(1.f, v));
        float c = v * s, x = c * (1 - fabsf(fmodf(h * 6.f, 2.f) - 1)), m = v - c, r = 0, g = 0, b = 0;
        int i = int(h * 6.f) % 6;
        if (i == 0) {
            r = c;
            g = x;
        } else if (i == 1) {
            r = x;
            g = c;
        } else if (i == 2) {
            g = c;
            b = x;
        } else if (i == 3) {
            g = x;
            b = c;
        } else if (i == 4) {
            r = x;
            b = c;
        } else {
            r = c;
            b = x;
        }
        return {r + m, g + m, b + m, a};
    }
    static float AccentHue() {
        return -1.f; // THEMES_V9: colour themes removed
    }
    static bool IsAccent(const Color& c) {
        float h, s, v;
        ToHsv(c, h, s, v);
        return s >= 0.35f && v >= 0.35f && (h <= 0.14f || h >= 0.95f);
    }
    // Graphic roles: how a colour is themed.
    enum Role { RPlain = 0, RIcon = 1, RPanel = 2, RText = 3 };
    // accentOnly: used for the game's own runtime colour writes, which must stay idempotent.
    static Color Map(const Color& c, int role, bool accentOnly) {
        float h, s, v;
        ToHsv(c, h, s, v);
        if (role == RIcon && s < 0.03f && v > 0.97f) {
            return c; // white-tinted full-colour icons
        }
        float hue = AccentHue();
        if (s >= 0.35f && v >= 0.35f && (h <= 0.14f || h >= 0.95f)) {
            return hue < 0 ? c : FromHsv(hue, s * 0.95f, v, c.a);
        }
        if (accentOnly) {
            return c;
        }
        if (role == RText) {
            // Text is never treated as a surface (that made white labels vanish in Dark).
            // Dark: dark/mid ink becomes near-white; light text stays as it is.
            if (current == 1) { // THEMES_V9: Dark = every label white
                return FromHsv(h, s * 0.15f, 0.96f, c.a);
            }
            return c;
        }
        // THEMES_V9: beige/peach/cream panels count as surfaces too, so Dark covers them.
        bool surface = (s < 0.3f && v > 0.72f) || (s < 0.45f && v > 0.62f), ink = v < 0.38f;
        if (current == 1) { // Dark: panels/buttons (9-slice sprites included) go dark slate
            if (surface) {
                return FromHsv(0.62f, 0.14f, role == RPanel ? 0.12f + (1 - v) * 0.9f : 0.10f + (1 - v) * 0.9f,
                               c.a);
            }
            if (ink) {
                return role == RIcon ? FromHsv(h, s * 0.3f, 0.92f - v * 0.3f, c.a)
                                     : c; // dark icons go light; dark bars stay dark
            }
            return FromHsv(h, s * 0.5f, 0.62f - (v - 0.38f) * 0.6f, c.a);
        }
        if (hue >= 0) {
            // Colour themes cover everything: surfaces become a clear light tint of the theme
            // colour (dark ink stays readable on them); greys/mid tones shift hue too.
            if (surface) {
                return FromHsv(hue, role == RPanel ? 0.30f : 0.22f,
                               (std::min)(v, role == RPanel ? 0.90f : 0.95f), c.a);
            }
            if (!ink && s < 0.35f) {
                return FromHsv(hue, (std::max)(s, 0.40f), v, c.a);
            }
            if (ink && role != RIcon) {
                return FromHsv(hue, 0.55f, (std::max)(v, 0.16f), c.a); // dark bars: deep theme colour
            }
        }
        return c;
    }
    static bool Same(const Color& a, const Color& b) {
        return fabsf(a.r - b.r) < 0.004f && fabsf(a.g - b.g) < 0.004f && fabsf(a.b - b.b) < 0.004f &&
               fabsf(a.a - b.a) < 0.004f;
    }

    // ---- persistence ---------------------------------------------------------
    static std::wstring ThemeFile() {
        wchar_t base[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
        std::wstring dir = (n && n < MAX_PATH) ? std::wstring(base) + L"\\FluxRec" : L".";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\theme.txt";
    }
    // Reads the saved theme. Logs where it looked and what it found, so a theme that
    // does not apply can be traced from the log (duo runs showed 'Default' with a seeded file).
    static void Load() {
        std::wstring path = ThemeFile();
        FILE* f = _wfsopen(path.c_str(), L"r", _SH_DENYNO);
        if (!f) {
            Log("[Theme] no theme file at %ls (errno=%d); theme stays Default", path.c_str(), errno);
            return;
        }
        char buf[64]{};
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
            buf[--n] = 0;
        }
        bool matched = false;
        for (int i = 0; i < NameCount; ++i) {
            if (!_stricmp(buf, Names[i])) {
                // Themes removed by the owner (2026-12-06): the saved pick is ignored, stock look only.
                matched = true;
            }
        }
        Log("[Theme] read '%s' from %ls -> %s", buf, path.c_str(),
            matched ? "applied" : "unknown name, theme stays Default");
    }
    static void Save() {
        FILE* f = _wfsopen(ThemeFile().c_str(), L"w", _SH_DENYNO);
        if (!f) {
            return;
        }
        fputs(Names[current], f);
        fclose(f);
    }

    // ---- recolour ---------------------------------------------------------------
    // RawImage is photos/room images/avatars, except full-screen backgrounds (the Watch's
    // tiled logo pattern), which are recognised by their GameObject name and themed as panels.
    // THEMES_V4_SAFE_UI: protect generated Flux controls, thumbnails and photos from the global sweep.
    static std::map<void*, int> rawKind; // RawImage -> 0 photo, 1 background
    static bool NameLooksLikeContent(void* name) {
        static const wchar_t* keys[] = {L"thumbnail",
                                        L"preview",
                                        L"photo",
                                        L"avatar",
                                        L"portrait",
                                        L"screenshot",
                                        L"roomimage",
                                        L"room image",
                                        /* THEMES_V8_MEDIA */ L"profileimage",
                                        L"profile image",
                                        L"iconimage",
                                        L"itemimage",
                                        L"snapshot",
                                        L"imagecontent",
                                        L"itemthumb",
                                        L"cardimage",
                                        L"item image",
                                        L"inventionimage",
                                        L"imagecontainer"};
        for (auto k : keys) {
            if (StrHas(name, k)) {
                return true;
            }
        }
        return false;
    }
    static bool IsOwnUi(void* graphic) {
        void* go = GameObjectOf(graphic);
        void* t = go ? Call(mGoTransform, go, {}) : nullptr;
        for (int depth = 0; t && depth < 12; ++depth, t = TransformParent(t)) {
            void* n = Call(mGetName, GameObjectOf(t), {});
            if (StrStarts(n, L"FluxThemesCard") || StrStarts(n, L"FluxOpt")) {
                return true;
            }
        }
        return false;
    }
    static bool NameLooksLikeBackground(void* name);

    static bool IsImageContent(void* graphic) {
        if (objectClass(graphic) != cImage) {
            return false;
        }
        void* go = GameObjectOf(graphic);
        void* name = go ? Call(mGetName, go, {}) : nullptr;
        void* par = go ? TransformParent(Call(mGoTransform, go, {})) : nullptr;
        void* pn = par ? Call(mGetName, GameObjectOf(par), {}) : nullptr;
        if (NameLooksLikeContent(name) || NameLooksLikeContent(pn)) {
            return true;
        }
        // THEMES_V6_SURFACE_GUARD: large background/fill surfaces are chrome,
        // not photos. Without this they were skipped and stayed beige/orange.
        if (NameLooksLikeBackground(name) || StrHas(name, L"fill")) {
            return false;
        }
        float w, h;
        SizeOf(graphic, w, h);
        w = fabsf(w);
        h = fabsf(h);
        int32_t type = fImageType >= 0 ? At<int32_t>(graphic, fImageType) : 0;
        // Large non-sliced near-square images are visual content, not chrome.
        return type == 0 && w >= 96.f && h >= 96.f && w / h > 0.55f && w / h < 1.82f;
    }
    static int rawLogged = 0;
    static bool NameLooksLikeBackground(void* name) {
        static const wchar_t* keys[] = {L"Background", L"background", L"BG",       L"Bg",
                                        L"Tiling",     L"Pattern",    L"Backdrop", L"Panel"};
        for (auto k : keys) {
            if (StrHas(name, k)) {
                return true;
            }
        }
        return false;
    }
    static int skipLogged = 0; // THEMES_V6_SKIP_LOG
    static void LogSkippedBig(void* graphic) {
        if (skipLogged >= 40 || current == 0) {
            return;
        }
        float w = 0, h = 0;
        SizeOf(graphic, w, h);
        if (fabsf(w) < 300.f && fabsf(h) < 300.f) {
            return;
        }
        void* go = GameObjectOf(graphic);
        void* nm = go ? Call(mGetName, go, {}) : nullptr;
        char buf[96]{};
        NameAscii(nm, buf, 96);
        ++skipLogged;
        Log("[Theme] skipped big image '%s' %.0fx%.0f", buf, fabsf(w), fabsf(h));
    }

    static bool Skip(void* graphic) {
        if (IsOwnUi(graphic)) {
            return true;
        }
        void* k = objectClass(graphic);
        if (k == cImage && IsImageContent(graphic)) {
            LogSkippedBig(graphic);
            return true;
        }
        if (k != cRawImage) {
            return false;
        }
        auto it = rawKind.find(graphic);
        if (it != rawKind.end()) {
            return it->second == 0;
        }
        if (rawKind.size() > 4000) {
            rawKind.clear();
        }
        void* go = GameObjectOf(graphic);
        void* name = go ? Call(mGetName, go, {}) : nullptr;
        int kind = NameLooksLikeBackground(name) ? 1 : 0;
        if (!kind && mRawGetTexture) {
            // Generic names ("Raw Image"): decide by the texture (tiling/pattern/bg textures).
            void* tex = Call(mRawGetTexture, graphic, {});
            void* tn = tex ? Call(mGetName, tex, {}) : nullptr;
            if (NameLooksLikeBackground(tn) || StrHas(tn, L"tile") || StrHas(tn, L"logo_pattern")) {
                kind = 1;
            }
        }
        rawKind[graphic] = kind;
        if (rawLogged < 40 && name) {
            ++rawLogged;
            char buf[128]{};
            int32_t len = (std::min)(At<int32_t>(name, 0x10), 120);
            const wchar_t* w = reinterpret_cast<const wchar_t*>((uintptr_t)name + 0x14);
            for (int32_t i = 0; i < len; ++i) {
                buf[i] = w[i] < 128 ? char(w[i]) : '?';
            }
            Log("[Theme] RawImage '%s' -> %s", buf, kind ? "background" : "photo (kept)");
        }
        return kind == 0;
    }
    // Image with a sprite: Sliced/Tiled (9-slice) = panel or button background; Simple/Filled = icon.
    static int RoleOf(void* graphic) {
        if (objectClass(graphic) == cRawImage) {
            return RPanel;
        }
        if (objectClass(graphic) != cImage || fSprite < 0 || At<void*>(graphic, fSprite) == nullptr) {
            return RPlain;
        }
        int32_t type = fImageType >= 0 ? At<int32_t>(graphic, fImageType) : 0;
        return (type == 1 || type == 2) ? RPanel : RIcon;
    }
    // Some large Watch/Home surfaces (bottom nav bar, Home panel) are orange/beige INSIDE
    // the sprite artwork. A tint multiplies, so it can only darken that art, never turn it
    // blue. For those big white-tinted Simple images we swap in one of the game's own
    // neutral 9-slice panel sprites (captured from the live UI), then the normal tint applies.
    static void* neutralPanelSprite = nullptr;
    static void* mImgSetSprite = nullptr;
    static void* mImgSetType = nullptr;
    static std::map<void*, bool> neutralizedSurfaces;
    static bool SurfaceName(void* name) {
        static const wchar_t* keys[] = {L"background",
                                        L"backdrop",
                                        L"navigation",
                                        L"navbar",
                                        L"nav bar",
                                        /* THEMES_V7_KEYS */ L"bottombar",
                                        L"bottom bar",
                                        L"bottomrow",
                                        L"bottom row",
                                        L"footer",
                                        L"header",
                                        L"panel",
                                        L"surface",
                                        L"container",
                                        L"menu",
                                        L"bar",
                                        L"imagetemplate"};
        for (auto k : keys) {
            if (StrHas(name, k)) {
                return true;
            }
        }
        return false;
    }
    static void FindNeutralPanelSprite(void* arr) {
        if (neutralPanelSprite || fSprite < 0 || fImageType < 0 || fColor < 0) {
            return;
        }
        if (!mImgSetSprite) {
            mImgSetSprite = Method(cImage, "set_sprite", 1);
        }
        if (!mImgSetType) {
            mImgSetType = Method(cImage, "set_type", 1);
        }
        for (size_t i = 0; i < ArrayLen(arr); ++i) {
            __try {
                void* g = ArrayAt(arr, i);
                if (!g || !Alive(g) || objectClass(g) != cImage) {
                    continue;
                }
                int32_t type = At<int32_t>(g, fImageType);
                Color c = At<Color>(g, fColor);
                float h, sat, v;
                ToHsv(c, h, sat, v);
                if (type == 1 && sat < 0.08f && v > 0.82f && At<void*>(g, fSprite)) {
                    float w, hh;
                    SizeOf(g, w, hh);
                    if (fabsf(w) < 120.f || fabsf(hh) < 40.f) {
                        continue; // a real panel, not a tiny chip
                    }
                    neutralPanelSprite = At<void*>(g, fSprite);
                    Log("[Theme] captured neutral panel sprite (%.0fx%.0f)", w, hh);
                    return;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }
    }
    // THEMES_V9: original sprite of each neutralised surface, so Light puts the art back.
    static std::map<void*, std::pair<void*, int32_t>> originalSprites;
    static void RestoreBakedSurface(void* g) {
        auto it = originalSprites.find(g);
        if (it == originalSprites.end()) {
            return;
        }
        if (mImgSetSprite && it->second.first) {
            Call(mImgSetSprite, g, {it->second.first});
            if (mImgSetType) {
                int32_t t = it->second.second;
                Call(mImgSetType, g, {&t});
            }
        }
        originalSprites.erase(it);
        neutralizedSurfaces.erase(g);
    }
    static void NeutralizeBakedSurface(void* g, const Color& tint) {
        if (current == 0 || !neutralPanelSprite || !mImgSetSprite) {
            return;
        }
        if (objectClass(g) != cImage || fSprite < 0 || fImageType < 0) {
            return;
        }
        if (neutralizedSurfaces.count(g)) {
            return;
        }
        void* spr = At<void*>(g, fSprite);
        if (!spr || spr == neutralPanelSprite) {
            return;
        }
        int32_t type = At<int32_t>(g, fImageType);
        if (type != 0) {
            return; // only Simple images carry baked full art
        }
        float h, sat, v;
        ToHsv(tint, h, sat, v);
        /* THEMES_V7_TINT: baked Watch chrome can be orange/peach/beige tinted, not only white */
        const bool neutralTint = sat <= 0.18f && v >= 0.72f;
        const bool orangeTint = sat >= 0.18f && v >= 0.45f && (h <= 0.16f || h >= 0.97f);
        if (!neutralTint && !orangeTint) {
            return;
        }
        float w, hh;
        SizeOf(g, w, hh);
        w = fabsf(w);
        hh = fabsf(hh);
        // 2026 Watch headers/footers can be very wide but only 40-55 px high.
        /* THEMES_V8_SHAPES */
        bool barShape = w >= 400.f && hh >= 20.f && hh <= 420.f;
        bool panelShape = w >= 320.f && hh >= 160.f;
        bool buttonShape = w >= 120.f && hh >= 22.f && hh <= 180.f;
        if (!barShape && !panelShape && !buttonShape) {
            return;
        }
        void* go = GameObjectOf(g);
        void* name = go ? Call(mGetName, go, {}) : nullptr;
        void* par = go ? TransformParent(Call(mGoTransform, go, {})) : nullptr;
        void* parentName = par ? Call(mGetName, par, {}) : nullptr;
        // Shape is authoritative for full-width bars/panels because the 2026 objects often
        // use generated names that contain none of the old nav/header keywords.
        /* THEMES_V8_FULLWIDTH */
        bool fullWidth = w >= 620.f && (barShape || panelShape);
        if (!fullWidth && !SurfaceName(name) && !SurfaceName(parentName)) {
            return;
        }
        originalSprites[g] = {spr, type};
        Call(mImgSetSprite, g, {neutralPanelSprite});
        if (mImgSetType) {
            int32_t sliced = 1;
            Call(mImgSetType, g, {&sliced});
        }
        if (neutralizedSurfaces.size() > 2000) {
            neutralizedSurfaces.clear();
            originalSprites.clear();
        }
        neutralizedSurfaces[g] = true;
        char nm[96]{};
        NameAscii(name, nm, 96);
        Log("[Theme] neutralized baked surface '%s' %.0fx%.0f", nm, w, hh);
    }
    // Only TextMeshProUGUI is text; other TMPro graphics (TMP_SubMeshUI) are not TMP_Text
    // and must never get TMP_Text calls or m_fontColor reads (suspected pick crash).
    static bool IsTmpNs(void* k) {
        return !strcmp(ClassNs(k), "TMPro");
    }
    static void Remember(void* g, const Color& orig, const Color& applied) {
        if (tracked.size() > 40000) {
            tracked.clear();
        }
        tracked[g] = {orig, applied};
    }
    static void ApplyTo(void* g, bool isTmp) {
        int32_t off = isTmp ? fFontColor : fColor;
        if (off < 0 || Skip(g)) {
            return;
        }
        Color now = At<Color>(g, off), orig = now;
        auto it = tracked.find(g);
        // THEMES_V7_ORIGINAL: on a live switch `now` is the previous theme's colour;
        // neutralise and remap from the stored original, not the already themed colour.
        if (it != tracked.end() && Same(now, it->second.second)) {
            orig = it->second.first;
        }
        if (!isTmp) {
            if (current == 0) {
                RestoreBakedSurface(g);
            } else {
                NeutralizeBakedSurface(g, orig);
            }
        }
        int role = isTmp ? RText : RoleOf(g);
        Color mapped = current == 0 ? orig : Map(orig, role, false);
        if (current != 0 && !isTmp && Same(mapped, orig)) {
            float h, sat, v;
            ToHsv(orig, h, sat, v);
            if (sat < 0.06f && v > 0.93f) {
                float w, hh;
                SizeOf(g, w, hh);
                if (w >= 700.f || (w >= 300.f && hh >= 300.f) || (w >= 500.f && hh >= 60.f)) {
                    float hue = AccentHue();
                    if (current == 1) {
                        mapped = FromHsv(0.62f, 0.18f, 0.16f, orig.a); // Dark: slate
                    } else if (hue >= 0) {
                        mapped = FromHsv(hue, 0.42f, 1.0f, orig.a); // colour themes
                    }
                }
            }
        }
        if (current == 0 && it == tracked.end()) {
            return;
        }
        if (!Same(mapped, now)) {
            inSetColor = true;
            Call(isTmp ? mTmpSetColor : mSetColor, g, {&mapped});
            inSetColor = false;
        }
        if (current == 0) {
            tracked.erase(g);
        } else {
            Remember(g, orig, mapped);
        }
    }
    // One graphic, fault-isolated: a destroyed or odd object skips itself instead of
    // taking the whole pick (and the game) down.
    static bool SafeApply(void* g) {
        __try {
            if (!Alive(g)) {
                return true;
            }
            void* k = objectClass(g);
            if (IsTmpNs(k)) {
                if (k != cTmpUgui) {
                    return true; // TMP_SubMeshUI etc.
                }
                ApplyTo(g, true);
            } else {
                ApplyTo(g, false);
            }
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }
    static void RecolorAll() {
        bool inactive = true; // the whole loaded UI, including closed Watch pages
        void* arr = Call(mFindObjects, nullptr, {tGraphic, &inactive});
        size_t n = ArrayLen(arr), faults = 0;
        FindNeutralPanelSprite(arr);
        for (size_t i = 0; i < n; ++i) {
            void* g = ArrayAt(arr, i);
            if (g && !SafeApply(g)) {
                if (++faults <= 3) {
                    Log("[Theme] graphic %zu faulted; skipped", i);
                }
            }
        }
        // Diagnostics: the big graphics (backgrounds/bars) with their colours, so a theme that
        // misses one can be fixed from the log.
        static int diagRuns = 0;
        if (diagRuns++ < 2) {
            int logged = 0;
            for (size_t i = 0; i < n && logged < 60; ++i) {
                __try {
                    void* g = ArrayAt(arr, i);
                    if (!g || !Alive(g) || IsTmpNs(objectClass(g))) {
                        continue;
                    }
                    float w, hh;
                    SizeOf(g, w, hh);
                    if (w < 500.f && !(w >= 250.f && hh >= 250.f)) {
                        continue;
                    }
                    void* go = GameObjectOf(g);
                    void* par = go ? TransformParent(Call(mGoTransform, go, {})) : nullptr;
                    char nm[64], pn[64];
                    NameAscii(go ? Call(mGetName, go, {}) : nullptr, nm, 64);
                    NameAscii(par ? Call(mGetName, par, {}) : nullptr, pn, 64);
                    Color c = At<Color>(g, fColor);
                    const char* cls = objectClass(g) == cImage      ? "Image"
                                      : objectClass(g) == cRawImage ? "RawImage"
                                                                    : "Graphic";
                    Log("[Theme] big %s '%s' (in '%s') %.0fx%.0f role=%d col=%.2f,%.2f,%.2f,%.2f", cls, nm,
                        pn, w, hh, RoleOf(g), c.r, c.g, c.b, c.a);
                    ++logged;
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                }
            }
        }
        Log("[Theme] recoloured %zu graphics for '%s' (%zu faults)", n, Names[current], faults);
    }

    // ---- the Settings card ---------------------------------------------------------
    static void SetText(void* tmp, const char* text) {
        if (tmp) {
            Call(mTmpSetText, tmp, {Str(text)});
        }
    }
    static void SetName(void* obj, const char* name) {
        Call(mSetName, obj, {Str(name)});
    }
    static void* Clone(void* obj) {
        return Call(mClone, nullptr, {obj});
    }
    static std::vector<void*> themeLabels;
    static std::vector<Color> themeLabelBase;
    static bool loggedOption = false;
    // Selection = the option's own indicator child (named like Selected/Check/Dot/Mark/Indicator)
    // shown only on the current option, plus an accent label. Backgrounds are never painted
    // (painting the first graphic gave solid ugly buttons).
    static bool IsIndicator(void* name) {
        return StrHas(name, L"select") || StrHas(name, L"check") || StrHas(name, L"indicator") ||
               StrHas(name, L"dot") || StrHas(name, L"mark") || StrHas(name, L"radio") ||
               StrHas(name, L"active");
    }
    static void RefreshSelectionUnsafe();
    static void RefreshSelectionUnsafe() {
        Color on = current == 0 ? Color{0.91f, 0.36f, 0.18f, 1} : Map({0.91f, 0.36f, 0.18f, 1}, RPlain, true);
        for (size_t i = 0; i < options.size(); ++i) {
            void* opt = options[i];
            if (!Alive(opt)) {
                continue;
            }
            bool sel = (int)i == current;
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
                void* name = Call(mGetName, go, {});
                if (!loggedOption && i == 0) {
                    char buf[96]{};
                    int32_t len = name ? (std::min)(At<int32_t>(name, 0x10), 90) : 0;
                    for (int32_t k = 0; k < len; ++k) {
                        buf[k] = char(reinterpret_cast<const wchar_t*>((uintptr_t)name + 0x14)[k]);
                    }
                    Log("[Theme] option child '%s' (%s)", buf, ClassName(objectClass(g)));
                }
                if (IsIndicator(name)) {
                    Call(mSetActive, go, {&sel});
                }
            }
            if (i < themeLabels.size() && Alive(themeLabels[i])) {
                Color base = i < themeLabelBase.size() ? themeLabelBase[i] : Color{1, 1, 1, 1};
                Color c = sel ? on : (current == 0 ? base : Map(base, RText, false));
                inSetColor = true;
                Call(mTmpSetColor, themeLabels[i], {&c});
                inSetColor = false;
                tracked.erase(themeLabels[i]);
            }
        }
        loggedOption = true;
    }

    static void RefreshSelection() {
        __try {
            RefreshSelectionUnsafe();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Theme] selection refresh faulted");
        }
    }

    // Removes the game's own behaviours from the clone so its radio buttons can't
    // change graphics quality; Unity UI/layout/TMP components are kept.
    static void StripGameBehaviours(void* go) {
        void* arr = ComponentsIn(go, tComponent);
        int removed = 0;
        for (size_t i = 0; i < ArrayLen(arr); ++i) {
            void* c = ArrayAt(arr, i);
            if (!c) {
                continue;
            }
            const char* ns = ClassNs(objectClass(c));
            if (!strncmp(ns, "UnityEngine", 11) || !strcmp(ns, "TMPro")) {
                continue;
            }
            Call(mDestroyImmediate, nullptr, {c});
            ++removed;
        }
        LogVerbose("[Theme] stripped %d game behaviours from the cloned card", removed);
    }
    static void MakeClickable(void* go) {
        void* arr = ComponentsIn(go, tGraphic);
        bool yes = true;
        void* raycast = Method(cGraphic, "set_raycastTarget", 1);
        for (size_t i = 0; i < ArrayLen(arr); ++i) {
            Call(raycast, ArrayAt(arr, i), {&yes});
        }
        void* buttons = ComponentsIn(go, tButton, false);
        void* btn = ArrayLen(buttons) ? ArrayAt(buttons, 0) : Call(mAddComponent, go, {tButton});
        int32_t none = 0; // Selectable.Transition.None
        if (btn) {
            Call(mSetTransition, btn, {&none});
        }
    }
    // Smallest ancestor (<= 8 up) of a "Graphics Quality" label that also holds "High":
    // the game's own radio-option card.
    static void* SourceCard(void* gqLabel) {
        int depth = 0;
        for (void* a = TransformParent(Transform(gqLabel)); a && depth < 8; a = TransformParent(a), ++depth) {
            if (LabelUnder(GameObjectOf(a), L"High")) {
                return a;
            }
        }
        return nullptr;
    }
    // Clones the game's Graphics Quality card into `container` at `index`, titled `title`,
    // with `n` options laid out `perRow` per row. Option GameObjects are named
    // "FluxOpt<tag><i>" so Button.Press can route clicks. Returns the card GameObject.
    // THEMES_V9: hide the grey box drawn behind each option (and the title): any non-text
    // graphic at least 90x36 that is not the radio indicator becomes fully transparent but
    // stays a raycast target, so the option is still clickable.
    static void ClearBoxes(void* go, bool includeSelf) {
        void* arr = ComponentsIn(go, tGraphic);
        for (size_t j = 0; j < ArrayLen(arr); ++j) {
            void* g = ArrayAt(arr, j);
            if (!g || IsTmpNs(objectClass(g)) || fColor < 0) {
                continue;
            }
            void* gGo = GameObjectOf(g);
            if (!includeSelf && gGo == go) {
                continue;
            }
            if (IsIndicator(Call(mGetName, gGo, {}))) {
                continue;
            }
            float w, h;
            SizeOf(g, w, h);
            if (fabsf(w) < 90.f || fabsf(h) < 36.f) {
                continue;
            }
            Color c = At<Color>(g, fColor);
            c.a = 0.f;
            inSetColor = true;
            Call(mSetColor, g, {&c});
            inSetColor = false;
        }
    }
    static void ClearOptionBoxes(void* opt) {
        __try {
            ClearBoxes(opt, true);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    static void ClearTitleBox(void* titleLabel) {
        __try {
            void* tp = titleLabel ? TransformParent(Transform(titleLabel)) : nullptr;
            float tw = 0, th = 0;
            if (tp) {
                void* tpGo = GameObjectOf(tp);
                void* gs = ComponentsIn(tpGo, tGraphic, false);
                void* g0 = ArrayLen(gs) ? ArrayAt(gs, 0) : nullptr;
                if (g0) {
                    SizeOf(g0, tw, th);
                }
                if (g0 && fabsf(tw) < 420.f) {
                    ClearBoxes(tpGo, true); // grey box behind "Themes"
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    static void* CloneOptionCard(void* srcCard, void* container, int32_t index, const char* marker,
                                 const char* title, const char* const* names, int n, int perRow, char tag,
                                 std::vector<void*>& outOpts, std::vector<void*>& outLabels,
                                 void** outTitle) {
        outOpts.clear();
        outLabels.clear();
        void* cardGo = Clone(GameObjectOf(srcCard));
        if (!cardGo) {
            Log("[FluxUi] clone failed");
            return nullptr;
        }
        SetName(cardGo, marker);
        void* cardT = Call(mGoTransform, cardGo, {});
        bool keepWorld = false, on = true;
        Call(mSetParent, cardT, {container, &keepWorld});
        Call(mSetSibling, cardT, {&index});
        Call(mSetActive, cardGo, {&on});
        StripGameBehaviours(cardGo);
        void* titleLabel = LabelUnder(cardGo, L"Graphics Quality");
        SetText(titleLabel, title);
        ClearTitleBox(titleLabel);
        if (outTitle) {
            *outTitle = titleLabel;
        }
        void* low = LabelUnder(cardGo, L"Low");
        void* high = LabelUnder(cardGo, L"High");
        if (!low || !high) {
            Log("[FluxUi] option labels not found");
            return cardGo;
        }
        void *lowT = Transform(low), *highT = Transform(high), *row = nullptr, *tmpl = nullptr;
        for (void* a = TransformParent(lowT); a; a = TransformParent(a)) {
            if (IsChildOf(highT, a)) {
                row = a;
                break;
            }
        }
        for (void* a = lowT; a; a = TransformParent(a)) {
            if (TransformParent(a) == row) {
                tmpl = a;
                break;
            }
        }
        if (!row || !tmpl) {
            Log("[FluxUi] option row not found");
            return cardGo;
        }
        int32_t count = Unbox<int32_t>(Call(mChildCount, row, {}), 0);
        for (int32_t i = count - 1; i >= 0; --i) {
            void* ch = Call(mGetChild, row, {&i});
            if (ch && ch != tmpl) {
                bool off = false;
                void* chGo = GameObjectOf(ch);
                Call(mSetActive, chGo, {&off});
                Call(mDestroy, nullptr, {chGo});
            }
        }
        int rows = (n + perRow - 1) / perRow;
        std::vector<void*> rowList{row};
        void* rowParent = TransformParent(row);
        int32_t rowIndex = Unbox<int32_t>(Call(mGetSibling, row, {}), 0);
        for (int r = 1; r < rows; ++r) {
            void* extraGo = Clone(GameObjectOf(row));
            void* extra = extraGo ? Call(mGoTransform, extraGo, {}) : nullptr;
            if (!extra) {
                break;
            }
            Call(mSetParent, extra, {rowParent, &keepWorld});
            int32_t ri = rowIndex + r;
            Call(mSetSibling, extra, {&ri});
            rowList.push_back(extra);
        }
        for (int i = 0; i < n; ++i) {
            size_t r = size_t(i / perRow);
            if (r >= rowList.size()) {
                break;
            }
            void* parent = rowList[r];
            void* opt;
            if (i == 0) {
                // THEMES_V9: the kept template itself. GetChild(0) could return a sibling that
                // Destroy() had only scheduled, which left a stray "Low" option on screen.
                opt = GameObjectOf(tmpl);
            } else if (i % perRow == 0) {
                int32_t zero = 0;
                opt = GameObjectOf(Call(mGetChild, parent, {&zero}));
            } else {
                opt = Clone(GameObjectOf(tmpl));
                if (opt) {
                    Call(mSetParent, Call(mGoTransform, opt, {}), {parent, &keepWorld});
                }
            }
            if (!opt) {
                continue;
            }
            char name[32];
            sprintf_s(name, "FluxOpt%c%d", tag, i);
            SetName(opt, name);
            Call(mSetActive, opt, {&on});
            void* labels = ComponentsIn(opt, tTmpText);
            void* lbl = ArrayLen(labels) ? ArrayAt(labels, 0) : nullptr;
            for (size_t k = 0; k < ArrayLen(labels); ++k) {
                SetText(ArrayAt(labels, k), names[i]); // every label: no leftover "Low"
            }
            MakeClickable(opt);
            ClearOptionBoxes(opt);
            outOpts.push_back(opt);
            outLabels.push_back(lbl);
        }
        Log("[FluxUi] built card '%s' with %zu options", title, outOpts.size());
        return cardGo;
    }
#include "DevOnly.inc"

    static void BuildCard(void* label) {
        // Owner request 2026-12-06: no Themes card and no Flux Rec Plus card in Settings.
        if (label) {
            return;
        }
        void* srcCard = SourceCard(label);
        if (!srcCard) {
            Log("[Theme] Graphics Quality card not found");
            return;
        }
        void* container = TransformParent(srcCard);
        if (!container) {
            return;
        }
        int32_t index = Unbox<int32_t>(Call(mGetSibling, srcCard, {}), 0) + 1;
        // Eight options across two rows overflow the stock Graphics Quality card. Keep one
        // compact row; the stock horizontal layout then reserves the same height as every setting.
        card = CloneOptionCard(srcCard, container, index, "FluxThemesCard", "Themes", Names, NameCount,
                               NameCount, 'T', options, themeLabels, nullptr);
        __try {
            DevOnly::BuildPlus(srcCard, container, index + 1);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Plus] card build fault");
        }
        themeLabelBase.clear();
        for (void* l : themeLabels) {
            themeLabelBase.push_back(l && fFontColor >= 0 ? At<Color>(l, fFontColor) : Color{1, 1, 1, 1});
        }
        RefreshSelection();
    }

    // ---- hooks -------------------------------------------------------------------
    static void GraphicOnEnable(void* g, void* method) {
        __try {
            if (active && current != 0 && fColor >= 0 && !Skip(g) && !IsTmpNs(objectClass(g))) {
                Color c = At<Color>(g, fColor), m = Map(c, RoleOf(g), false);
                if (!Same(c, m)) {
                    At<Color>(g, fColor) = m;
                    Remember(g, c, m);
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        graphicOnEnableOriginal(g, method);
    }
    static void TmpOnEnable(void* t, void* method) {
        __try {
            if (active) {
                if (!card || !Alive(card)) {
                    if (StrEq(TmpText(t), L"Graphics Quality")) {
                        pendingLabel = t;
                    }
                }
                if (StrHas(TmpText(t), L"FPS")) {
                    DevOnly::OnFpsLabel(t);
                }
                if (current != 0 && fFontColor >= 0) {
                    Color c = At<Color>(t, fFontColor), m = Map(c, RText, false);
                    if (!Same(c, m)) {
                        At<Color>(t, fFontColor) = m;
                        if (fFontColor32 >= 0) {
                            auto to8 = [](float f) {
                                return uint8_t((std::max)(0.f, (std::min)(1.f, f)) * 255.f + 0.5f);
                            };
                            uint8_t* c32 = &At<uint8_t>(t, fFontColor32);
                            c32[0] = to8(m.r);
                            c32[1] = to8(m.g);
                            c32[2] = to8(m.b);
                            c32[3] = to8(m.a);
                        }
                        Remember(t, c, m);
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        tmpOnEnableOriginal(t, method);
    }
    static void SetColor(void* g, Color c, void* method) {
        // The game's own runtime colour writes (hover/selection/state): accent-only remap,
        // which is idempotent, so the game and the theme never fight.
        if (active && current != 0 && !inSetColor) {
            __try {
                // Never let hover/selection writes recolour the theme picker itself or visual content.
                if (!Skip(g) && !IsOwnUi(g) && IsAccent(c)) {
                    c = Map(c, RPlain, true);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }
        setColorOriginal(g, c, method);
    }
    static void ButtonPress(void* button, void* method) {
        __try {
            if (active) {
                void* go = GameObjectOf(button);
                void* name = go ? Call(mGetName, go, {}) : nullptr;
                if (StrStarts(name, L"FluxOpt")) {
                    int32_t len = At<int32_t>(name, 0x10);
                    const wchar_t* w = reinterpret_cast<const wchar_t*>((uintptr_t)name + 0x14);
                    if (len >= 9) {
                        wchar_t tag = w[7];
                        int idx = 0;
                        for (int32_t i = 8; i < len && w[i] >= L'0' && w[i] <= L'9'; ++i) {
                            idx = idx * 10 + (w[i] - L'0');
                        }
                        if (tag == L'T') {
                            if (idx < NameCount) {
                                pendingPick = idx;
                            }
                        } else {
                            DevOnly::Click(char(tag), idx);
                        }
                    }
                    return; // our own option: no game action attached
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        buttonPressOriginal(button, method);
    }
    // Main-thread pump (CanvasUpdateRegistry.PerformUpdate, once per rendered frame).
    // Only checks two flags; builds the card / applies a pick the frame after the event,
    // outside the activation pass where hierarchy changes are not allowed.
    static void PerformUpdate(void* instance, void* method) {
        performUpdateOriginal(instance, method);
        if (!active) {
            return;
        }
        if (pendingLabel) {
            void* label = pendingLabel;
            pendingLabel = nullptr;
            __try {
                if (Alive(label) && (!card || !Alive(card))) {
                    BuildCard(label);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                Log("[Theme] card build fault");
            }
        }
        __try {
            DevOnly::Pump();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Owner] pump fault");
        }
        if (pendingPick >= 0) {
            int pick = pendingPick;
            pendingPick = -1;
            bool fromUser = pick < 100;
            if (!fromUser) {
                pick -= 100;
            }
            __try {
                if (pick < 0 || pick >= NameCount) {
                    Log("[Theme] invalid pick %d", pick);
                    return;
                }
                current = pick;
                if (fromUser) {
                    Save();
                }
                // THEMES_V9: never touch a picker that the Settings page already destroyed.
                if (!card || !Alive(card)) {
                    card = nullptr;
                    options.clear();
                    themeLabels.clear();
                    themeLabelBase.clear();
                }
                // RecolorAll owns only its managed array for this frame and fault-isolates every item.
                // Do not mutate/destroy the picker hierarchy during the sweep.
                RecolorAll();
                Log("[Theme] recolour done");
                RefreshSelection();
                Log("[Theme] picked '%s'", Names[current]);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                Log("[Theme] pick fault");
            }
        }
    }

    // ---- setup -------------------------------------------------------------------
    static bool ResolveApi() {
        domainGet = reinterpret_cast<decltype(domainGet)>(Api(19));
        assemblyOpen = reinterpret_cast<decltype(assemblyOpen)>(Api(142));
        assemblyImage = reinterpret_cast<decltype(assemblyImage)>(Api(15));
        classFromName = reinterpret_cast<decltype(classFromName)>(Api(104));
        fieldFromName = reinterpret_cast<decltype(fieldFromName)>(Api(86));
        runtimeInvoke = reinterpret_cast<decltype(runtimeInvoke)>(Api(125));
        classType = reinterpret_cast<decltype(classType)>(Api(89));
        typeObject = reinterpret_cast<decltype(typeObject)>(Api(116));
        methodIsGeneric =
            reinterpret_cast<decltype(methodIsGeneric)>(Api(RR::Methods::Unity::ApiMethodIsGeneric));
        methodParamCount =
            reinterpret_cast<decltype(methodParamCount)>(Api(RR::Methods::Unity::ApiMethodParamCount));
        apiReady = domainGet && assemblyOpen && assemblyImage && classFromName && fieldFromName &&
                   runtimeInvoke && classType && typeObject && methodIsGeneric && methodParamCount;
        if (!apiReady) {
            Log("[Theme] il2cpp API gates unavailable; themes disabled");
        }
        return apiReady;
    }
    // MethodInfo's code-pointer slot. This client's MethodInfo is not laid out with
    // methodPointer at +0 (hooking +0 gave MH_ERROR_NOT_EXECUTABLE in duo 47433889362).
    // Pick the slot whose value is executable GameAssembly code and differs across
    // several void() methods; the invoker slot is shared by identical signatures.
    static int codeSlot = -1;
    static bool InGameCode(void* p) {
        static uintptr_t lo = 0, hi = 0;
        if (!lo) {
            auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"GameAssembly.dll"));
            if (!base) {
                return false;
            }
            auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
            auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
            lo = base;
            hi = base + nt->OptionalHeader.SizeOfImage;
        }
        auto a = reinterpret_cast<uintptr_t>(p);
        if (a < lo || a >= hi) {
            return false;
        }
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(p, &mbi, sizeof(mbi))) {
            return false;
        }
        return (mbi.Protect &
                (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
    }
    static void FindCodeSlot(void* const* mis, int n) {
        // Scan from the top: slot 11 is the verified methodPointer on 20260323.14. A low slot (3)
        // also holds distinct game-code pointers -- the invoker -- and hooking that crashed the
        // client at boot (v1.1.15: unrelated calls hit the Quit hook, Application.Quit x3).
        for (int slot = 11; slot >= 0 && codeSlot < 0; --slot) {
            bool ok = true;
            for (int i = 0; i < n && ok; ++i) {
                void* v = mis[i] ? reinterpret_cast<void* const*>(mis[i])[slot] : nullptr;
                if (!v || !InGameCode(v)) {
                    ok = false;
                }
                for (int j = 0; j < i && ok; ++j) {
                    if (reinterpret_cast<void* const*>(mis[j])[slot] == v) {
                        ok = false;
                    }
                }
            }
            if (ok) {
                codeSlot = slot;
            }
        }
        Log("[Theme] MethodInfo code slot=%d", codeSlot);
    }
    static bool HookMethod(void* methodInfo, void* callback, void** original, const char* name) {
        void* target =
            (methodInfo && codeSlot >= 0) ? reinterpret_cast<void**>(methodInfo)[codeSlot] : nullptr;
        if (!target) {
            Log("[Theme] %s not found", name);
            return false;
        }
        auto r = MH_CreateHook(target, callback, original);
        if (r == MH_OK) {
            r = MH_EnableHook(target);
        }
        if (r != MH_OK) {
            Log("[Theme] hook %s failed status=%d", name, r);
        }
        return r == MH_OK;
    }
    static void* TypeOf(void* klass) {
        return klass ? typeObject(classType(klass)) : nullptr;
    }

    // Called once from a main-thread hook after IL2CPP is initialized.
    static void Start() {
        if (!apiReady || InterlockedCompareExchange(&started, 1, 0) != 0) {
            return;
        }
        __try {
            void* core = Image("UnityEngine.CoreModule");
            void* ui = Image("UnityEngine.UI");
            void* tmp = Image("Unity.TextMeshPro");
            if (!core || !ui || !tmp) {
                Log("[Theme] images missing core=%d ui=%d tmp=%d", !!core, !!ui, !!tmp);
                return;
            }
            cObject = classFromName(core, "UnityEngine", "Object");
            cComponent = classFromName(core, "UnityEngine", "Component");
            cGameObject = classFromName(core, "UnityEngine", "GameObject");
            cTransform = classFromName(core, "UnityEngine", "Transform");
            cRectTransform = classFromName(core, "UnityEngine", "RectTransform");
            cGraphic = classFromName(ui, "UnityEngine.UI", "Graphic");
            cImage = classFromName(ui, "UnityEngine.UI", "Image");
            cRawImage = classFromName(ui, "UnityEngine.UI", "RawImage");
            cButton = classFromName(ui, "UnityEngine.UI", "Button");
            cSelectable = classFromName(ui, "UnityEngine.UI", "Selectable");
            cCanvasRegistry = classFromName(ui, "UnityEngine.UI", "CanvasUpdateRegistry");
            cTmpText = classFromName(tmp, "TMPro", "TMP_Text");
            cTmpUgui = classFromName(tmp, "TMPro", "TextMeshProUGUI");

            fCachedPtr = FieldOffset(cObject, "m_CachedPtr");
            fColor = FieldOffset(cGraphic, "m_Color");
            fSprite = FieldOffset(cImage, "m_Sprite");
            fImageType = FieldOffset(cImage, "m_Type");
            fFontColor = FieldOffset(cTmpText, "m_fontColor");
            fFontColor32 = FieldOffset(cTmpText, "m_fontColor32");
            fText = FieldOffset(cTmpText, "m_text");

            mGetGameObject = Method(cComponent, "get_gameObject", 0);
            mGetTransform = Method(cComponent, "get_transform", 0);
            mGetParent = Method(cTransform, "get_parent", 0);
            mSetParent = Method(cTransform, "SetParent", 2);
            mGetSibling = Method(cTransform, "GetSiblingIndex", 0);
            mSetSibling = Method(cTransform, "SetSiblingIndex", 1);
            mChildCount = Method(cTransform, "get_childCount", 0);
            mGetChild = Method(cTransform, "GetChild", 1);
            mGoTransform = Method(cGameObject, "get_transform", 0);
            mSetActive = Method(cGameObject, "SetActive", 1);
            mGetComponents = Method(cGameObject, "GetComponentsInternal", 6);
            mAddComponent = Method(cGameObject, "AddComponent", 1);
            mSetName = Method(cObject, "set_name", 1);
            mGetName = Method(cObject, "get_name", 0);
            mClone = Method(cObject, "Internal_CloneSingle", 1);
            mDestroy = Method(cObject, "Destroy", 1);
            mDestroyImmediate = Method(cObject, "DestroyImmediate", 1);
            mFindObjects = Method(cObject, "FindObjectsOfType", 2);
            mTmpSetText = Method(cTmpText, "set_text", 1);
            mTmpSetColor = Method(cTmpText, "set_color", 1);
            mSetColor = Method(cGraphic, "set_color", 1);
            mGetRect = Method(cRectTransform, "get_rect", 0);
            mRawGetTexture = Method(cRawImage, "get_texture", 0);
            Log("[Theme] rect=%d rawtex=%d", !!mGetRect, !!mRawGetTexture);
            mSetTransition = Method(cSelectable, "set_transition", 1);
            tGraphic = TypeOf(cGraphic);
            tComponent = TypeOf(cComponent);
            tTmpText = TypeOf(cTmpText);
            tButton = TypeOf(cButton);

            Log("[Theme] resolved fields color=%d fontColor=%d text=%d cached=%d imageType=%d", fColor,
                fFontColor, fText, fCachedPtr, fImageType);
            bool methodsOk = mGetGameObject && mGetTransform && mGetParent && mSetParent && mGetSibling &&
                             mSetSibling && mChildCount && mGetChild && mGoTransform && mSetActive &&
                             mGetComponents && mAddComponent && mSetName && mGetName && mClone && mDestroy &&
                             mDestroyImmediate && mFindObjects && mTmpSetText && mTmpSetColor && mSetColor &&
                             mSetTransition && tGraphic && tComponent && tTmpText && tButton && fColor >= 0 &&
                             fFontColor >= 0 && fText >= 0 && fCachedPtr >= 0;
            if (!methodsOk) {
                Log("[Theme] missing: go=%d tr=%d par=%d setp=%d gsib=%d ssib=%d cc=%d gc=%d gotr=%d act=%d "
                    "comps=%d add=%d "
                    "name=%d gname=%d clone=%d des=%d desi=%d find=%d tmpset=%d tmpcol=%d col=%d trans=%d",
                    !!mGetGameObject, !!mGetTransform, !!mGetParent, !!mSetParent, !!mGetSibling,
                    !!mSetSibling, !!mChildCount, !!mGetChild, !!mGoTransform, !!mSetActive, !!mGetComponents,
                    !!mAddComponent, !!mSetName, !!mGetName, !!mClone, !!mDestroy, !!mDestroyImmediate,
                    !!mFindObjects, !!mTmpSetText, !!mTmpSetColor, !!mSetColor, !!mSetTransition);
                return;
            }
            Load();
            {
                void* probe[4] = {Method(cGraphic, "OnEnable", 0), Method(cTmpUgui, "OnEnable", 0),
                                  Method(cButton, "Press", 0), Method(cCanvasRegistry, "PerformUpdate", 0)};
                FindCodeSlot(probe, 4);
            }
            bool hooks =
                HookMethod(Method(cGraphic, "OnEnable", 0), reinterpret_cast<void*>(GraphicOnEnable),
                           reinterpret_cast<void**>(&graphicOnEnableOriginal), "Graphic.OnEnable") &&
                HookMethod(Method(cTmpUgui, "OnEnable", 0), reinterpret_cast<void*>(TmpOnEnable),
                           reinterpret_cast<void**>(&tmpOnEnableOriginal), "TextMeshProUGUI.OnEnable") &&
                HookMethod(mSetColor, reinterpret_cast<void*>(SetColor),
                           reinterpret_cast<void**>(&setColorOriginal), "Graphic.set_color") &&
                HookMethod(Method(cButton, "Press", 0), reinterpret_cast<void*>(ButtonPress),
                           reinterpret_cast<void**>(&buttonPressOriginal), "Button.Press") &&
                HookMethod(
                    Method(cCanvasRegistry, "PerformUpdate", 0), reinterpret_cast<void*>(PerformUpdate),
                    reinterpret_cast<void**>(&performUpdateOriginal), "CanvasUpdateRegistry.PerformUpdate");
            active = hooks;
            Log("[Theme] %s; theme '%s'", hooks ? "ready" : "hooks failed", Names[current]);
            if (active && current != 0) {
                pendingPick = 100 + current; // one recolour pass for already-live UI
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Theme] startup fault; themes disabled");
        }
    }
}

// Quit Game fix (2026-12-10). The watch's Quit Game button leaves the client running:
// Unity's shutdown waits on async logout/teardown that never completes against our
// servers. Hook UnityEngine.Application.Quit()/Quit(int): let the game start its normal
// quit, then end the process ourselves after a short grace period if it is still alive.
namespace QuitFix {
    using namespace Themes;
    static void (*quit0Original)(void*) = nullptr;
    static void (*quit1Original)(int, void*) = nullptr;
    static volatile LONG armed = 0;
    static DWORD WINAPI Reaper(void*) {
        Sleep(4000);
        Log("[Exit] Application.Quit still running after 4 s; terminating process");
        TerminateProcess(GetCurrentProcess(), 0);
        return 0;
    }
    static void Arm(int code) {
        Log("[Exit] Application.Quit(%d) requested", code);
        if (InterlockedCompareExchange(&armed, 1, 0) == 0) {
            if (HANDLE h = CreateThread(nullptr, 0, Reaper, nullptr, 0, nullptr)) {
                CloseHandle(h);
            }
        }
    }
    static void Quit0(void* method) {
        Arm(0);
        quit0Original(method);
    }
    static void Quit1(int code, void* method) {
        Arm(code);
        quit1Original(code, method);
    }
    static volatile LONG started = 0;
    static void Start() {
        if (!apiReady || InterlockedCompareExchange(&started, 1, 0) != 0) {
            return;
        }
        __try {
            void* core = Image("UnityEngine.CoreModule");
            void* app = core ? classFromName(core, "UnityEngine", "Application") : nullptr;
            void* m0 = Method(app, "Quit", 0);
            void* m1 = Method(app, "Quit", 1);
            if (codeSlot < 0) {
                void* probe[] = {m0, m1, Method(app, "get_isPlaying", 0), Method(app, "get_platform", 0)};
                FindCodeSlot(probe, 4);
            }
            const bool a = HookMethod(m0, reinterpret_cast<void*>(Quit0),
                                      reinterpret_cast<void**>(&quit0Original), "Application.Quit()");
            const bool b = HookMethod(m1, reinterpret_cast<void*>(Quit1),
                                      reinterpret_cast<void**>(&quit1Original), "Application.Quit(int)");
            Log("[Exit] quit hooks quit0=%d quit1=%d slot=%d", a, b, codeSlot);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Exit] quit hook setup fault");
        }
    }
}

#include "UiRuntime.inc"

// 4K share-camera capture: included after UiRuntime/Ultra so it can reuse
// the Themes helpers, HookMethod/codeSlot and UiRuntime::Disabled.
// Camera4K::Start is called from Patches::Send after TextFix::Start.
#include "Camera4K.inc"

// Radio (Update 50, default OFF): included after UiRuntime/Ultra so it can
// reuse the Themes helpers, HookMethod/codeSlot, and UiRuntime rooting.
// Radio::Start is called from Patches::Send after TextFix::Start.
namespace Themes {
#include "Radio.inc"
}

// "Play Rec Room" -> "Flux Rec" on the new-account flow (and anywhere else that label shows),
// plus the owner-mandated UI removals that have no server lever on the 2026 client:
//  - hide the "Get Report Card" button on player profiles (reporting itself is untouched);
//  - hide the "Limited Time" challenges tab (the server also answers
//    /api/progressionEvents/active with 0, so the tab should not be built at all —
//    this is the belt-and-braces for a cached/stale event);
//  - make "Daily" the default challenges page: click the Daily tab once each time
//    the challenges tab row becomes active, never while it stays open (so manually
//    switching to Weekly is not fought).
// All three are EVENT-DRIVEN off the TMP_Text.set_text hook below — no label scans,
// no per-frame FindObjectsOfType (the plugin-era scan was a profile-open hitch, and
// the plugin does not run on the 2026 client at all, which is why the button stayed).
// Hierarchy changes are queued and applied from EventSystem.Update
// after the native update, outside canvas activation. Themes::Start stays OFF: only the method
// resolution it used to do is repeated here, without its recolour/Button.Press hooks.
namespace TextFix {
    using namespace Themes;
    static void (*setTextOriginal)(void*, void*, void*) = nullptr;
    // v1.1.67: new-account onboarding loads Orientation while the client paints its
    // loading screen with the requested destination's label ("Dorm Room"). The
    // account-create request marks this window; while it is open, that one label is
    // rewritten to "Orientation" for ordinary sign-in players nothing changes.
    static ULONGLONG orientationLabelUntil = 0;
    static void OnHttpRequest(const char* url) {
        if (!url) return;
        if (strstr(url, "/account/create") != nullptr) {
            orientationLabelUntil = GetTickCount64() + 180000;
            Log("[TextFix] new account request: loading screen label Dorm Room -> Orientation");
        }
    }
    static bool EqualsLabel(void* s, const char* needle) {
        if (!s || !needle) return false;
        int32_t len = At<int32_t>(s, 0x10);
        if (len <= 0 || len > 32) return false;
        const wchar_t* c = reinterpret_cast<const wchar_t*>((uintptr_t)s + 0x14);
        int32_t a = 0, b = len - 1;
        while (a <= b && (c[a] == L' ' || c[a] == L'\t')) ++a;
        while (b >= a && (c[b] == L' ' || c[b] == L'\t')) --b;
        int32_t n = 0;
        for (const char* p = needle; *p; ++p, ++n) {
            if (a + n > b) return false;
            wchar_t ch = c[a + n];
            if (ch >= L'A' && ch <= L'Z') ch = wchar_t(ch + 32);
            if (ch != wchar_t(*p)) return false;
        }
        return a + n > b;
    }
    static wchar_t Lower(wchar_t ch) {
        return (ch >= L'A' && ch <= L'Z') ? wchar_t(ch + 32) : ch;
    }
    static void* Rewrite(void* s) {
        __try {
            if (!s) {
                return s;
            }
            if (orientationLabelUntil && GetTickCount64() < orientationLabelUntil &&
                EqualsLabel(s, "dorm room")) {
                return Str("Orientation");
            }
            const int32_t len = At<int32_t>(s, 0x10);
            if (len < 13 || len > 256) {
                return s;
            }
            const wchar_t* c = reinterpret_cast<const wchar_t*>((uintptr_t)s + 0x14);
            const wchar_t* needle = L"play rec room";
            for (int32_t i = 0; i + 13 <= len; ++i) {
                int32_t k = 0;
                while (k < 13 && Lower(c[i + k]) == needle[k]) {
                    ++k;
                }
                if (k != 13) {
                    continue;
                }
                for (int32_t j = 0; j < len; ++j) {
                    if (c[j] >= 0x80) {
                        return s; // leave non-ASCII text alone
                    }
                }
                const char* rep = (c[i] == L'P' && c[i + 1] == L'L') ? "FLUX REC" : "Flux Rec";
                char buf[300];
                int n = 0;
                for (int32_t j = 0; j < i; ++j) {
                    buf[n++] = char(c[j]);
                }
                for (const char* r = rep; *r; ++r) {
                    buf[n++] = *r;
                }
                for (int32_t j = i + 13; j < len; ++j) {
                    buf[n++] = char(c[j]);
                }
                buf[n] = 0;
                return Str(buf);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return s;
    }
    // ---- UiFix (report card / limited-time / Daily default) ------------------
    static void* mActiveSelf = nullptr;        // GameObject.get_activeSelf
    static void* mActiveInHierarchy = nullptr; // GameObject.get_activeInHierarchy
    static void* mButtonPress = nullptr;       // Button.Press (protected; runtimeInvoke ignores that)
    static void* mToggleSetIsOn = nullptr;     // Toggle.set_isOn
    static void* tToggle = nullptr;
    static bool uiReady = false;

    struct PendingHide {
        void* label;
        int kind; // 0 = report card, 1 = limited time
        int tries = 0;
    };
    static std::vector<PendingHide> pendingHides;
    struct HiddenTarget {
        void* target;
        void* label;
        int kind;
        int widenTries = 0;
    };
    static std::vector<HiddenTarget> hiddenTargets;
    static void* dailyLabel = nullptr;
    static void* dailyGo = nullptr;   // Daily tab GameObject (Button or Toggle ancestor)
    static void* dailyComp = nullptr; // the Button/Toggle component itself
    static int dailyResolveTries = 0;
    static bool dailyIsToggle = false;
    static bool dailyWasActive = false;
    static bool dailyClickedThisOpen = false;
    static bool loggedReportHide = false, loggedLimitedHide = false, loggedDailyClick = false;
    static void* weeklyLabel = nullptr;
    static void* limitedLabel = nullptr; // Limited Time tab label (redirect source)
    static ULONGLONG lastPumpTick = 0, lastRedirectTick = 0;

    // #125's title is not a tab. It belongs to a separate routed page:
    // [Text] Title / Container / [PageBar] / ... / (ProgressionEvents)(Clone).
    static void *progressionTitle = nullptr, *progressionRoot = nullptr;
    static void* dailyPageTitle = nullptr;
    static void *mWatchLocal = nullptr, *mWatchDaily = nullptr;
    static void* dailyContent = nullptr;
    static void (*dailyContentEnableOriginal)(void*, void*) = nullptr;
    static void DailyContentEnable(void* self, void* method) {
        dailyContentEnableOriginal(self, method);
        if (UiRuntime::OnOwnerThread() && UiRuntime::Remember(self)) {
            dailyContent = self;
        }
    }
    static void* dailyTitleCandidates[8]{};
    static size_t dailyTitleCount = 0;
    static int progressionRequests = 0;
    static bool progressionWasActive = false, progressionPending = false;
    static bool progressionUnconfirmedLogged = false;
    static ULONGLONG progressionRequestTick = 0;

    // Lowercase ASCII, strip <rich-text> tags, collapse every non-alphanumeric
    // run to one space, trim. "Get Report\nCard", "<b>Get Report Card</b>" and
    // "GET  REPORT-CARD" all normalise to "get report card".
    static bool Normalize(void* s, char* buf, int cap) {
        buf[0] = 0;
        if (!s) {
            return false;
        }
        const int32_t len = At<int32_t>(s, 0x10);
        if (len <= 0 || len > 48) {
            return false;
        }
        const wchar_t* c = reinterpret_cast<const wchar_t*>((uintptr_t)s + 0x14);
        int n = 0;
        bool inTag = false, pendingSpace = false;
        for (int32_t i = 0; i < len; ++i) {
            wchar_t ch = c[i];
            if (ch == L'<') {
                inTag = true;
                continue;
            }
            if (ch == L'>') {
                inTag = false;
                continue;
            }
            if (inTag) {
                continue;
            }
            if (ch >= L'A' && ch <= L'Z') {
                ch = wchar_t(ch + 32);
            }
            const bool alnum = (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9');
            if (!alnum) {
                pendingSpace = n > 0;
                continue;
            }
            if (pendingSpace && n < cap - 1) {
                buf[n++] = ' ';
            }
            pendingSpace = false;
            if (n >= cap - 1) {
                return false;
            }
            buf[n++] = char(ch);
        }
        buf[n] = 0;
        return n > 0;
    }

    // Nearest local ancestor (label plus at most three parents) carrying a
    // Button, else a Toggle. Returns its GameObject; comp/isToggle describe it.
    static void* ClickableAncestor(void* label, void** comp, bool* isToggle) {
        *comp = nullptr;
        *isToggle = false;
        void* t = Transform(label);
        for (int i = 0; t && i < 6; ++i, t = TransformParent(t)) {
            void* name = Call(mGetName, t, {});
            if (StrEq(name, L"Router") || StrStarts(name, L"Page:") || StrEq(name, L"[PageBar]")) {
                return nullptr;
            }
            void* go = GameObjectOf(t);
            if (!go) {
                continue;
            }
            void* btns = ComponentsIn(go, tButton, false);
            if (ArrayLen(btns) > 0) {
                *comp = ArrayAt(btns, 0);
                return go;
            }
            if (tToggle) {
                void* togs = ComponentsIn(go, tToggle, false);
                if (ArrayLen(togs) > 0) {
                    *comp = ArrayAt(togs, 0);
                    *isToggle = true;
                    return go;
                }
            }
        }
        return nullptr;
    }

    // A 2026 RRUI tab button is not a UnityEngine.UI.Button/Toggle; any
    // button-ish component in the cell marks it clickable.
    static bool LooksClickable(void* go) {
        if (!go) {
            return false;
        }
        void* arr = ComponentsIn(go, tComponent, false);
        size_t n = (std::min)(ArrayLen(arr), size_t(32));
        for (size_t i = 0; i < n; ++i) {
            void* c = ArrayAt(arr, i);
            if (!c || !Alive(c)) {
                continue;
            }
            const char* cn = ClassName(objectClass(c));
            if (cn && (strstr(cn, "Button") || strstr(cn, "Toggle") || strstr(cn, "Selectable") ||
                       strstr(cn, "Tab"))) {
                return true;
            }
        }
        return false;
    }

    static bool TransformUnder(void* ancestor, void* t) {
        for (int i = 0; t && i < 64; ++i, t = TransformParent(t)) {
            if (t == ancestor) {
                return true;
            }
        }
        return false;
    }

    // GameObject to deactivate so the whole Limited Time tab disappears.
    // Starts at the label and climbs to the highest ancestor that still
    // belongs to this one tab: it stops before an ancestor holding the Daily
    // or Weekly labels (the shared tab row), and before page/PageBar/Router
    // and ProgressionEvents boundaries. Without Daily/Weekly peers it stays
    // close to a real clickable, so it can never deactivate the whole row.
    static void* TabHideTarget(void* label) {
        void* own = Transform(label);
        if (!own) {
            return nullptr;
        }
        void* dailyT = dailyLabel && dailyLabel != label && Alive(dailyLabel) ? Transform(dailyLabel) : nullptr;
        void* weeklyT = weeklyLabel && weeklyLabel != label && Alive(weeklyLabel) ? Transform(weeklyLabel) : nullptr;
        if (dailyT == own) {
            dailyT = nullptr;
        }
        if (weeklyT == own) {
            weeklyT = nullptr;
        }
        const bool peers = dailyT || weeklyT;
        void* comp = nullptr;
        bool isToggle = false;
        void* clickable = ClickableAncestor(label, &comp, &isToggle);
        void* best = clickable ? clickable : GameObjectOf(own);
        void* t = clickable ? Call(mGoTransform, clickable, {}) : own;
        const int maxDepth = peers ? 6 : (clickable ? 3 : 1);
        for (int depth = 0; t && depth < maxDepth; ++depth) {
            void* parent = TransformParent(t);
            if (!parent) {
                break;
            }
            void* pname = Call(mGetName, parent, {});
            if (StrEq(pname, L"Router") || StrStarts(pname, L"Page:") || StrEq(pname, L"[PageBar]") ||
                StrEq(pname, L"(ProgressionEvents)(Clone)")) {
                break;
            }
            if ((dailyT && TransformUnder(parent, dailyT)) || (weeklyT && TransformUnder(parent, weeklyT))) {
                break;
            }
            void* pgo = GameObjectOf(parent);
            if (!pgo) {
                break;
            }
            if (!peers && !LooksClickable(pgo)) {
                break;
            }
            best = pgo;
            t = parent;
        }
        return best;
    }

    // True when an ancestor within 4 levels also holds a label reading `other`
    // (the challenges tab row holds Daily/Weekly/Limited Time side by side).
    // Guards against hiding/clicking an unrelated "Limited Time" store badge or
    // a random "Daily" button elsewhere in the UI.
    // Compare only event-discovered labels within four ancestor levels. Never
    // enumerate TMP descendants (especially during scene activation).
    static bool HasTabContext(void* label, const char* other) {
        void* peer = !strcmp(other, "weekly")  ? weeklyLabel
                     : !strcmp(other, "daily") ? dailyLabel
                                               : limitedLabel;
        if (!peer || peer == label || !Alive(peer)) {
            return false;
        }
        void* a = Transform(label);
        for (int i = 0; a && i < 4; ++i, a = TransformParent(a)) {
            void* b = Transform(peer);
            for (int j = 0; b && j < 4; ++j, b = TransformParent(b)) {
                if (a == b) {
                    return true;
                }
            }
        }
        return false;
    }

    static bool IsActive(void* go, void* method) {
        return go && method && Unbox<bool>(Call(method, go, {}), false);
    }

    // Object names only, never profile text or account data. Called from the
    // focused pump on the first/final unresolved attempt, not activation hooks.
    static void LookupMiss(void* label, const char* reason) {
        void* t = Transform(label);
        for (int i = 0; t && i < 9; ++i, t = TransformParent(t)) {
            char name[64]{}, parent[64]{};
            NameAscii(Call(mGetName, t, {}), name, sizeof(name));
            void* p = TransformParent(t);
            NameAscii(p ? Call(mGetName, p, {}) : nullptr, parent, sizeof(parent));
            Log("[UiFix] %s candidate=%s parent=%s up=%d", reason, name, parent, i);
        }
    }

    static void* ProgressionPage(void* label) {
        void* t = Transform(label);
        for (int i = 0; t && i < 9; ++i, t = TransformParent(t)) {
            void* name = Call(mGetName, t, {});
            if (StrEq(name, L"(ProgressionEvents)(Clone)") ||
                StrEq(name, L"Page: (ProgressionEvents)(Clone)")) {
                return GameObjectOf(t);
            }
            if (StrEq(name, L"Router")) {
                break;
            }
        }
        return nullptr;
    }
    static bool PageBarTitle(void* label) {
        void* t = TransformParent(Transform(label));
        for (int i = 0; t && i < 3; ++i, t = TransformParent(t)) {
            if (StrEq(Call(mGetName, t, {}), L"[PageBar]")) {
                return true;
            }
        }
        return false;
    }
    static void PumpProgressionPage(ULONGLONG now) {
        // Pooled tab labels must not displace the actual active page title.
        dailyPageTitle = nullptr;
        for (size_t i = 0; i < dailyTitleCount; ++i) {
            void* candidate = dailyTitleCandidates[i];
            bool nativeDailyContent = dailyContent && Alive(dailyContent) &&
                                      IsActive(GameObjectOf(dailyContent), mActiveInHierarchy);
            if (Alive(candidate) && (PageBarTitle(candidate) || nativeDailyContent) &&
                IsActive(GameObjectOf(candidate), mActiveInHierarchy)) {
                dailyPageTitle = candidate;
                break;
            }
        }
        if (progressionPending && dailyPageTitle && Alive(dailyPageTitle) &&
            IsActive(GameObjectOf(dailyPageTitle), mActiveInHierarchy) && progressionRoot &&
            !IsActive(progressionRoot, mActiveInHierarchy)) {
            char text[64];
            if (Normalize(TmpText(dailyPageTitle), text, sizeof(text)) && !strcmp(text, "daily challenges")) {
                progressionPending = false;
                Log("[UiFix] Daily page state confirmed: Daily Challenges title active, ProgressionEvents "
                    "inactive, nativeDailyContentActive=%d; screenshot confirmation required",
                    dailyContent && Alive(dailyContent) &&
                        IsActive(GameObjectOf(dailyContent), mActiveInHierarchy));
            }
        }
        if (!progressionTitle || !Alive(progressionTitle)) {
            return;
        }
        char text[64];
        if (!Normalize(TmpText(progressionTitle), text, sizeof(text)) ||
            strncmp(text, "limited time challenge", 22) || !PageBarTitle(progressionTitle)) {
            return;
        }
        if (!progressionRoot) {
            void* page = ProgressionPage(progressionTitle);
            if (!page || !UiRuntime::Remember(page)) {
                return;
            }
            progressionRoot = page;
            Log("[UiFix] matched routed ProgressionEvents page via PageBar title (not a tab)");
        }
        bool active = Alive(progressionRoot) && IsActive(progressionRoot, mActiveInHierarchy);
        if (active && !progressionWasActive) {
            progressionRequests = 0;
            progressionRequestTick = 0;
            progressionUnconfirmedLogged = false;
        }
        progressionWasActive = active;
        if (!active) {
            return;
        }
        // v1.1.75: take the expired Limited Time page off screen directly by
        // deactivating its page root, and ask the native Daily watch entry
        // point to show Daily Challenges (at most twice per activation). The
        // old endless 1.5 s retry loop hammered the watch and never removed
        // the page; the Daily tab auto-press is gone for the same reason.
        bool off = false;
        bool hideOk = false;
        Call(mSetActive, progressionRoot, {&off}, &hideOk);
        const bool stillActive = Alive(progressionRoot) && IsActive(progressionRoot, mActiveInHierarchy);
        if (mWatchLocal && mWatchDaily && progressionRequests < 2 && now - progressionRequestTick >= 1500) {
            progressionRequestTick = now;
            void* watch = Call(mWatchLocal, nullptr, {});
            if (!watch || !Alive(watch)) {
                return;
            }
            ++progressionRequests;
            bool ok = false;
            Call(mWatchDaily, watch, {}, &ok);
            progressionPending = progressionPending || ok;
            Log("[UiFix] Limited Time page hidden hideOk=%d stillActive=%d; "
                "Daily WatchUI.ShowDailyChallenges requested attempt=%d invokeOk=%d",
                hideOk, stillActive, progressionRequests, ok);
        }
    }

    static void QueueHide(void* label, int kind) {
        for (auto& p : pendingHides) {
            if (p.label == label && p.kind == kind) {
                return;
            }
        }
        if (pendingHides.size() < 32 && UiRuntime::Remember(label)) {
            pendingHides.push_back({label, kind, 0});
        }
    }

    static void Classify(void* self, void* value) {
        if (!uiReady || !UiRuntime::OnOwnerThread()) {
            return;
        }
        char buf[64];
        if (!Normalize(value, buf, sizeof(buf))) {
            return;
        }
        if (strstr(buf, "report card")) {
            QueueHide(self, 0);
        } else if (strstr(buf, "limited time")) {
            // v1.1.75: only the routed [PageBar] title belongs to the expired
            // ProgressionEvents page; every other "limited time" label (the
            // tab, plus plural/cased variants like "Limited Time Challenges")
            // is the tab that must be removed. The old exact-match branches
            // missed those variants and left the tab on the Challenges page.
            if (PageBarTitle(self)) {
                if (UiRuntime::Remember(self) && progressionTitle != self) {
                    progressionTitle = self;
                    progressionRoot = nullptr;
                    progressionRequests = 0;
                    progressionWasActive = progressionPending = false;
                }
            } else {
                if (!UiRuntime::Remember(self)) {
                    return;
                }
                limitedLabel = self;
                QueueHide(self, 1);
            }
        } else if (!strcmp(buf, "weekly") || !strcmp(buf, "weekly challenges")) {
            if (UiRuntime::Remember(self)) {
                weeklyLabel = self;
            }
        } else if (!strcmp(buf, "daily") || !strcmp(buf, "daily challenges")) {
            if (!strcmp(buf, "daily challenges") && dailyTitleCount < 8 && UiRuntime::Remember(self)) {
                bool known = false;
                for (size_t i = 0; i < dailyTitleCount; ++i) {
                    known = known || dailyTitleCandidates[i] == self;
                }
                if (!known) {
                    dailyTitleCandidates[dailyTitleCount++] = self;
                }
            }
            if (self != dailyLabel) {
                if (!UiRuntime::Remember(self)) {
                    return;
                }
                dailyResolveTries = 0;
                dailyLabel = self;
                dailyGo = nullptr;
                dailyComp = nullptr;
                dailyWasActive = false;
                dailyClickedThisOpen = false;
            }
        }
    }

    static void Clear() {
        pendingHides.clear();
        hiddenTargets.clear();
        dailyLabel = dailyGo = dailyComp = limitedLabel = weeklyLabel = nullptr;
        dailyResolveTries = 0;
        dailyWasActive = dailyClickedThisOpen = false;
        lastPumpTick = lastRedirectTick = 0;
        progressionTitle = progressionRoot = dailyPageTitle = nullptr;
        progressionRequests = 0;
        progressionWasActive = progressionPending = false;
        progressionRequestTick = 0;
        progressionUnconfirmedLogged = false;
        dailyTitleCount = 0;
        dailyContent = nullptr;
        for (auto& candidate : dailyTitleCandidates) {
            candidate = nullptr;
        }
    }

    static void Pump() {
        if (!uiReady || !UiRuntime::Ready()) {
            return;
        }
        // At most four bounded batches per second, outside canvas activation.
        ULONGLONG nowTick = GetTickCount64();
        if (nowTick - lastPumpTick < 250) {
            return;
        }
        lastPumpTick = nowTick;
        PumpProgressionPage(nowTick);
        {
            // Drain before native callbacks: set_text may enqueue reentrantly.
            // The SEH boundary lives in UiRuntime::Update, outside these vectors.
            std::vector<PendingHide> batch;
            batch.swap(pendingHides);
            std::vector<PendingHide> retry;
            for (auto& p : batch) {
                if (++p.tries > 20 || !Alive(p.label)) {
                    continue;
                }
                // v1.1.75: the 2026 RRUI tabs are not UnityEngine.UI
                // Button/Toggle components, so the same tab cell lookup that
                // works for Report Card never found the Limited Time tab's
                // control. TabHideTarget hides the whole tab cell instead.
                void* comp = nullptr;
                bool isToggle = false;
                void* target = p.kind == 0 ? ClickableAncestor(p.label, &comp, &isToggle)
                                           : TabHideTarget(p.label);
                if (!target) {
                    if (p.tries == 1 || p.tries == 20) {
                        LookupMiss(p.label, p.kind == 0 ? "report card control missing"
                                                        : "limited tab control missing");
                    }
                    retry.push_back(p);
                    continue;
                }
                // A label observed before pooling must still name this action.
                char current[64]{};
                if (Normalize(TmpText(p.label), current, sizeof(current)) &&
                    (p.kind == 0 ? !strstr(current, "report card")
                                 : !strstr(current, "limited time"))) {
                    continue;
                }
                bool known = false;
                for (const auto& h : hiddenTargets) {
                    known = known || h.target == target;
                }
                if (!known && hiddenTargets.size() < 32 && UiRuntime::Remember(target)) {
                    hiddenTargets.push_back({target, p.label, p.kind});
                }
                if (IsActive(target, mActiveSelf)) {
                    bool off = false;
                    bool ok = false;
                    Call(mSetActive, target, {&off}, &ok);
                    if (!ok || IsActive(target, mActiveSelf)) {
                        retry.push_back(p);
                        continue;
                    }
                    if (p.kind == 0 && !loggedReportHide) {
                        loggedReportHide = true;
                        Log("[UiFix] report card button hidden");
                    }
                    if (p.kind == 1 && !loggedLimitedHide) {
                        loggedLimitedHide = true;
                        Log("[UiFix] limited-time challenges tab hidden");
                    }
                }
            }
            for (const auto& p : retry) {
                if (pendingHides.size() < 32) {
                    pendingHides.push_back(p);
                }
            }
            // Pooled profile/tab UI the game reactivates on reopen is re-hidden
            // the same frame; destroyed targets are pruned.
            for (size_t i = hiddenTargets.size(); i-- > 0;) {
                auto& hidden = hiddenTargets[i];
                void* target = hidden.target;
                char current[64]{};
                bool sameAction =
                    Alive(hidden.label) &&
                    Normalize(TmpText(hidden.label), current, sizeof(current)) &&
                    (hidden.kind == 0 ? !strcmp(current, "get report card")
                                      : strstr(current, "limited time") != nullptr);
                if (!Alive(target) || !sameAction) {
                    // Stop owning a recycled control. Its new native controller
                    // owns activation; never force an unrelated page/button on.
                    hiddenTargets.erase(hiddenTargets.begin() + i);
                } else {
                    if (hidden.kind == 1 && hidden.widenTries++ < 8) {
                        // Once the Daily/Weekly siblings are known, widen the
                        // hidden cell from the label/clickable to the whole tab
                        // cell so no icon/background of the tab stays visible.
                        void* better = TabHideTarget(hidden.label);
                        if (better && better != target && UiRuntime::Remember(better)) {
                            bool off = false;
                            Call(mSetActive, target, {&off});
                            hidden.target = better;
                            target = better;
                        }
                    }
                    if (IsActive(target, mActiveSelf)) {
                        bool off = false;
                        Call(mSetActive, target, {&off});
                    }
                }
            }
            // v1.1.75: no automatic Daily tab press. The old "Limited Time label
            // is active" test only meant its GameObject is visible — true the
            // whole time the tab row exists — so Daily was pressed every second
            // and the Challenges page kept snapping back to Daily. Redirecting
            // away from Limited Time is handled in PumpProgressionPage above,
            // by checking that the Limited Time PAGE itself is active.
        }
    }

    // Method/class resolution only (the subset Themes::Start used to fill),
    // without any of the scrapped theme hooks.
    static bool ResolveUi() {
        void* core = Image("UnityEngine.CoreModule");
        void* ui = Image("UnityEngine.UI");
        void* tmp = Image("Unity.TextMeshPro");
        if (!core || !ui || !tmp) {
            return false;
        }
        void* app = Image("Assembly-CSharp");
        void* watch = app ? classFromName(app, "RecRoom.Core", "WatchUI") : nullptr;
        mWatchLocal = Method(watch, "get_Local", 0);
        mWatchDaily = Method(watch, "ShowDailyChallenges", 0);
        Log("[UiFix] native watch Daily local=%d entry=%d", !!mWatchLocal, !!mWatchDaily);
        void* appUi = Image("RecRoom.AppUI.Runtime");
        void* dailyView = appUi ? classFromName(appUi, "RecRoom.AppUI", "DailyChallengeViewModel") : nullptr;
        void* enableDaily = Method(dailyView, "OnEnable", 0);
        if (enableDaily) {
            HookMethod(enableDaily, reinterpret_cast<void*>(DailyContentEnable),
                       reinterpret_cast<void**>(&dailyContentEnableOriginal), "UI Daily content observation");
        }
        cObject = classFromName(core, "UnityEngine", "Object");
        cComponent = classFromName(core, "UnityEngine", "Component");
        cGameObject = classFromName(core, "UnityEngine", "GameObject");
        cTransform = classFromName(core, "UnityEngine", "Transform");
        cButton = classFromName(ui, "UnityEngine.UI", "Button");
        cCanvasRegistry = classFromName(ui, "UnityEngine.UI", "CanvasUpdateRegistry");
        cTmpText = classFromName(tmp, "TMPro", "TMP_Text");
        void* cToggle = classFromName(ui, "UnityEngine.UI", "Toggle");
        fCachedPtr = FieldOffset(cObject, "m_CachedPtr");
        fText = FieldOffset(cTmpText, "m_text");
        mGetName = Method(cObject, "get_name", 0);
        mGetGameObject = Method(cComponent, "get_gameObject", 0);
        mGetTransform = Method(cComponent, "get_transform", 0);
        mGetParent = Method(cTransform, "get_parent", 0);
        mSetActive = Method(cGameObject, "SetActive", 1);
        mGetComponents = Method(cGameObject, "GetComponentsInternal", 6);
        mGoTransform = Method(cGameObject, "get_transform", 0);
        mChildCount = Method(cTransform, "get_childCount", 0);
        mGetChild = Method(cTransform, "GetChild", 1);
        if (!tComponent) {
            tComponent = TypeOf(cComponent);
        }
        mActiveSelf = Method(cGameObject, "get_activeSelf", 0);
        mActiveInHierarchy = Method(cGameObject, "get_activeInHierarchy", 0);
        mButtonPress = Method(cButton, "Press", 0);
        mToggleSetIsOn = Method(cToggle, "set_isOn", 1);
        tButton = TypeOf(cButton);
        tToggle = TypeOf(cToggle);
        tTmpText = TypeOf(cTmpText);
        uiReady = mGetName && mGetGameObject && mGetTransform && mGetParent && mSetActive && mGetComponents &&
                  mActiveSelf && mActiveInHierarchy && mButtonPress && tButton && tTmpText && tComponent &&
                  mGoTransform && mChildCount && mGetChild && fCachedPtr >= 0 && fText >= 0 &&
                  (!tToggle || mToggleSetIsOn);
        Log("[UiFix] resolve ui=%d toggle=%d", uiReady, !!tToggle);
        return uiReady;
    }

    // Observe only this label: serialized and pooled TMP text can enable without
    // set_text. Keep discovery on the owner thread even while unfocused; only
    // the deferred Update pump may inspect hierarchy or mutate UI, with focus.
    static void ObserveLabel(void* self, void* value) {
        if (!UiRuntime::OnOwnerThread()) {
            return;
        }
        Classify(self, value);
        Themes::Ultra::Observe(self, value);
    }
    static void (*legacySetTextOriginal)(void*, void*, void*) = nullptr;
    static void LegacySetText(void* self, void* value, void* method) {
        legacySetTextOriginal(self, value, method);
        __try {
            if (UiRuntime::OnOwnerThread()) {
                ObserveLabel(self, value);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            UiRuntime::Fault();
        }
    }
    static void FluxSetText(void* self, void* value, void* method) {
        setTextOriginal(self, Rewrite(value), method);
        __try {
            ObserveLabel(self, value);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            UiRuntime::Fault();
        }
    }
    static void (*labelOnEnableOriginal)(void*, void*) = nullptr;
    static void LabelOnEnable(void* self, void* method) {
        labelOnEnableOriginal(self, method);
        __try {
            if (UiRuntime::OnOwnerThread()) {
                ObserveLabel(self, TmpText(self));
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            UiRuntime::Fault();
        }
    }
    static volatile LONG started = 0;
    static void Start() {
        if (!apiReady || InterlockedCompareExchange(&started, 1, 0) != 0) {
            return;
        }
        __try {
            void* tmp = Image("Unity.TextMeshPro");
            void* cls = tmp ? classFromName(tmp, "TMPro", "TMP_Text") : nullptr;
            void* m = Method(cls, "set_text", 1);
            if (codeSlot < 0) {
                void* probe[] = {m, Method(cls, "get_text", 0), Method(cls, "set_color", 1),
                                 Method(cls, "get_color", 0)};
                FindCodeSlot(probe, 4);
            }
            const bool ok = HookMethod(m, reinterpret_cast<void*>(FluxSetText),
                                       reinterpret_cast<void**>(&setTextOriginal), "TMP_Text.set_text");
            void* uiAsm = Image("UnityEngine.UI");
            void* textCls = uiAsm ? classFromName(uiAsm, "UnityEngine.UI", "Text") : nullptr;
            const bool legacyText =
                HookMethod(Method(textCls, "set_text", 1), reinterpret_cast<void*>(LegacySetText),
                           reinterpret_cast<void**>(&legacySetTextOriginal), "UI.Text.set_text");
            UiRuntime::clearUi = &Clear;
            const bool disableUi = UiRuntime::Disabled(L"FLUXREC_DISABLE_UIFIX");
            const bool disableUltra = UiRuntime::Disabled(L"FLUXREC_DISABLE_ULTRA");
            Log("[UiRuntime] activation-v2 disableUi=%d disableUltra=%d text=%d", disableUi, disableUltra,
                ok);
            bool activation = false;
            if ((!disableUi || !disableUltra) && UiRuntime::Start()) {
                Themes::Ultra::Start();
                if (!disableUi && ResolveUi()) {
                    UiRuntime::pumpUi = &Pump;
                }
                // Install after consumers and fText are resolved. No hierarchy
                // enumeration, cloning, hiding or clicking occurs in OnEnable.
                if (uiReady || Themes::Ultra::hooksActive) {
                    void* ugui = tmp ? classFromName(tmp, "TMPro", "TextMeshProUGUI") : nullptr;
                    activation = HookMethod(
                        Method(ugui, "OnEnable", 0), reinterpret_cast<void*>(LabelOnEnable),
                        reinterpret_cast<void**>(&labelOnEnableOriginal), "UI TextMeshProUGUI.OnEnable");
                }
            }
            Log("[Text] Flux Rec hook=%d uifix=%d activation=%d legacy=%d", ok, uiReady, legacyText);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Text] hook setup fault");
        }
    }
}
