#include "Folders.h"

#include <windows.h>
#include <winrt/base.h>

#include <algorithm>
#include <mutex>
#include <set>
#include <thread>

namespace player
{
bool IsVideo(std::wstring_view name)
{
    // Window.cpp's dialog names the same ones
    static constexpr const wchar_t* kEnds[] = { L"mp4", L"mkv", L"webm", L"mov", L"avi", L"m4v", L"3gp", L"3g2", L"ts", L"m2ts", L"mpg", L"mpeg", L"wmv", L"flv", L"ogv" };
    const size_t dot = name.rfind(L'.');
    if (dot == std::wstring_view::npos || dot == 0)
        return false;
    const std::wstring_view end = name.substr(dot + 1);
    return std::any_of(std::begin(kEnds), std::end(kEnds), [&](const wchar_t* e) { return CompareStringOrdinal(end.data(), static_cast<int>(end.size()), e, -1, TRUE) == CSTR_EQUAL; });
}

bool OnThisPc(const std::wstring& folder, const std::function<unsigned(const wchar_t*)>& driveType)
{
    if (folder.size() < 3 || folder[1] != L':')
        return false;
    const std::wstring root = folder.substr(0, 2) + L"\\";
    const unsigned type = driveType ? driveType(root.c_str()) : GetDriveTypeW(root.c_str());
    return type == DRIVE_FIXED || type == DRIVE_REMOVABLE || type == DRIVE_CDROM || type == DRIVE_RAMDISK; // else a share, maybe one that is not connected
}

std::string PlainName(std::string_view name)
{
    std::string out;
    for (size_t k = 0; k < name.size(); ++k)
    {
        const auto byte = [&](size_t at) { return at < name.size() ? static_cast<unsigned char>(name[at]) : static_cast<unsigned char>(0); };
        const unsigned char c = byte(k), b = byte(k + 1), a = byte(k + 2);
        if (c < 32 || c == 127)
            continue;
        if (c == 0xC2 && b >= 0x80 && b < 0xA0) // more control characters
        {
            ++k;
            continue;
        }
        // U+200B-F, U+202A-E, U+2066-9 and U+FEFF: no width, or they turn the writing around
        if ((c == 0xE2 && b == 0x80 && ((a >= 0x8B && a <= 0x8F) || (a >= 0xAA && a <= 0xAE))) || (c == 0xE2 && b == 0x81 && a >= 0xA6 && a <= 0xA9) || (c == 0xEF && b == 0xBB && a == 0xBF))
        {
            k += 2;
            continue;
        }
        out += static_cast<char>(c);
    }
    return out;
}

FolderVideos VideosIn(const std::wstring& folder, size_t limit)
{
    FolderVideos out;
    if (folder.empty())
        return out;
    WIN32_FIND_DATAW file {};
    const HANDLE find = FindFirstFileExW((folder + (folder.back() == L'\\' ? L"*" : L"\\*")).c_str(), FindExInfoBasic, &file, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE)
    {
        out.read = GetLastError() == ERROR_FILE_NOT_FOUND; // an empty drive has not even "."
        return out;
    }
    out.read = true;
    do
    {
        constexpr DWORD kNot = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
        if (!(file.dwFileAttributes & kNot) && IsVideo(file.cFileName))
            out.names.push_back(file.cFileName);
    } while (--limit && FindNextFileW(find, &file));
    FindClose(find);
    std::sort(out.names.begin(), out.names.end(), [](const std::wstring& a, const std::wstring& b) {
        const int order = CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS, a.c_str(), -1, b.c_str(), -1, nullptr, nullptr, 0);
        return order == CSTR_EQUAL || !order ? a < b : order == CSTR_LESS_THAN;
    });
    return out;
}

struct Folders::Shared
{
    Source local;
    std::mutex m;
    std::set<std::wstring> reading;
    std::map<std::wstring, FolderVideos> done;
};

Folders::Folders(Source local) : _s(std::make_shared<Shared>(std::move(local))) {}

void Folders::Look(const std::wstring& folder)
{
    {
        std::lock_guard lock(_s->m);
        if (_s->reading.size() >= 16 || !_s->reading.insert(folder).second) // drives that do not answer
            return;
    }
    std::thread([s = _s, folder] {
        FolderVideos found;
        try
        {
            const std::atomic<bool> never { false };
            for (const Row& r : s->local.open({}, winrt::to_string(folder), {}, never).Rows())
                found.names.emplace_back(winrt::to_hstring(r.title)); // the window shows it by PlainName
            found.read = true;
        }
        catch (const std::exception&)
        {
        }
        std::lock_guard lock(s->m);
        s->reading.erase(folder);
        s->done[folder] = std::move(found);
    }).detach();
}

bool Folders::Take()
{
    std::lock_guard lock(_s->m);
    const bool news = !_s->done.empty();
    for (auto& [folder, found] : _s->done)
        _found[folder] = std::move(found);
    _s->done.clear();
    return news;
}

const FolderVideos* Folders::Found(const std::wstring& folder) const
{
    const auto at = _found.find(folder);
    return at == _found.end() ? nullptr : &at->second;
}
} // namespace player
