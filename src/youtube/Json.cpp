// Reading yt-dlp's answers: somebody else's text.
#include "Json.h"

#include <windows.h>

#include <cmath>

namespace youtube
{
using namespace winrt::Windows::Data::Json;

// Missing or of another type reads as nothing
IJsonValue Get(const JsonObject& o, const wchar_t* key, JsonValueType type)
{
    if (!o.HasKey(key))
        return nullptr;
    const IJsonValue v = o.Lookup(key);
    return v.ValueType() == type ? v : nullptr;
}
std::wstring Text(const JsonObject& o, const wchar_t* key)
{
    const IJsonValue v = Get(o, key, JsonValueType::String);
    return v ? std::wstring(v.GetString()) : std::wstring();
}
double Number(const JsonObject& o, const wchar_t* key, double otherwise)
{
    const IJsonValue v = Get(o, key, JsonValueType::Number);
    const double n = v ? v.GetNumber() : otherwise;
    return std::isfinite(n) ? n : otherwise;
}

// UTF-8, without control characters (and the ones that turn text around), at most 200 characters
std::string Title(const std::wstring& s, int most)
{
    std::wstring kept;
    int characters = 0;
    for (const wchar_t c : s)
    {
        if (c < 32 || (c >= 127 && c < 160) || (c >= 0x2028 && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069) || c == 0xfe0f)
            continue; // the last one asks for the emoji style and would draw as a gap
        if ((c < 0xdc00 || c > 0xdfff) && ++characters > most) // the second half of a pair does not count
            break;
        kept += c;
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, kept.data(), (int) kept.size(), nullptr, 0, nullptr, nullptr);
    std::string out(size, 0);
    WideCharToMultiByte(CP_UTF8, 0, kept.data(), (int) kept.size(), out.data(), size, nullptr, nullptr);
    return out;
}

// The parser recurses: a deeply nested text would run it out of stack
bool Shallow(const std::string& json)
{
    int depth = 0;
    bool quoted = false;
    for (size_t i = 0; i < json.size(); ++i)
    {
        const char c = json[i];
        if (quoted)
        {
            if (c == '\\')
                ++i;
            else if (c == '"')
                quoted = false;
        }
        else if (c == '"')
            quoted = true;
        else if (c == '{' || c == '[')
        {
            if (++depth > 32)
                return false;
        }
        else if (c == '}' || c == ']')
            --depth;
    }
    return true;
}
} // namespace youtube
