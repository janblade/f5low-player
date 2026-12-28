// The shipped program's side of Links.h: the add-on library and the Windows clipboard.
#include "Links.h"
#include "Presenter.h"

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
} // namespace

LinkBackend Backend() { return { youtube::State, youtube::Install, youtube::Remove, youtube::Resolve, Clipboard }; }
} // namespace player
