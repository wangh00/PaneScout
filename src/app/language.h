#pragma once
#include "text_keys.h"
#include <string_view>

enum class Language { Simplified, Traditional, English, System };
inline constexpr const wchar_t* languageCodes[]{L"zh-CN",L"zh-TW",L"en-US",L"system"};
Language preference();
Language displayLanguage();
bool syncWindowsLanguage();
void selectLanguage(Language choice);
void loadLanguage(std::wstring_view code);
const wchar_t* tr(Text key);
