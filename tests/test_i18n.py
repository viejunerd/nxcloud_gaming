"""Every text of the interface is in every language, with the same values in it."""
import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LITERALS = r'((?:"(?:[^"\\]|\\.)*"\s*)+)'
# Said the same in Spanish: names, units and key combinations.
SAME = re.compile(
    r'^(?:[\d$ .\-+pKfps]*|[ABXYLR]|[LR][3BT]|Z[LR]|TV|L3 \+ R3|ZL \+ ZR \+ Plus|xCloud|ICE|DTLS|HDR|4K|PC|'
    r'Game Pass \w+|PC Game Pass|EA Play|Ubisoft\+|Xbox (?:One|Series X\|S)|'
    r'Xbox Play Anywhere|Smart Delivery|#RRGGBB|\{.*\})$')


def join(literals):
    parts = re.findall(r'"((?:[^"\\]|\\.)*)"', literals)
    return "".join(parts).replace('\\"', '"').replace("\\n", "\n")


def read(path):
    return (ROOT / path).read_text("utf-8")


LANGUAGES = ("es", "fr", "de", "it", "pt")


def table(language):
    source = read(f"src/core/lang_{language}.hpp")
    source = source[source.index("[] = {"):]
    return [(join(a), join(b)) for a, b in
            re.findall(r"\{\s*" + LITERALS + r",\s*" + LITERALS + r"\}", source)]


def between(source, start, end):
    at = source.index(start)
    return source[at:source.index(end, at)]


def used():
    main, skin, browse, log, engine, loading, overlay = (read(p) for p in (
        "src/switch/main.cpp", "src/switch/skin.cpp", "src/core/browse.cpp",
        "src/core/play_log.cpp", "src/switch/stream/engine.cpp",
        "src/switch/loading.cpp", "src/switch/play_overlay.cpp"))
    texts = set()
    for source in (main, skin, browse, log, loading, overlay):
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
                 "kSharpnessLabels", "kUpscaleLabels", "kDeadzoneLabels", "kNexusLabels",
                 "kVibrationLabels", "kRegionLabels", "kUpscaleStyleLabels",
                 "kInvertLabels", "kCurveLabels", "kGyroLabels",
                 "kGyroSpeedLabels", "kPadLabels", "kXboxLabels", "kVisionLabels",
                 "kCornerLabels", "kStrengthLabels", "kMouseLabels"):
        block = between(main, f"const char* {name}[", "};")
        texts |= {join('"%s"' % t) for t in re.findall(r'"([^"]*)"', block)}
    # Over a game: how good the connection is, and the panel's figures
    texts |= set(re.findall(r'"([^"]*)"',
                            between(overlay, "kWords[4] = {", "};")))
    texts |= set(re.findall(r'(?:Icon::\w+|Battery),\s*"([^"]+)"', overlay))
    # Where Xbox's servers are
    texts |= set(re.findall(r'\{"\w+", \{"[^"]+", "([^"]+)"\}\}',
                            read("src/core/cloud_servers.cpp")))
    # The keys of the game, on the loading screen
    texts |= set(re.findall(r'\{\{"[^}]*\}, "([^"]+)"\}',
                            between(loading, "kCombos[] = {", "};")))
    # Hints: {"key", "label"}
    for source in (main, skin):
        for label in re.findall(
                r'\{"(?:[ABXYLR+\-−]|L R|LS|Z[LR]|[◀‹▲] [▶›▼])",\s*([^{}]*?)[,}]', source):
            texts |= set(re.findall(r'"([^"]*)"', label))
    rows = between(main, "setting_rows(const App& app) {", "\n}\n")
    rows += between(skin, "Skin::look_rows() const {", "\n}\n")
    for literals in re.findall(LITERALS + r"\s*[,}:]", rows):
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


class LanguagesTest(unittest.TestCase):
    def test_nothing_is_missing(self):
        wanted = [t for t in used() if not SAME.match(t)
                  and not re.fullmatch(r"[\W\d_]*(?:\{\w+\}[\W\d_]*)*", t)]
        self.assertGreater(len(wanted), 300)
        for language in LANGUAGES:
            with self.subTest(language=language):
                known = {english for english, _ in table(language)}
                self.assertEqual(sorted(set(wanted) - known), [])

    def test_no_text_twice(self):
        for language in LANGUAGES:
            with self.subTest(language=language):
                keys = [english for english, _ in table(language)]
                self.assertEqual(sorted({k for k in keys if keys.count(k) > 1}),
                                 [])

    def test_same_texts_everywhere(self):
        spanish = {english for english, _ in table("es")}
        for language in LANGUAGES:
            with self.subTest(language=language):
                self.assertEqual({e for e, _ in table(language)}, spanish)

    def test_values_are_kept(self):
        for language in LANGUAGES:
            for english, text in table(language):
                with self.subTest(language=language, text=english):
                    self.assertTrue(text)
                    self.assertEqual(english.count("{}"), text.count("{}"))
                    self.assertEqual(english[-1] == " ", text[-1] == " ")


if __name__ == "__main__":
    unittest.main()
