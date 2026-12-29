// The program and its window. This thread only handles messages; the presenter has its own, so moving, resizing and the
// open dialog never stop the video.
#include "Drop.h"
#include "Presenter.h"
#include "ui/Text.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <cstdlib>
#include <filesystem>

namespace
{
struct Window
{
    HWND hwnd = nullptr;
    Options options;
    std::unique_ptr<Presenter> presenter;
    WINDOWPLACEMENT restore { sizeof(WINDOWPLACEMENT) }; // while full screen
    bool fullscreen = false, cursorHidden = false, covered = false, tracking = false, trackingFrame = false, awake = false;
    bool pressed = false, choosing = false; // the left button is down; the open dialog is up
    ComPtr<IDropTarget> dropTarget;

    void Send(std::function<void(Presenter&)> work)
    {
        if (presenter)
            presenter->Post(std::move(work));
    }
    void Mouse(std::function<void(Ui&)> input)
    {
        Send([input = std::move(input)](Presenter& p) { p.Input(input); });
    }

    void State()
    {
        const bool visible = !IsIconic(hwnd) && !covered;
        const bool maximised = IsZoomed(hwnd), full = fullscreen;
        Send([=](Presenter& p) { p.SetWindowState(visible, maximised, full); });
    }

    void Screen()
    {
        MONITORINFOEXW monitor {};
        monitor.cbSize = sizeof(monitor);
        if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
            return;
        double hz = 0;
        UINT32 paths = 0, modes = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) == ERROR_SUCCESS)
        {
            std::vector<DISPLAYCONFIG_PATH_INFO> path(paths);
            std::vector<DISPLAYCONFIG_MODE_INFO> mode(modes);
            if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, path.data(), &modes, mode.data(), nullptr) == ERROR_SUCCESS)
                for (UINT32 i = 0; i < paths; ++i)
                {
                    DISPLAYCONFIG_SOURCE_DEVICE_NAME name {};
                    name.header = { DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(name), path[i].sourceInfo.adapterId,
                                    path[i].sourceInfo.id };
                    const DISPLAYCONFIG_RATIONAL rate = path[i].targetInfo.refreshRate;
                    if (DisplayConfigGetDeviceInfo(&name.header) == ERROR_SUCCESS && !wcscmp(name.viewGdiDeviceName, monitor.szDevice) &&
                        rate.Denominator)
                        hz = double(rate.Numerator) / rate.Denominator;
                }
        }
        if (hz <= 0)
        {
            DEVMODEW dm {};
            dm.dmSize = sizeof(dm);
            hz = EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1 ? dm.dmDisplayFrequency : 60;
        }
        const uint32_t w = monitor.rcMonitor.right - monitor.rcMonitor.left, h = monitor.rcMonitor.bottom - monitor.rcMonitor.top;
        Send([=](Presenter& p) { p.SetScreen(hz, w, h); });
    }

    void Fullscreen(bool on)
    {
        if (on == fullscreen)
            return;
        fullscreen = on;
        const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        // a test window keeps its size and place: the user's screen is theirs
        const UINT quiet = options.test ? SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER : 0;
        if (on)
        {
            GetWindowPlacement(hwnd, &restore);
            SetWindowLongPtrW(hwnd, GWL_STYLE, (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
            Fill(SWP_FRAMECHANGED);
        }
        else
        {
            SetWindowLongPtrW(hwnd, GWL_STYLE, (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);
            if (!options.test)
                SetWindowPlacement(hwnd, &restore);
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | quiet);
        }
        State();
    }

    // While full screen: the monitor's rectangle, also after it changed
    void Fill(UINT flags)
    {
        MONITORINFO monitor { sizeof(monitor) };
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
        const RECT r = monitor.rcMonitor;
        // a test window keeps its size and place: the user's screen is theirs
        const UINT quiet = options.test ? SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER : 0;
        SetWindowPos(hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, flags | SWP_NOOWNERZORDER | quiet);
    }

    void OpenDialog()
    {
        if (options.test)
        {
            Send([](Presenter& p) { p.Event("open dialog"); });
            return;
        }
        if (choosing) // the dialog's own message loop runs this window: one at a time
            return;
        ComPtr<IFileOpenDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
            return;
        const std::wstring video = Wide(text::VideoFiles), all = Wide(text::AllFiles);
        const COMDLG_FILTERSPEC filters[] = {
            { video.c_str(), L"*.mp4;*.mkv;*.webm;*.mov;*.avi;*.m4v;*.3gp;*.3g2;*.ts;*.m2ts;*.mpg;*.mpeg;*.wmv;*.flv;*.ogv" },
            { all.c_str(), L"*.*" },
        };
        dialog->SetFileTypes(2, filters);
        ComPtr<IShellItem> item;
        PWSTR path = nullptr;
        choosing = true;
        const HRESULT shown = dialog->Show(hwnd);
        choosing = false;
        if (SUCCEEDED(shown) && SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        {
            const std::string file = Utf8(path);
            CoTaskMemFree(path);
            Send([file](Presenter& p) { p.Open(file); });
        }
    }

    // Is every pixel of the client area under other windows (or the window on another virtual desktop)?
    bool Covered() const
    {
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
            return true;
        RECT r;
        GetClientRect(hwnd, &r);
        MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
        const HRGN left = CreateRectRgnIndirect(&r), over = CreateRectRgn(0, 0, 0, 0);
        int what = SIMPLEREGION;
        for (HWND w = GetWindow(hwnd, GW_HWNDPREV); w && what != NULLREGION; w = GetWindow(w, GW_HWNDPREV))
        {
            // see-through kinds are taken as not covering
            if (!IsWindowVisible(w) || IsIconic(w) || (GetWindowLongPtrW(w, GWL_EXSTYLE) & (WS_EX_LAYERED | WS_EX_TRANSPARENT)))
                continue;
            DWORD hidden = 0;
            RECT b;
            if ((SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &hidden, sizeof(hidden))) && hidden) ||
                FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &b, sizeof(b))))
                continue;
            SetRectRgn(over, b.left, b.top, b.right, b.bottom);
            what = CombineRgn(left, left, over, RGN_DIFF);
        }
        DeleteObject(left);
        DeleteObject(over);
        return what == NULLREGION;
    }

    void Save()
    {
        WINDOWPLACEMENT p { sizeof(p) };
        if (fullscreen)
            p = restore;
        else
            GetWindowPlacement(hwnd, &p);
        const RECT r = p.rcNormalPosition;
        const bool maximised = p.showCmd == SW_SHOWMAXIMIZED || (p.flags & WPF_RESTORETOMAXIMIZED);
        if (!options.test)
            Send([=](Presenter& pr) { pr.Placement(r.left, r.top, r.right - r.left, r.bottom - r.top, maximised); });
    }

    // Ends the presenter's thread; its swap chain may send messages here meanwhile.
    void Finish()
    {
        if (!presenter)
            return;
        Save();
        presenter->Stop();
        const HANDLE thread = presenter->Thread();
        while (MsgWaitForMultipleObjects(1, &thread, FALSE, 10000, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
        {
            MSG msg;
            PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE); // delivers the sent ones
        }
        if (WaitForSingleObject(thread, 0) != WAIT_OBJECT_0)
            ExitProcess(3); // the thread hangs in a driver: nothing of ours is left to save
        ShowWindow(hwnd, SW_HIDE); // a key that is just being renewed is waited for
        presenter.reset();
    }

    LRESULT HitTest(LPARAM l)
    {
        POINT at { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        const LRESULT frame = DefWindowProcW(hwnd, WM_NCHITTEST, 0, l); // the invisible borders left, right and below
        if (frame != HTCLIENT || fullscreen)
            return frame;
        ScreenToClient(hwnd, &at);
        RECT client;
        GetClientRect(hwnd, &client);
        const UINT dpi = GetDpiForWindow(hwnd);
        const int edge = GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        if (!IsZoomed(hwnd) && at.y < edge)
            return at.x < edge ? HTTOPLEFT : at.x >= client.right - edge ? HTTOPRIGHT : HTTOP;
        return presenter ? presenter->HitTest(at.x, at.y) : HTCLIENT;
    }

    void MouseAt(int x, int y)
    {
        Send([=](Presenter& p) { p.MouseAt(x, y); });
    }

    void Button(int button, bool down, LPARAM l)
    {
        MouseAt(GET_X_LPARAM(l), GET_Y_LPARAM(l));
        if (button == 0)
        {
            pressed = down; // before ReleaseCapture, which says the capture is gone
            if (!options.test)
                down ? (void) SetCapture(hwnd) : (void) ReleaseCapture();
        }
        Mouse([=](Ui& ui) { down ? ui.MouseDown(button) : ui.MouseUp(button); });
    }

    LRESULT Message(UINT message, WPARAM w, LPARAM l)
    {
        switch (message)
        {
        case WM_NCCALCSIZE:
        {
            if (!w || fullscreen)
                return 0;
            // the whole window is ours but for Windows' own (invisible) side and bottom borders: shadow, rounded
            // corners, snapping and the maximised size stay as with a title bar
            auto* size = reinterpret_cast<NCCALCSIZE_PARAMS*>(l);
            const LONG top = size->rgrc[0].top;
            DefWindowProcW(hwnd, message, w, l);
            size->rgrc[0].top = top;
            if (IsZoomed(hwnd))
            {
                const UINT dpi = GetDpiForWindow(hwnd);
                size->rgrc[0].top += GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
            }
            return 0;
        }
        case WM_NCHITTEST: return HitTest(l);
        // the title bar is drawn by the Ui: it must see the pointer there too
        case WM_NCMOUSEMOVE:
        {
            POINT at { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
            ScreenToClient(hwnd, &at);
            MouseAt(at.x, at.y);
            if (!trackingFrame && !options.test)
            {
                TRACKMOUSEEVENT t { sizeof(t), TME_LEAVE | TME_NONCLIENT, hwnd, 0 };
                trackingFrame = TrackMouseEvent(&t);
            }
            break;
        }
        case WM_NCMOUSELEAVE:
            trackingFrame = false;
            if (!tracking)
                Mouse([](Ui& ui) { ui.MouseLeave(); });
            break;
        // our maximise button: HTMAXBUTTON gives Windows 11's snap layouts, the click is ours to do
        case WM_NCLBUTTONDOWN:
        case WM_NCLBUTTONDBLCLK:
            if (w == HTMAXBUTTON)
                return 0;
            break;
        case WM_NCLBUTTONUP:
            if (w == HTMAXBUTTON)
                return Message(WM_PLAYER_MAXIMISE, 0, 0);
            break;
        case WM_MOUSEMOVE:
            if (!tracking && !options.test) // a posted test message has no pointer to leave
            {
                TRACKMOUSEEVENT t { sizeof(t), TME_LEAVE, hwnd, 0 };
                tracking = TrackMouseEvent(&t);
            }
            MouseAt(GET_X_LPARAM(l), GET_Y_LPARAM(l));
            return 0;
        case WM_MOUSELEAVE:
            tracking = false;
            Mouse([](Ui& ui) { ui.MouseLeave(); });
            return 0;
        case WM_CAPTURECHANGED: // taken away in the middle of a press: it ends, without a click
            if (pressed)
            {
                pressed = false;
                Mouse([](Ui& ui) {
                    ui.MouseLeave();
                    ui.MouseUp(0);
                });
            }
            return 0;
        case WM_POWERBROADCAST:
            if (w == PBT_APMSUSPEND)
                Send([](Presenter& p) { p.Media(APPCOMMAND_MEDIA_PAUSE); });
            return TRUE;
        case WM_LBUTTONDOWN: Button(0, true, l); return 0;
        case WM_LBUTTONUP: Button(0, false, l); return 0;
        case WM_RBUTTONDOWN: Button(1, true, l); return 0;
        case WM_RBUTTONUP: Button(1, false, l); return 0;
        case WM_MOUSEWHEEL:
        {
            const float notches = float(GET_WHEEL_DELTA_WPARAM(w)) / WHEEL_DELTA;
            Mouse([=](Ui& ui) { ui.MouseWheel(notches); });
            return 0;
        }
        case WM_KEYDOWN:
        {
            const int key = static_cast<int>(w);
            const bool again = (l >> 30) & 1;
            if (again && key != VK_LEFT && key != VK_RIGHT && key != VK_UP && key != VK_DOWN && key != VK_TAB && key != VK_OEM_4 &&
                key != VK_OEM_6 && key != VK_BACK && key != VK_DELETE) // the last two edit the link box
                return 0; // a held key does not toggle over and over
            // AltGr is Ctrl+Alt: it types characters, it is not our Ctrl
            const bool ctrl = GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0, shift = GetKeyState(VK_SHIFT) < 0;
            Mouse([=](Ui& ui) { ui.Key(key, ctrl, shift); });
            return 0;
        }
        case WM_CHAR: // for the link box
        {
            const uint32_t c = static_cast<uint32_t>(w);
            Mouse([=](Ui& ui) { ui.Text(c); });
            return 0;
        }
        case WM_SYSKEYDOWN:
            if (w != VK_F10)
                break; // Alt+F4, Alt+Space
            Mouse([](Ui& ui) { ui.Key(VK_F10, false, false); });
            return 0;
        case WM_APPCOMMAND:
        {
            const int command = GET_APPCOMMAND_LPARAM(l);
            if (command < APPCOMMAND_MEDIA_NEXTTRACK || command > APPCOMMAND_MEDIA_PAUSE)
                break;
            Send([=](Presenter& p) { p.Media(command); });
            return TRUE;
        }
        case WM_DROPFILES:
        {
            const HDROP drop = reinterpret_cast<HDROP>(w);
            std::wstring path(DragQueryFileW(drop, 0, nullptr, 0), 0); // any length
            DragQueryFileW(drop, 0, path.data(), static_cast<UINT>(path.size() + 1));
            DragFinish(drop);
            if (!path.empty())
                Send([file = Utf8(path)](Presenter& p) { p.Open(file); });
            return 0;
        }
        case WM_GETMINMAXINFO:
        {
            const double scale = GetDpiForWindow(hwnd) / 96.0;
            reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = { LONG(640 * scale), LONG(360 * scale) };
            return 0;
        }
        case WM_SIZE:
            if (w != SIZE_MINIMIZED)
            {
                const int width = LOWORD(l), height = HIWORD(l);
                Send([=](Presenter& p) { p.Resize(width, height); });
            }
            State();
            return 0;
        case WM_DPICHANGED:
        {
            const RECT* r = reinterpret_cast<const RECT*>(l);
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            if (fullscreen && presenter) // (no presenter: the window that says why it failed)
                Fill(0);
            const float scale = LOWORD(w) / 96.0f;
            Send([=](Presenter& p) { p.SetScale(scale); });
            return 0;
        }
        case WM_WINDOWPOSCHANGED:
        {
            // another monitor, or another mode of this one
            static HMONITOR last = nullptr;
            if (const HMONITOR now = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST); now != last)
                last = now, Screen();
            break; // DefWindowProc makes WM_SIZE out of it
        }
        case WM_DISPLAYCHANGE:
            if (fullscreen && presenter)
                Fill(0);
            Screen();
            break;
        case WM_TIMER:
        {
            const bool now = options.coverCheck && !IsIconic(hwnd) && Covered();
            if (now != covered)
                covered = now, State();
            return 0;
        }
        case WM_PAINT: ValidateRect(hwnd, nullptr); return 0;
        case WM_ACTIVATE:
        {
            const bool foreground = LOWORD(w) != WA_INACTIVE;
            Send([=](Presenter& p) { p.SetForeground(foreground); });
            break;
        }
        case WM_MOUSEACTIVATE:
            if (options.test)
                return MA_NOACTIVATE;
            break;
        case WM_SETCURSOR:
            if (LOWORD(l) == HTCLIENT && cursorHidden)
            {
                SetCursor(nullptr);
                return TRUE;
            }
            break;
        case WM_PLAYER_FULLSCREEN: Fullscreen(w != 0); return 0;
        case WM_PLAYER_MINIMISE: ShowWindow(hwnd, options.test ? SW_SHOWMINNOACTIVE : SW_MINIMIZE); return 0;
        case WM_PLAYER_MAXIMISE:
            if (fullscreen)
                Fullscreen(false);
            else if (options.test) // maximising activates
                Send([](Presenter& p) { p.Event("maximise"); });
            else
                ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            return 0;
        case WM_PLAYER_CLOSE: PostMessageW(hwnd, WM_CLOSE, 0, 0); return 0;
        case WM_PLAYER_OPEN_DIALOG: OpenDialog(); return 0;
        case WM_PLAYER_CURSOR:
        {
            cursorHidden = w != 0;
            POINT at;
            if (GetCursorPos(&at) && WindowFromPoint(at) == hwnd)
                SetCursor(cursorHidden ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
            return 0;
        }
        case WM_PLAYER_KEEP_AWAKE:
            SetThreadExecutionState(ES_CONTINUOUS | (w ? ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED : 0));
            return 0;
        case WM_PLAYER_TITLE:
        {
            std::unique_ptr<std::wstring> title(reinterpret_cast<std::wstring*>(l));
            SetWindowTextW(hwnd, title->c_str());
            return 0;
        }
        case WM_PLAYER_BROWSER:
        {
            const std::unique_ptr<std::string> address(reinterpret_cast<std::string*>(l));
            player::Backend().browser(*address);
            return 0;
        }
        case WM_PLAYER_COPY:
        {
            const std::unique_ptr<std::string> words(reinterpret_cast<std::string*>(l));
            player::Backend().copy(hwnd, *words);
            return 0;
        }
        case WM_PLAYER_FATAL:
        {
            std::unique_ptr<std::wstring> why(reinterpret_cast<std::wstring*>(l));
            Fullscreen(false);
            // the swap chain is gone with the presenter: a plain Windows label says why
            Finish();
            RECT r;
            GetClientRect(hwnd, &r);
            CreateWindowExW(0, L"STATIC", why->c_str(), WS_CHILD | WS_VISIBLE | SS_CENTER, 40, r.bottom / 3, r.right - 80, r.bottom / 2, hwnd,
                            nullptr, nullptr, nullptr);
            SetWindowLongPtrW(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE); // Windows' own title bar, to close it
            fullscreen = true;                                                    // (and no client area of our making)
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_TEST_DPI:
        {
            if (!options.test)
                break;
            RECT r;
            GetWindowRect(hwnd, &r);
            const double by = w / double(GetDpiForWindow(hwnd));
            RECT to { r.left, r.top, r.left + LONG((r.right - r.left) * by), r.top + LONG((r.bottom - r.top) * by) };
            SendMessageW(hwnd, WM_DPICHANGED, MAKEWPARAM(w, w), reinterpret_cast<LPARAM>(&to));
            return 0;
        }
        case WM_TEST_SHOT: Send([](Presenter& p) { p.Shot(); }); return 0;
        case WM_TEST_KEY:
            if (options.test)
                Mouse([key = static_cast<int>(w), l](Ui& ui) { ui.Key(key, (l & 1) != 0, (l & 2) != 0); });
            return 0;
        case WM_ENDSESSION:
            if (w)
                Finish();
            return 0;
        case WM_CLOSE:
            Finish();
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            RevokeDragDrop(hwnd);
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
};

LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    auto* window = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE)
    {
        window = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        window->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
    }
    return window ? window->Message(message, w, l) : DefWindowProcW(hwnd, message, w, l);
}

std::wstring Absolute(const std::wstring& path)
{
    std::error_code error;
    const std::filesystem::path full = std::filesystem::absolute(path, error);
    return error ? path : full.native();
}

Options Arguments()
{
    Options o;
    wchar_t exe[32768];
    GetModuleFileNameW(nullptr, exe, 32768);
    o.folder = std::filesystem::path(exe).parent_path().native();
    int count = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; i < count; ++i)
    {
        const std::wstring a = args[i];
        const auto next = [&] { return i + 1 < count ? std::wstring(args[++i]) : std::wstring(); };
        if (a == L"--log")
            o.log = Absolute(next());
        else if (a == L"--data")
            o.data = Absolute(next());
        else if (a == L"--shots")
            o.shots = Absolute(next());
        else if (a == L"--test-window")
            o.test = true, o.coverCheck = false;
        else if (a == L"--cover-check")
            o.coverCheck = true;
        else if (a == L"--debug-layer")
            o.debugLayer = true;
        else if (a == L"--adapter")
            o.adapter = _wtoi(next().c_str());
        else if (a == L"--clear-recent")
            o.clearRecent = true;
        else if (a == L"--render-size")
        {
            const std::wstring size = next();
            const size_t x = size.find(L'x');
            if (x != std::wstring::npos)
                o.renderWidth = _wtoi(size.c_str()), o.renderHeight = _wtoi(size.c_str() + x + 1);
        }
        else if (a == L"--remove-device-after")
            o.removeDeviceAfter = _wtof(next().c_str());
        else if (a.rfind(L"--", 0) != 0)
        {
            // a file, or a link as it is
            const bool link = a.find(L"://") != std::wstring::npos || a.rfind(L"fake:", 0) == 0 || youtube::PageLink(Utf8(a));
            o.file = Utf8(link ? a : Absolute(a));
        }
    }
    LocalFree(args);
    if (o.shots.empty())
        o.shots = L".";
    if (o.data.empty())
    {
        PWSTR local = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
            o.data = std::wstring(local) + L"\\F5LowPlayer";
        CoTaskMemFree(local);
    }
    return o;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    // first: no DLL is taken from the current directory or the PATH
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const HRESULT ole = OleInitialize(nullptr); // for drag and drop

    Window window;
    window.options = Arguments();
    const Options& o = window.options;

    player::Settings settings;
    {
        FILE* f = nullptr;
        if (!_wfopen_s(&f, (o.data + L"\\settings.txt").c_str(), L"rb") && f)
        {
            std::string data(65536, 0);
            data.resize(fread(data.data(), 1, data.size(), f));
            fclose(f);
            settings = player::ReadSettings(data);
        }
    }

    WNDCLASSEXW type { sizeof(type) };
    type.lpfnWndProc = Procedure;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    type.lpszClassName = L"F5LowPlayer";
    type.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1)); // f5player.rc
    RegisterClassExW(&type);

    // first size: 1280x720 dp in the middle of the primary monitor's work area; a test window small in a corner
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const double scale = GetDpiForSystem() / 96.0;
    int width = (std::min)(int(1280 * scale), int(work.right - work.left)), height = (std::min)(int(720 * scale), int(work.bottom - work.top));
    int x = work.left + (work.right - work.left - width) / 2, y = work.top + (work.bottom - work.top - height) / 2;
    if (o.test)
        width = 960, height = 540, x = work.right - width - 20, y = work.bottom - height - 20;

    const HWND hwnd = CreateWindowExW(o.test ? WS_EX_NOACTIVATE : 0, type.lpszClassName, Wide(text::AppName).c_str(), WS_OVERLAPPEDWINDOW, x, y,
                                      width, height, nullptr, nullptr, instance, &window);
    if (!hwnd)
        return 1;
    const DWM_WINDOW_CORNER_PREFERENCE round = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &round, sizeof(round));
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DragAcceptFiles(hwnd, TRUE); // WM_DROPFILES, should the drop target below not register
    window.dropTarget = MakeDropTarget(
        [&window](const std::wstring& file) { window.Send([f = Utf8(file)](Presenter& p) { p.Open(f); }); },
        // a dragged link: nothing but a link is taken from text
        [&window](const std::wstring& text) {
            window.Send([t = player::CleanText(Utf8(text))](Presenter& p) {
                if (player::Classify(t).kind != player::Given::Other)
                    p.Open(t);
            });
        });
    RegisterDragDrop(hwnd, window.dropTarget.Get());

    window.presenter = std::make_unique<Presenter>(hwnd, o, settings);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT client;
    GetClientRect(hwnd, &client);
    const float dpi = GetDpiForWindow(hwnd) / 96.0f;
    window.Send([=](Presenter& p) {
        p.SetScale(dpi);
        p.Resize(client.right, client.bottom);
    });
    window.Screen();

    if (o.test)
    {
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    else if (settings.placed)
    {
        WINDOWPLACEMENT place { sizeof(place) };
        place.rcNormalPosition = { settings.x, settings.y, settings.x + settings.width, settings.y + settings.height };
        place.showCmd = settings.maximised ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        if (MonitorFromRect(&place.rcNormalPosition, MONITOR_DEFAULTTONULL))
            SetWindowPlacement(hwnd, &place);
        else
            ShowWindow(hwnd, SW_SHOW); // that monitor is gone
    }
    else
        ShowWindow(hwnd, SW_SHOW);
    SetTimer(hwnd, 1, 500, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    window.Finish();
    window.dropTarget.Reset();
    if (SUCCEEDED(ole))
        OleUninitialize();
    if (SUCCEEDED(com))
        CoUninitialize();
    return 0;
}
