// The language of the app's own texts. The code says everything in English and
// tr() gives it in the language in use; a text with no translation stays as it
// is, so nothing breaks while a language is incomplete. (The language games
// stream in is another setting, and is not touched by this one.)
#pragma once

#include <string>

namespace gnx {

// Saved by its code, never by this number. New languages go at the end.
constexpr int kUiLanguages = 6;
extern const char* const kUiLanguageCodes[kUiLanguages];  // "en", "es"...
extern const char* const kUiLanguageNames[kUiLanguages];  // in themselves

extern const char* const kUiLanguageLocales[kUiLanguages];  // "en-US", "es-ES"

// From "es", "es-419", "es_ES.UTF-8"...; English for any other language.
int ui_language_of(const std::string& code);
// The console's language, asked of the system once.
int system_language();

// Safe to call while other threads translate.
void set_ui_language(int language);
int ui_language();  // the one in use

const char* tr(const char* text);
std::string tr(const std::string& text);

// The same word where it needs another translation: "ctx|text" in the tables.
std::string trc(const char* context, const std::string& text);

// tr(), then each {} replaced by the next value.
std::string trf(const char* text, const std::string& a,
                const std::string& b = "");

// "1 game" / "5 games".
std::string trn(const char* one, const char* many, int count);

}  // namespace gnx
