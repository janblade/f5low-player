#include "Folders.h"

#include <windows.h>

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
    std::mutex m;
    std::set<std::wstring> reading;
    std::map<std::wstring, FolderVideos> done;
};

Folders::Folders() : _s(std::make_shared<Shared>()) {}

void Folders::Look(const std::wstring& folder)
{
    {
        std::lock_guard lock(_s->m);
        if (_s->reading.size() >= 16 || !_s->reading.insert(folder).second) // drives that do not answer
            return;
    }
    std::thread([s = _s, folder] {
        FolderVideos found = VideosIn(folder);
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
