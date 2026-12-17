// Local read-only discovery shared by optional UI consumers; never a scene scan.
namespace Themes {
    template <class Visitor> static bool VisitLocalComponents(void* rootGo, Visitor visit) {
        void* nodes[256]{};
        uint8_t depths[256]{};
        size_t count = 0;
        if (rootGo) {
            nodes[count++] = Call(mGoTransform, rootGo, {});
        }
        int childBudget = 255;
        for (size_t i = 0; i < count; ++i) {
            void* t = nodes[i];
            if (!t) {
                continue;
            }
            void* components = Themes::ComponentsIn(GameObjectOf(t), tComponent, false);
            size_t length = (std::min)(ArrayLen(components), size_t(32));
            for (size_t j = 0; j < length; ++j) {
                void* component = ArrayAt(components, j);
                if (component && visit(component)) {
                    return true;
                }
            }
            if (depths[i] >= 12) {
                continue;
            }
            int children = Unbox<int32_t>(Call(mChildCount, t, {}), 0);
            for (int j = 0; j < children && childBudget > 0 && count < 256; ++j) {
                --childBudget;
                nodes[count] = Call(mGetChild, t, {&j});
                depths[count++] = uint8_t(depths[i] + 1);
            }
        }
        return false;
    }
    // A ModelController<T>.model reference is discovered by metadata, never by an
    // invented field offset. Only known RRUI controllers and the exact expected
    // model class are accepted; no write or arbitrary method invocation occurs.
    static void* ModelOf(void* component, void* expected) {
        if (!component || !expected) {
            return nullptr;
        }
        void* klass = objectClass(component);
        if (klass == expected) {
            return component;
        }
        if (strcmp(ClassNs(klass), "RRUI.Data")) {
            return nullptr;
        }
        int offset = FieldOffset(klass, "model");
        if (offset < 0x10 || offset > 0x1000) {
            return nullptr;
        }
        void* model = At<void*>(component, offset);
        return model && objectClass(model) == expected ? model : nullptr;
    }
}
