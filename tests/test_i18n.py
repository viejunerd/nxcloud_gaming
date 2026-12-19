"""Every text of the interface has its Spanish, with the same values in it."""
import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LITERALS = r'((?:"(?:[^"\\]|\\.)*"\s*)+)'
# Said the same in Spanish: names, units and key combinations.
SAME = re.compile(
    r'^(?:[\d$ .\-+pKfps]*|L3 \+ R3|ZL \+ ZR \+ Plus|xCloud|ICE|DTLS|HDR|4K|PC|'
    r'Game Pass \w+|PC Game Pass|EA Play|Ubisoft\+|Xbox (?:One|Series X\|S)|'
    r'Xbox Play Anywhere|Smart Delivery|#RRGGBB|\{.*\})$')


def join(literals):
    parts = re.findall(r'"((?:[^"\\]|\\.)*)"', literals)
    return "".join(parts).replace('\\"', '"').replace("\\n", "\n")


def read(path):
    return (ROOT / path).read_text("utf-8")


def table():
    source = read("src/core/lang_es.hpp")
    source = source[source.index("kSpanish[]"):]
    return [(join(a), join(b)) for a, b in
            re.findall(r"\{\s*" + LITERALS + r",\s*" + LITERALS + r"\}", source)]


def between(source, start, end):
    at = source.index(start)
    return source[at:source.index(end, at)]


def used():
    main, skin, browse, log, engine = (read(p) for p in (
        "src/switch/main.cpp", "src/switch/skin.cpp", "src/core/browse.cpp",
        "src/core/play_log.cpp", "src/switch/stream/engine.cpp"))
    texts = set()
    for source in (main, skin, browse, log):
        for call in re.findall(r"\btrf?\(\s*" + LITERALS + "[,)]", source):
            texts.add(join(call))
        for one, many in re.findall(
                r"\btrn\(\s*" + LITERALS + r",\s*" + LITERALS, source):
            texts |= {join(one), join(many)}
        # tr(condition ? "a" : "b")
        for call in re.findall(r"\btr\(([^()\"]*\?[^;]*?)\)[,;)]", source):
            texts |= {join('"%s"' % t)
                      for t in re.findall(r'[?:] "((?:[^"\\]|\\.)*)"', call)}
    for name in ("kTabNames", "kQualityLabels", "kMappingLabels",
                 "kSharpnessLabels", "kDeadzoneLabels", "kNexusLabels",
                 "kVibrationLabels", "kRegionLabels"):
        block = between(main, f"const char* {name}[", "};")
        texts |= {join('"%s"' % t) for t in re.findall(r'"([^"]*)"', block)}
    # Hints: {"key", "label"}
    for source in (main, skin):
        for label in re.findall(
                r'\{"(?:[ABXYLR+\-−]|L R|LS|Z[LR]|[◀‹▲] [▶›▼])",\s*([^{}]*?)[,}]', source):
            texts |= set(re.findall(r'"([^"]*)"', label))
    rows = between(main, "setting_rows(const App& app) {", "\n}\n")
    rows += between(skin, "Skin::look_rows() const {", "\n}\n")
    for literals in re.findall(LITERALS + r"[,}]", rows):
        text = join(literals)
        if " " in text and text.strip():
            texts.add(text)
    texts |= set(re.findall(r'\{"([^"]+)", MakeColor', skin))
    texts |= set(re.findall(r'== "\w+"\) return "([^"]+)"',
                            between(skin, "color_label(", "\n}\n")))
    for name in ("kSortLabels[", "kFixedLabels[", "kGroups["):
        block = between(browse, name + ("kSort" if "Sort" in name else "]"),
                        "};")
        if "Sort" in name:
            texts |= set(re.findall(r'"([^"]*)"', block))
        else:
            texts |= set(re.findall(r', "([^"]*)"\}', block))
    for call in re.findall(r"\b(?:set_status|fail)\((.*?)\);", engine, re.S):
        for literals in re.findall(LITERALS, call):
            text = join(literals)
            if text and text not in ("Session failed: ", "FAIL: "):
                texts.add(text)
    for path in (ROOT / "styles").glob("*/style.json"):
        style = json.loads(path.read_text("utf-8"))
        texts.add(style["description"])
        for entry in style.get("text", {}).get("texts", []):
            texts.add(entry["text"])
    return texts


class SpanishTest(unittest.TestCase):
    def test_nothing_is_missing(self):
        known = {english for english, _ in table()}
        missing = sorted(t for t in used()
                         if t not in known and not SAME.match(t)
                         and not re.fullmatch(r"[\W\d_]*(?:\{\w+\}[\W\d_]*)*", t))
        self.assertEqual(missing, [])

    def test_no_text_twice(self):
        keys = [english for english, _ in table()]
        self.assertEqual(sorted({k for k in keys if keys.count(k) > 1}), [])
        self.assertGreater(len(keys), 300)

    def test_values_are_kept(self):
        for english, spanish in table():
            with self.subTest(text=english):
                self.assertTrue(spanish)
                self.assertEqual(english.count("{}"), spanish.count("{}"))


if __name__ == "__main__":
    unittest.main()
