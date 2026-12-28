#pragma once
// What the parts of src/youtube share, and what tests/youtube_test.cpp reaches into. The player uses YouTube.h only.
#include "YouTube.h"

#include <windows.h>

namespace youtube
{
// An https address: the host in lower case, `rest` = path and query. No user, no other port, printable ASCII only.
bool SplitHttps(const std::string& url, std::string& host, std::string& rest);
bool StreamUrl(const std::string& url, Site site = Site::YouTube); // https, on a server of the service's; Other: on a public one

// yt-dlp's -J output into the video. Throws a sentence for the user; the input is not trusted. availableAt: when the
// last of the streams starts to answer, in seconds since 1970 (before that the server says 403); 0: at once.
Video ParseVideo(const std::string& json, const std::string& pageLink, const Decodes& gpu, double* availableAt = nullptr);
// Until that time has passed, at most 20 s; throws Cancelled
void WaitUntil(double availableAt, const std::atomic<bool>& cancel);
std::string ErrorSentence(const std::string& stderrText, const std::string& service = "YouTube"); // what yt-dlp's complaint means, in our words

bool ChannelId(const std::string& id);
std::vector<Found> ParseList(const std::string& json, size_t most = kListed);   // not trusted either; throws a sentence

// --- child processes

// A new folder under <addOn>\tmp, gone again with everything in it
struct TempDir
{
    std::filesystem::path path;
    explicit TempDir(const std::filesystem::path& addOn);
    ~TempDir();
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

struct RunResult
{
    DWORD code = 0;
    std::string out, err; // err: the last 64 KB
    size_t peakMemory = 0;
};

// Runs `exe` hidden in a job of its own, with an environment of SystemRoot, PATH=System32 and TEMP=temp only. Everything
// it started is dead when this returns or throws. Throws Cancelled, or a sentence (cannot start, too long, too much output).
RunResult Run(const std::filesystem::path& exe, const std::vector<std::wstring>& args, const std::filesystem::path& cwd,
              const std::filesystem::path& temp, DWORD limitMs, size_t maxOut, const std::atomic<bool>& cancel);

// yt-dlp with our fixed options, `own` behind them, and what it is asked for last, where it cannot be an option
RunResult Ask(const std::filesystem::path& folder, const std::vector<std::wstring>& own, const std::string& what, const std::atomic<bool>& cancel);

bool BotCheck(const RunResult& r); // YouTube wants to know whether a person asks

// --- downloads

using Sink = std::function<void(const char* data, size_t size)>;
// One request, no redirect followed. A 200 goes into the sink and "" comes back; a redirect gives its Location.
using Hop = std::function<std::string(const std::string& url, const Sink& sink, const std::atomic<bool>& cancel)>;
bool VideoFile(const std::string& start); // the first 12 bytes of one
std::string FileTitle(std::string link);
std::string HttpHop(const std::string& url, const Sink& sink, const std::atomic<bool>& cancel); // WinHTTP

// One request with headers of ours; a POST if form is not empty. The status, whatever it is; no redirect followed.
int HttpAsk(const std::string& url, const std::string& headers, const std::string& form, const Sink& sink, const std::atomic<bool>& cancel);

// Where Install gets things from and what it holds them against. Only tests pass anything but Real(); nothing the
// program reads at run time (settings, environment, command line) reaches this.
struct Supply
{
    Hop hop;
    std::string denoVersion, denoZipSha, denoExeSha;
    std::function<bool(const std::filesystem::path&)> denoSigned;
};
Supply Real();
void InstallFrom(const Supply& supply, const std::filesystem::path& folder,
                 const std::function<void(const char* what, double share)>& progress, const std::atomic<bool>& cancel);

bool SignedBy(const std::filesystem::path& file, const wchar_t* signer); // a valid Authenticode signature of that name
std::string Sha256File(const std::filesystem::path& file);               // lower-case hex; "": could not be read
} // namespace youtube
