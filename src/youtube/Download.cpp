// One https request with WinHTTP, asynchronous so that a cancel does not wait for a server.
#include "Internal.h"

#include <winhttp.h>

#include <memory>

namespace youtube
{
namespace
{
constexpr const char* kNoConnection = "The download failed. Check the internet connection and try again.";

// On the heap: the callback writes into it, and if WinHTTP never says it is done with the request, it stays
struct Request
{
    HINTERNET session = nullptr, connect = nullptr, handle = nullptr;
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr), closed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<bool> failed = false;
    std::atomic<DWORD> read = 0;
    char buffer[65536];

    static void CALLBACK Status(HINTERNET, DWORD_PTR context, DWORD status, void*, DWORD length)
    {
        auto* r = reinterpret_cast<Request*>(context);
        if (!r)
            return;
        if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING)
        {
            SetEvent(r->closed);
            return;
        }
        // the completions only: progress notifications come too
        if (status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE)
            r->read = length;
        else if (status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR)
            r->failed = true;
        else if (status != WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE && status != WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE)
            return;
        SetEvent(r->done);
    }

    // The answer to the call just made (`started`: what it returned)
    void Wait(BOOL started, const std::atomic<bool>& cancel)
    {
        if (!started)
            throw std::runtime_error(kNoConnection);
        for (const ULONGLONG until = GetTickCount64() + 30000;;)
        {
            const bool signalled = WaitForSingleObject(done, 100) == WAIT_OBJECT_0;
            if (cancel)
                throw Cancelled();
            if (signalled)
                break;
            if (GetTickCount64() > until)
                throw std::runtime_error(kNoConnection);
        }
        if (failed)
            throw std::runtime_error(kNoConnection);
    }

    static void Destroy(Request* r)
    {
        if (r->handle)
        {
            WinHttpCloseHandle(r->handle);
            if (WaitForSingleObject(r->closed, 5000) != WAIT_OBJECT_0)
                return;
        }
        if (r->connect)
            WinHttpCloseHandle(r->connect);
        if (r->session)
            WinHttpCloseHandle(r->session);
        CloseHandle(r->done);
        CloseHandle(r->closed);
        delete r;
    }
};

std::wstring Wide(const std::string& ascii) { return std::wstring(ascii.begin(), ascii.end()); }
} // namespace

std::string HttpHop(const std::string& url, const Sink& sink, const std::atomic<bool>& cancel)
{
    // another port than https's own: only a link to a file has one, the add-on's addresses are checked before
    std::string host, rest, plain = url, port;
    if (const size_t colon = url.find(':', 8), slash = url.find('/', 8); colon < slash && slash != std::string::npos)
    {
        port = url.substr(colon, slash - colon);
        plain.erase(colon, port.size());
        if (port.size() < 2 || port.size() > 6 || port.find_first_not_of("0123456789", 1) != std::string::npos || std::stoi(port.substr(1)) > 65535)
            throw std::runtime_error(kNoConnection);
    }
    if (!SplitHttps(plain, host, rest))
        throw std::runtime_error(kNoConnection);
    if (cancel)
        throw Cancelled();
    const std::unique_ptr<Request, decltype(&Request::Destroy)> r(new Request, &Request::Destroy);
    r->session = WinHttpOpen(L"F5LowPlayer", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS,
                             WINHTTP_FLAG_ASYNC);
    if (r->session)
        r->connect = WinHttpConnect(r->session, Wide(host).c_str(), port.empty() ? INTERNET_DEFAULT_HTTPS_PORT : (INTERNET_PORT) std::stoi(port.substr(1)), 0);
    if (r->connect)
        r->handle = WinHttpOpenRequest(r->connect, L"GET", Wide(rest).c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_ESCAPE_DISABLE);
    // redirects are ours to follow; no cookies, no sign-in
    DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    auto context = reinterpret_cast<DWORD_PTR>(r.get());
    if (!r->handle || !WinHttpSetOption(r->handle, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off)) ||
        !WinHttpSetOption(r->handle, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)) ||
        WinHttpSetStatusCallback(r->handle, Request::Status, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) ==
            WINHTTP_INVALID_STATUS_CALLBACK)
    {
        if (r->handle) // no callback set: nothing to wait for when closing
            WinHttpCloseHandle(r->handle);
        r->handle = nullptr;
        throw std::runtime_error(kNoConnection);
    }
    r->Wait(WinHttpSendRequest(r->handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, context), cancel);
    r->Wait(WinHttpReceiveResponse(r->handle, nullptr), cancel);

    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(r->handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                             &status, &size, WINHTTP_NO_HEADER_INDEX))
        throw std::runtime_error(kNoConnection);
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)
    {
        wchar_t location[8192];
        size = sizeof(location);
        if (!WinHttpQueryHeaders(r->handle, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, location, &size,
                                 WINHTTP_NO_HEADER_INDEX))
            throw std::runtime_error(kNoConnection);
        std::string next;
        for (const wchar_t* c = location; *c; ++c)
            next += *c > 32 && *c < 127 ? (char) *c : ' '; // a space is refused by SplitHttps
        if (next.rfind("/", 0) == 0 && next.rfind("//", 0) != 0)
            next = "https://" + host + port + next;
        if (next.empty())
            throw std::runtime_error(kNoConnection);
        return next;
    }
    if (status != 200)
        throw std::runtime_error("The download was refused (HTTP " + std::to_string(status) + "). Try again later.");
    for (;;)
    {
        r->Wait(WinHttpReadData(r->handle, r->buffer, sizeof(r->buffer), nullptr), cancel);
        if (r->read == 0)
            return {};
        sink(r->buffer, r->read);
    }
}
} // namespace youtube
