// The shipped program's side of Links.h: the add-on library and the Windows clipboard.
#include "Links.h"
#include "Presenter.h"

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
    return key.starts_with('c') ? youtube::List(folder, what, "", cancel) : youtube::List(folder, "", what, cancel);
}

void Browser(const std::string& pageLink)
{
    if (youtube::PageLink(pageLink) == pageLink) // an https page and nothing else: ShellExecute would also start programs
        ShellExecuteW(nullptr, L"open", Wide(pageLink).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
} // namespace

LinkBackend Backend()
{
    return { youtube::State, youtube::Install, youtube::Remove, youtube::Resolve, List, youtube::FetchPicture, Browser, Clipboard };
}
} // namespace player
