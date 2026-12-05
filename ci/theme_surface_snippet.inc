    // Some large Watch/Home surfaces (bottom nav bar, Home panel) are orange/beige INSIDE
    // the sprite artwork. A tint multiplies, so it can only darken that art, never turn it
    // blue. For those big white-tinted Simple images we swap in one of the game's own
    // neutral 9-slice panel sprites (captured from the live UI), then the normal tint applies.
    static void* neutralPanelSprite = nullptr;
    static void* mImgSetSprite = nullptr;
    static void* mImgSetType = nullptr;
    static std::map<void*, bool> neutralizedSurfaces;
    static bool SurfaceName(void* name) {
        static const wchar_t* keys[] = {L"background", L"backdrop", L"navigation", L"navbar", L"nav bar",
            L"bottombar", L"bottom bar", L"footer", L"header", L"panel", L"surface", L"container", L"menu", L"bar"};
        for (auto k : keys) if (StrHas(name, k)) return true;
        return false;
    }
    static void FindNeutralPanelSprite(void* arr) {
        if (neutralPanelSprite || fSprite < 0 || fImageType < 0 || fColor < 0) return;
        if (!mImgSetSprite) mImgSetSprite = Method(cImage, "set_sprite", 1);
        if (!mImgSetType) mImgSetType = Method(cImage, "set_type", 1);
        for (size_t i = 0; i < ArrayLen(arr); ++i) {
            __try {
                void* g = ArrayAt(arr, i);
                if (!g || !Alive(g) || objectClass(g) != cImage) continue;
                int32_t type = At<int32_t>(g, fImageType);
                Color c = At<Color>(g, fColor);
                float h, sat, v; ToHsv(c, h, sat, v);
                if (type == 1 && sat < 0.08f && v > 0.82f && At<void*>(g, fSprite)) {
                    float w, hh; SizeOf(g, w, hh);
                    if (fabsf(w) < 120.f || fabsf(hh) < 40.f) continue;  // a real panel, not a tiny chip
                    neutralPanelSprite = At<void*>(g, fSprite);
                    Log("[Theme] captured neutral panel sprite (%.0fx%.0f)", w, hh);
                    return;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    static void NeutralizeBakedSurface(void* g, const Color& tint) {
        if (current == 0 || current == 1 || !neutralPanelSprite || !mImgSetSprite) return;
        if (objectClass(g) != cImage || fSprite < 0 || fImageType < 0) return;
        if (neutralizedSurfaces.count(g)) return;
        void* spr = At<void*>(g, fSprite);
        if (!spr || spr == neutralPanelSprite) return;
        int32_t type = At<int32_t>(g, fImageType);
        if (type != 0) return;                        // only Simple images carry baked full art
        float h, sat, v; ToHsv(tint, h, sat, v);
        if (sat > 0.10f || v < 0.80f) return;          // only white-tinted artwork
        float w, hh; SizeOf(g, w, hh); w = fabsf(w); hh = fabsf(hh);
        bool barShape = w >= 850.f && hh >= 55.f && hh <= 340.f;
        bool panelShape = w >= 500.f && hh >= 300.f;
        if (!barShape && !panelShape) return;
        void* go = GameObjectOf(g);
        void* name = go ? Call(mGetName, go, {}) : nullptr;
        void* par = go ? TransformParent(Call(mGoTransform, go, {})) : nullptr;
        void* parentName = par ? Call(mGetName, par, {}) : nullptr;
        if (!SurfaceName(name) && !SurfaceName(parentName)) return;
        Call(mImgSetSprite, g, {neutralPanelSprite});
        if (mImgSetType) { int32_t sliced = 1; Call(mImgSetType, g, {&sliced}); }
        if (neutralizedSurfaces.size() > 2000) neutralizedSurfaces.clear();
        neutralizedSurfaces[g] = true;
        char nm[96]{}; NameAscii(name, nm, 96);
        Log("[Theme] neutralized baked surface '%s' %.0fx%.0f", nm, w, hh);
    }
