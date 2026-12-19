#include "i18n.hpp"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <unordered_map>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include "lang_de.hpp"
#include "lang_es.hpp"
#include "lang_fr.hpp"
#include "lang_it.hpp"
#include "lang_pt.hpp"

namespace gnx {

const char* const kUiLanguageCodes[kUiLanguages] = {"en", "es", "fr",
                                                    "de", "it", "pt"};
const char* const kUiLanguageNames[kUiLanguages] = {
    "English", "Español", "Français", "Deutsch", "Italiano", "Português"};
const char* const kUiLanguageLocales[kUiLanguages] = {
    "en-US", "es-ES", "fr-FR", "de-DE", "it-IT", "pt-BR"};

namespace {

std::atomic<int> g_language{0};

using Table = std::unordered_map<std::string_view, const char*>;

template <size_t N>
Table table_of(const std::pair<const char*, const char*> (&texts)[N]) {
    Table made;
    made.reserve(N);
    for (const auto& [english, text] : texts) made[english] = text;
    return made;
}

// Each is made the first time it is used: only one is, as a rule.
const Table* table(int language) {
    switch (language) {
        case 1: { static const Table made = table_of(kSpanish); return &made; }
        case 2: { static const Table made = table_of(kFrench); return &made; }
        case 3: { static const Table made = table_of(kGerman); return &made; }
        case 4: { static const Table made = table_of(kItalian); return &made; }
        case 5: { static const Table made = table_of(kPortuguese); return &made; }
        default: return nullptr;
    }
}

const char* find(std::string_view text) {
    const Table* texts = table(g_language.load(std::memory_order_relaxed));
    if (!texts) return nullptr;
    auto it = texts->find(text);
    return it == texts->end() ? nullptr : it->second;
}

}  // namespace

int ui_language_of(const std::string& code) {
    for (int i = 0; i < kUiLanguages; ++i) {
        size_t n = std::strlen(kUiLanguageCodes[i]);
        if (code.compare(0, n, kUiLanguageCodes[i]) == 0 &&
            (code.size() == n || code[n] == '-' || code[n] == '_' ||
             code[n] == '.'))
            return i;
    }
    return 0;
}

int system_language() {
    static const int language = [] {
#ifdef __SWITCH__
        // The answer is a code such as "es-419", packed in the number's bytes.
        std::uint64_t packed = 0;
        if (R_FAILED(setInitialize())) return 0;
        Result rc = setGetSystemLanguage(&packed);
        setExit();
        if (R_FAILED(rc)) return 0;
        char code[sizeof(packed) + 1] = {};
        std::memcpy(code, &packed, sizeof(packed));
        return ui_language_of(code);
#else
        const char* code = std::getenv("LANG");
        return ui_language_of(code ? code : "");
#endif
    }();
    return language;
}

int ui_language() { return g_language.load(std::memory_order_relaxed); }

void set_ui_language(int language) {
    g_language.store(language, std::memory_order_relaxed);
}

const char* tr(const char* text) {
    const char* found = find(text);
    return found ? found : text;
}

std::string tr(const std::string& text) {
    const char* found = find(text);
    return found ? found : text;
}

std::string trc(const char* context, const std::string& text) {
    const char* found = find(std::string(context) + "|" + text);
    return found ? found : tr(text);
}

std::string trf(const char* text, const std::string& a, const std::string& b) {
    std::string out = tr(text);
    size_t at = 0;
    for (const std::string* value : {&a, &b}) {
        at = out.find("{}", at);
        if (at == std::string::npos) break;
        out.replace(at, 2, *value);
        at += value->size();
    }
    return out;
}

std::string trn(const char* one, const char* many, int count) {
    return std::to_string(count) + " " + tr(count == 1 ? one : many);
}

}  // namespace gnx
