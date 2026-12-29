#pragma once
// Reading yt-dlp's answers: somebody else's text.
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <string>

namespace youtube
{
// Missing or of another type reads as nothing
winrt::Windows::Data::Json::IJsonValue Get(const winrt::Windows::Data::Json::JsonObject& o, const wchar_t* key,
                                           winrt::Windows::Data::Json::JsonValueType type);
std::wstring Text(const winrt::Windows::Data::Json::JsonObject& o, const wchar_t* key);
double Number(const winrt::Windows::Data::Json::JsonObject& o, const wchar_t* key, double otherwise = 0);
std::string Title(const std::wstring& s, int most = 200); // UTF-8, no control characters, at most so many characters
bool Shallow(const std::string& json);      // not nested so deep that the parser runs out of stack
} // namespace youtube
