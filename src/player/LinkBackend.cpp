// The shipped program's side of Links.h: the add-on library and the Windows clipboard.
#include "Links.h"
#include "Presenter.h"
#include "Sources.h"

#include <shellapi.h>

namespace player
{
namespace
{
std::string Clipboard()
{
    std::string out;
    if (!OpenClipboard(nullptr))
        return out;
    if (const HANDLE data = GetClipboardData(CF_UNICODETEXT))
        if (const auto* text = static_cast<const wchar_t*>(GlobalLock(data)))
        {
            out = Utf8(std::wstring(text, wcsnlen(text, (std::min<size_t>)(GlobalSize(data) / 2, 20000))));
            GlobalUnlock(data);
        }
    CloseClipboard();
    return out;
}

std::vector<youtube::Found> List(const std::filesystem::path& folder, const std::string& key, const std::atomic<bool>& cancel)
{
    const std::string what = key.substr((std::min<size_t>)(key.size(), 1));
    if (key.starts_with('p'))
        return youtube::Playlist(folder, what, cancel);
    return key.starts_with('c') ? youtube::List(folder, what, "", cancel) : youtube::List(folder, "", what, cancel);
}

void Copy(void* window, const std::string& text)
{
    if (!OpenClipboard(static_cast<HWND>(window)))
        return;
    const std::wstring wide = Wide(text);
    const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    if (const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes))
    {
        void* const p = GlobalLock(memory);
        if (p)
            memcpy(p, wide.c_str(), bytes), GlobalUnlock(memory);
        if (!p || !EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, memory)) // else it is Windows' own now
            GlobalFree(memory);
    }
    CloseClipboard();
}

unsigned CopyCount() { return GetClipboardSequenceNumber(); }

void Browser(const std::string& address)
{
    // ShellExecute would also start programs: an https address and nothing else
    if (address.starts_with("https://") && std::all_of(address.begin(), address.end(), [](unsigned char c) { return c > 32 && c < 127 && c != '"'; }))
        ShellExecuteW(nullptr, L"open", Wide(address).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
} // namespace

LinkBackend Backend(const std::filesystem::path& data)
{
    const AddOnCalls addOn { youtube::State, youtube::Resolve, List };
    return { youtube::State, youtube::Install, youtube::Remove, FetchPicture, Browser, CopyCount, Clipboard, Copy,
             { LocalSource(addOn), YouTubeSource(addOn), TwitchSource(addOn, { twitch::Http, twitch::ClientId }), CrunchyrollSource(data, crunchyroll::Http) } };
}
} // namespace player
