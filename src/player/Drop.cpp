#include "Drop.h"

#include <shellapi.h>
#include <wrl/implements.h>

#include <algorithm>

namespace
{
FORMATETC Format(CLIPFORMAT what) { return { what, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL }; }

class Target : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IDropTarget>
{
  public:
    Target(std::function<void(const std::wstring&)> file, std::function<void(const std::wstring&)> text)
        : _file(std::move(file)), _text(std::move(text))
    {
    }

    IFACEMETHODIMP DragEnter(IDataObject* data, DWORD, POINTL, DWORD* effect) override
    {
        FORMATETC files = Format(CF_HDROP), text = Format(CF_UNICODETEXT);
        _takes = data && (data->QueryGetData(&files) == S_OK || data->QueryGetData(&text) == S_OK);
        return Effect(effect);
    }
    IFACEMETHODIMP DragOver(DWORD, POINTL, DWORD* effect) override { return Effect(effect); }
    IFACEMETHODIMP DragLeave() override { return S_OK; }

    IFACEMETHODIMP Drop(IDataObject* data, DWORD, POINTL, DWORD* effect) override
    {
        STGMEDIUM held {};
        FORMATETC files = Format(CF_HDROP), text = Format(CF_UNICODETEXT);
        if (data && data->GetData(&files, &held) == S_OK)
        {
            const HDROP drop = static_cast<HDROP>(held.hGlobal);
            std::wstring path(DragQueryFileW(drop, 0, nullptr, 0), 0); // any length
            DragQueryFileW(drop, 0, path.data(), static_cast<UINT>(path.size() + 1));
            ReleaseStgMedium(&held);
            if (!path.empty())
                _file(path);
        }
        else if (data && data->GetData(&text, &held) == S_OK)
        {
            std::wstring out;
            if (const auto* from = static_cast<const wchar_t*>(GlobalLock(held.hGlobal)))
            {
                out.assign(from, wcsnlen(from, (std::min<size_t>)(GlobalSize(held.hGlobal) / 2, 20000)));
                GlobalUnlock(held.hGlobal);
            }
            ReleaseStgMedium(&held);
            if (!out.empty())
                _text(out);
        }
        return Effect(effect);
    }

  private:
    HRESULT Effect(DWORD* effect) const
    {
        // a copy or a link, never a move: the source keeps what it has
        *effect = !_takes ? DROPEFFECT_NONE : (*effect & DROPEFFECT_COPY) ? DROPEFFECT_COPY : (*effect & DROPEFFECT_LINK);
        return S_OK;
    }

    std::function<void(const std::wstring&)> _file, _text;
    bool _takes = false;
};
} // namespace

Microsoft::WRL::ComPtr<IDropTarget> MakeDropTarget(std::function<void(const std::wstring&)> file,
                                                   std::function<void(const std::wstring&)> text)
{
    return Microsoft::WRL::Make<Target>(std::move(file), std::move(text));
}
