import pathlib

root = pathlib.Path(__file__).resolve().parents[1]
ug_path = root / '2026Patch/src/RR/Patching/UltraGraphics.inc'
ui_path = root / '2026Patch/src/RR/Patching/UiRuntime.inc'
fu_path = root / '2026Patch/src/RR/Patching/ForceUltra.inc'


def edit(path, fn):
    text = path.read_text(encoding='utf-8')
    new = fn(text)
    if new == text:
        print('NO CHANGE', path)
    else:
        path.write_text(new, encoding='utf-8', newline='\n')
        print('EDIT', path)


def ug(s):
    old = '{"vSyncCount", Kind::Integer, 0}'
    if old in s:
        s = s.replace(old, '{"vSyncCount", Kind::Integer, 1}')
    else:
        print('WARN vsync pattern missing')
    old = '!strcmp(k.name, "renderScale") ? 1 :'
    if old in s:
        s = s.replace(old, '!strcmp(k.name, "renderScale") ? 1.5 :')
    else:
        print('WARN renderScale pattern missing')
    s = s.replace('requestedScale=1.00 lastAcceptedScale=%.2f',
                  'requestedScale=1.50 lastAcceptedScale=%.2f')
    return s


def ui(s):
    old = "namespace Themes {\n    namespace Ultra {\n        static void ForceUltraPump();\n    }\n}"
    new = ("namespace Themes {\n    namespace Ultra {\n        static void ForceUltraPump();\n    }\n"
           "    namespace UltraSky {\n        static void Pump();\n        static void Clear();\n    }\n}")
    if old in s:
        s = s.replace(old, new, 1)
    else:
        print('WARN ui forward decl pattern missing')
    old = "        if (clearUltra) {\n            clearUltra();\n        }"
    if old in s:
        s = s.replace(old, old + "\n        Themes::UltraSky::Clear();", 1)
    else:
        print('WARN ui clear pattern missing')
    old = "            Themes::Ultra::ForceUltraPump();"
    if old in s:
        s = s.replace(old, old + "\n            Themes::UltraSky::Pump();", 1)
    else:
        print('WARN ui pump pattern missing')
    old = '#include "ForceUltra.inc"'
    if old in s:
        s = s.replace(old, old + '\n#include "UltraSky.inc"', 1)
    else:
        print('WARN ui include pattern missing')
    return s


def fu(s):
    old = ("                if (!chosen && radioSources[2].model && mRadioSelected) {\n"
           "                    bool radioOk = false;\n"
           "                    void* radio = Call(mRadioSelected, radioSources[2].model, {}, &radioOk);\n"
           "                    chosen = radioOk && Unbox<bool>(radio, false);\n"
           "                }\n"
           "                if (!chosen) {\n"
           "                    return;\n"
           "                }")
    new = old.replace(
        "                if (!chosen) {\n                    return;\n                }",
        "                if (!chosen && selected) {\n                    chosen = true;\n                }\n"
        "                if (!chosen && option && IndicatorOn(option)) {\n                    chosen = true;\n                }\n"
        "                if (!chosen) {\n                    return;\n                }")
    if old in s:
        s = s.replace(old, new, 1)
    else:
        print('WARN force pattern missing')
    return s


edit(ug_path, ug)
edit(ui_path, ui)
edit(fu_path, fu)
