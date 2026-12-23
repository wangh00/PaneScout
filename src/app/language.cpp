#include "language.h"
#include <windows.h>
#include <atomic>

namespace {
constexpr const wchar_t* catalog[][3]{
#include "catalog.inc"
};

Language windowsLanguage() {
    const auto id=GetUserDefaultUILanguage();
    if (PRIMARYLANGID(id)!=LANG_CHINESE) return Language::English;
    switch (SUBLANGID(id)) {
    case SUBLANG_CHINESE_TRADITIONAL:
    case SUBLANG_CHINESE_HONGKONG:
    case SUBLANG_CHINESE_MACAU:
    case 0x1f: // zh-Hant
        return Language::Traditional;
    default:
        return Language::Simplified;
    }
}

Language choice=Language::System;
std::atomic<Language> current{windowsLanguage()};
}

bool syncWindowsLanguage() {
    const auto language=windowsLanguage();
    return current.exchange(language)!=language;
}

Language preference() {
    return choice;
}

void selectLanguage(Language next) {
    choice=next;
    current=next==Language::System?windowsLanguage():next;
}

void loadLanguage(std::wstring_view code) {
    for (int i=0;i<3;++i)
        if (code==languageCodes[i]) return selectLanguage(Language(i));
    selectLanguage(Language::System);
}

Language displayLanguage() {
    return current.load(std::memory_order_relaxed);
}

const wchar_t* tr(Text key) {
    return catalog[int(key)][int(displayLanguage())];
}
