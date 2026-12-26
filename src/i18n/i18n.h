// Translation of everything the user gets to see.
//
// The source language is English: the code says tr(L"Exit"), and that text is both the key and
// the fallback. Every other language is a catalog in a file of its own. To add one:
//   1. copy lang_de.cpp to lang_xx.cpp and translate the right-hand side,
//   2. declare and list it in i18n.cpp,
//   3. add the file to CMakeLists.txt.
// Tray menu, settings.ini and the automatic choice pick it up from there.
//
// Compiled-in tables rather than language files or a STRINGTABLE: it remains a single binary,
// and there are no numeric IDs to maintain. No UI dependency, because app, protocol layer,
// setup and console probe share it.
#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace i18n {

struct Entry {
    const wchar_t* source;   // the English text exactly as in the code
    const wchar_t* text;
};

struct Catalog {
    const wchar_t* code;     // "de", or with region "pt-BR"; also the value in settings.ini
    const wchar_t* name;     // the language's own name for itself, for the menu
    std::span<const Entry> entries;
};

// Follow the Windows display language, English if there is no catalog for it.
inline constexpr wchar_t kAuto[] = L"auto";

// All languages to choose from, English first.
std::span<const Catalog* const> languages();

// kAuto or a code from languages(). Anything unknown counts as kAuto.
void set_language(const std::wstring& code);
const Catalog& active();

// The text in the active language, or the source text itself if the catalog lacks it. May be
// called from any thread; the result is static and stays valid.
const wchar_t* tr(const wchar_t* source);

// Marks a text that is translated later through a variable, so that check_translations.ps1
// finds it.
constexpr const wchar_t* mark(const wchar_t* source) { return source; }

// The next printf placeholder from pos on, empty if there is none. Environment variables such
// as %APPDATA% are skipped, they are not placeholders.
constexpr std::wstring_view next_placeholder(std::wstring_view s, size_t& pos) {
    while (pos < s.size()) {
        if (s[pos] != L'%') { ++pos; continue; }
        const size_t start = pos++;
        if (pos < s.size() && s[pos] >= L'A' && s[pos] <= L'Z') {
            pos = s.find(L'%', pos);
            pos = pos == std::wstring_view::npos ? s.size() : pos + 1;
            continue;
        }
        constexpr std::wstring_view kModifiers = L"-+0123456789.lhz";
        while (pos < s.size() && kModifiers.find(s[pos]) != std::wstring_view::npos) ++pos;
        if (pos < s.size()) ++pos;
        return s.substr(start, pos - start);
    }
    return {};
}

// For a static_assert next to every catalog: the texts go into swprintf, and a translation with
// different placeholders would read arguments that do not exist.
constexpr bool placeholders_match(std::span<const Entry> entries) {
    for (const Entry& e : entries) {
        size_t a = 0, b = 0;
        for (;;) {
            const auto pa = next_placeholder(e.source, a);
            const auto pb = next_placeholder(e.text, b);
            if (pa != pb) return false;
            if (pa.empty()) break;
        }
    }
    return true;
}

} // namespace i18n
