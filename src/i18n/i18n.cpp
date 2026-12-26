#include "i18n/i18n.h"

#include <windows.h>

#include <atomic>
#include <cwchar>

namespace i18n {

// The catalogs from the lang_*.cpp files.
extern const Catalog kGerman;

namespace {

// Without entries: the source texts are English already.
constinit const Catalog kEnglish{L"en", L"English", {}};

const Catalog* const kLanguages[] = {&kEnglish, &kGerman};

// Atomic because the manager's worker thread composes status messages as well.
std::atomic<const Catalog*> g_active{&kEnglish};

const Catalog* from_windows() {
    wchar_t locale[LOCALE_NAME_MAX_LENGTH] = {};
    if (!LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), locale,
                          LOCALE_NAME_MAX_LENGTH, 0)) {
        return &kEnglish;
    }
    // "de" covers "de-AT", while a catalog for "pt-BR" does not cover "pt-PT". The longest match
    // wins, so that a regional catalog takes precedence over the general one.
    const Catalog* best = &kEnglish;
    size_t best_len = 0;
    for (const Catalog* c : kLanguages) {
        const size_t len = wcslen(c->code);
        if (len > best_len && _wcsnicmp(locale, c->code, len) == 0 &&
            (locale[len] == L'\0' || locale[len] == L'-')) {
            best = c;
            best_len = len;
        }
    }
    return best;
}

} // namespace

std::span<const Catalog* const> languages() { return kLanguages; }

void set_language(const std::wstring& code) {
    for (const Catalog* c : kLanguages) {
        if (_wcsicmp(code.c_str(), c->code) == 0) { g_active = c; return; }
    }
    g_active = from_windows();
}

const Catalog& active() { return *g_active; }

const wchar_t* tr(const wchar_t* source) {
    // Linear on purpose: some 150 entries, a few dozen lookups every few seconds. That spares
    // the catalogs a sort order nobody would keep up by hand.
    for (const Entry& e : active().entries)
        if (wcscmp(e.source, source) == 0) return e.text;
    return source;
}

} // namespace i18n
