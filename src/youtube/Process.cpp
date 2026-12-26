// A child process that cannot outlive the call, say more than it may, or see more than it needs.
#include "Internal.h"

#include <algorithm>
#include <chrono>
#include <memory>

namespace youtube
{
namespace
{
struct Handle
{
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE handle) : h(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}
    ~Handle() { Close(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    void Close()
    {
        if (h)
            CloseHandle(h);
        h = nullptr;
    }
};

// The quoting that CommandLineToArgvW and the C runtime undo
void Append(std::wstring& line, const std::wstring& arg)
{
    if (!line.empty())
        line += L' ';
    line += L'"';
    size_t slashes = 0;
    for (const wchar_t c : arg)
    {
        if (c == L'"')
            line.append(slashes + 1, L'\\'); // the ones before it, twice, and one for the quote
        slashes = c == L'\\' ? slashes + 1 : 0;
        line += c;
    }
    line.append(slashes, L'\\');
    line += L'"';
}

// What is in the pipe now, at most 64 KB of it
size_t Drain(HANDLE pipe, std::string& into)
{
    char buffer[65536];
    DWORD there = 0, got = 0;
    if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &there, nullptr) || there == 0 ||
        !ReadFile(pipe, buffer, std::min<DWORD>(there, sizeof(buffer)), &got, nullptr))
        return 0;
    into.append(buffer, got);
    return got;
}

[[noreturn]] void CannotStart() { throw std::runtime_error("The link add-on could not be started. Install it again."); }
} // namespace

TempDir::TempDir(const std::filesystem::path& addOn)
{
    // What a crash left behind; a day old, so that nothing another player is using goes
    std::error_code ec;
    for (std::filesystem::directory_iterator it(addOn / L"tmp", ec), end; !ec && it != end; it.increment(ec))
    {
        std::error_code one;
        const auto written = it->last_write_time(one);
        if (!one && written < std::filesystem::file_time_type::clock::now() - std::chrono::hours(24))
            std::filesystem::remove_all(it->path(), one);
    }
    static std::atomic<unsigned> next;
    path = addOn / L"tmp" /
           (std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(next++));
    std::filesystem::create_directories(path);
}

TempDir::~TempDir()
{
    std::error_code ec; // a file a virus scanner still holds stays; Remove takes it
    std::filesystem::remove_all(path, ec);
}

RunResult Run(const std::filesystem::path& exe, const std::vector<std::wstring>& args, const std::filesystem::path& cwd,
              const std::filesystem::path& temp, DWORD limitMs, size_t maxOut, const std::atomic<bool>& cancel)
{
    if (cancel)
        throw Cancelled();
    wchar_t windows[MAX_PATH], system[MAX_PATH];
    if (!GetSystemWindowsDirectoryW(windows, MAX_PATH) || !GetSystemDirectoryW(system, MAX_PATH))
        CannotStart();
    std::wstring environment; // names in alphabetical order, each entry ended by a zero
    for (const std::wstring& entry : { std::wstring(L"PATH=") + system, std::wstring(L"SystemRoot=") + windows,
                                       L"TEMP=" + temp.wstring() })
        environment.append(entry).push_back(0);
    std::wstring line;
    Append(line, exe.wstring());
    for (const std::wstring& arg : args)
        Append(line, arg);

    SECURITY_ATTRIBUTES inherit { sizeof(inherit), nullptr, TRUE };
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &inherit, 1 << 20))
        CannotStart();
    Handle outRead(read), outWrite(write);
    if (!CreatePipe(&read, &write, &inherit, 1 << 16))
        CannotStart();
    Handle errRead(read), errWrite(write);
    SetHandleInformation(outRead.h, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRead.h, HANDLE_FLAG_INHERIT, 0);
    Handle nothing(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr));

    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
    limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_JOB_MEMORY | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    limits.JobMemoryLimit = (SIZE_T) 2 << 30;
    if (!job.h || !nothing.h || !SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        CannotStart();

    // The child gets these three handles and no other, and is in the job from its first instruction
    HANDLE passed[] { nothing.h, outWrite.h, errWrite.h };
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 2, 0, &size);
    std::vector<char> memory(size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());
    if (!InitializeProcThreadAttributeList(attributes, 2, 0, &size))
        CannotStart();
    std::unique_ptr<_PROC_THREAD_ATTRIBUTE_LIST, decltype(&DeleteProcThreadAttributeList)> cleanup(attributes,
                                                                                                   DeleteProcThreadAttributeList);
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, passed, sizeof(passed), nullptr, nullptr) ||
        !UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job.h, sizeof(job.h), nullptr, nullptr))
        CannotStart();
    STARTUPINFOEXW start {};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = nothing.h;
    start.StartupInfo.hStdOutput = outWrite.h;
    start.StartupInfo.hStdError = errWrite.h;
    start.lpAttributeList = attributes;
    PROCESS_INFORMATION process {};
    if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, environment.data(),
                        cwd.c_str(), &start.StartupInfo, &process))
        CannotStart();
    CloseHandle(process.hThread);
    Handle child(process.hProcess);
    outWrite.Close();
    errWrite.Close();

    const auto Accounting = [&]
    {
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION a {};
        QueryInformationJobObject(job.h, JobObjectBasicAccountingInformation, &a, sizeof(a), nullptr);
        return a.ActiveProcesses;
    };
    // Everything dead, and waited for, so that the temporary folder can go
    const auto Kill = [&]
    {
        TerminateJobObject(job.h, 1);
        WaitForSingleObject(child.h, 2000);
        for (int i = 0; i < 200 && Accounting() != 0; ++i)
            Sleep(5);
    };

    RunResult result;
    const ULONGLONG until = GetTickCount64() + limitMs;
    try
    {
        for (bool exited = false;;)
        {
            size_t got = Drain(outRead.h, result.out);
            got += Drain(errRead.h, result.err);
            if (result.err.size() > 1u << 17)
                result.err.erase(0, result.err.size() - (1u << 16));
            if (result.out.size() > maxOut)
                throw std::runtime_error("The link add-on answered with far too much.");
            if (cancel)
                throw Cancelled();
            if (GetTickCount64() > until)
                throw std::runtime_error("The video service took too long to answer. Try again.");
            if (exited && got == 0)
                break;
            if (!exited && WaitForSingleObject(child.h, got ? 0 : 10) == WAIT_OBJECT_0)
            {
                exited = true;
                Kill(); // whatever it left behind would hold the pipes open
            }
        }
    }
    catch (...)
    {
        Kill();
        throw;
    }
    GetExitCodeProcess(child.h, &result.code);
    if (QueryInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits), nullptr))
        result.peakMemory = limits.PeakJobMemoryUsed;
    return result;
}
} // namespace youtube
