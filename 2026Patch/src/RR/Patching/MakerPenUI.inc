// Runtime diagnostics for the March-2026 Maker Pen Props palette.
// Included inside namespace Themes, after the IL2CPP/UI helpers in Themes.inc.
// A CI or developer run creates %LOCALAPPDATA%\FluxRec\dump-makerpen-ui.txt;
// the next CanvasUpdateRegistry update logs the live Maker Pen hierarchy once.
namespace MakerPenUI {
    static bool dumpDone = false;
    static int dumpDelay = 0;

    static bool Interesting(const std::string& value) {
        std::string s = Lower(value);
        return s.find("maker") != std::string::npos || s.find("palette") != std::string::npos ||
               s.find("prop") != std::string::npos || s.find("spawn") != std::string::npos ||
               s.find("grid") != std::string::npos || s.find("item") != std::string::npos ||
               s.find("creative") != std::string::npos;
    }

    static bool Triggered() {
        char local[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", local, MAX_PATH);
        if (!n || n >= MAX_PATH) return false;
        std::string path(local, n);
        path += "\\FluxRec\\dump-makerpen-ui.txt";
        return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    }

    static std::string ComponentTypes(void* go) {
        std::string out;
        auto all = ComponentsIn(go, tComponent);
        if (!all) return out;
        int count = ArrayLength(all);
        for (int i = 0; i < count; ++i) {
            void* component = ArrayItem(all, i);
            if (!Alive(component)) continue;
            const char* ns = ClassNs(component);
            const char* name = ClassName(component);
            if (!name || !*name) continue;
            if (!out.empty()) out += ",";
            if (ns && *ns) { out += ns; out += "."; }
            out += name;
            if (out.size() > 700) { out += ",..."; break; }
        }
        return out;
    }

    static void Dump() {
        if (dumpDone || !Triggered()) return;
        if (++dumpDelay < 20) return; // let the palette finish constructing
        dumpDone = true;
        Log("[MakerPenUI] dump begin");
        int emitted = 0;
        void* objects = Invoke(mFindObjects, nullptr, {tComponent, reinterpret_cast<void*>(1)});
        if (!objects) {
            Log("[MakerPenUI] no components array");
            Log("[MakerPenUI] dump complete count=0");
            return;
        }
        const int count = ArrayLength(objects);
        for (int i = 0; i < count && emitted < 500; ++i) {
            void* component = ArrayItem(objects, i);
            if (!Alive(component)) continue;
            void* go = GameObjectOf(component);
            if (!Alive(go)) continue;
            std::string own = Name(go);
            const char* cls = ClassName(component);
            if (!Interesting(own) && !(cls && Interesting(cls))) continue;
            std::string path = own;
            void* tr = TransformOf(component);
            for (int depth = 0; tr && depth < 10; ++depth) {
                void* parent = Invoke(mGetParent, tr, {});
                if (!parent) break;
                void* pgo = GameObjectOf(parent);
                if (pgo) path = Name(pgo) + "/" + path;
                tr = parent;
            }
            std::string types = ComponentTypes(go);
            Log("[MakerPenUI] path='%s' component='%s' types='%s'", path.c_str(), cls ? cls : "?", types.c_str());
            ++emitted;
        }
        Log("[MakerPenUI] dump complete count=%d scanned=%d", emitted, count);
    }
}
