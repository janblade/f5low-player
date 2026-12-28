// The add-on's folder: yt-dlp.exe, deno.exe, versions.txt, and tmp\ for what is being worked on. A new file is complete
// and checked in tmp\ before it is renamed over the old one, so a failure at any point leaves what worked before.
#include "Internal.h"

#include <bcrypt.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <algorithm>
#include <fstream>
#include <memory>
#include <sstream>

namespace fs = std::filesystem;

namespace youtube
{
namespace
{
// Pinned: a newer Deno comes with a newer player
constexpr const char* kDenoVersion = "2.9.10";
constexpr const char* kDenoZipSha = "a450f28de01bcad49005eb4a1963883e871c19a0a1f642292882e5d079f3482d";
constexpr const char* kDenoExeSha = "428008ea031e5de664a50d321e1f628bde45d6d40d333e861868b1af412340b2";
constexpr const wchar_t* kDenoSigner = L"Deno Land Inc.";
constexpr const char* kYtDlp = "https://github.com/yt-dlp/yt-dlp/releases/";
constexpr uint64_t kYtDlpBytes = 23700000, kDenoBytes = 44200000; // about, for the question and the progress bar
constexpr const char* kBad = "The downloaded file is not what it should be, so it was not installed. Try again later.";

struct Sha256
{
    BCRYPT_HASH_HANDLE hash = nullptr;
    Sha256()
    {
        if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0) < 0)
            throw std::runtime_error("Windows cannot compute a checksum.");
    }
    ~Sha256() { BCryptDestroyHash(hash); }
    void Add(const char* data, size_t size) { BCryptHashData(hash, (PUCHAR) data, (ULONG) size, 0); }
    std::string Hex()
    {
        unsigned char digest[32] {};
        if (BCryptFinishHash(hash, digest, sizeof(digest), 0) < 0)
            return {};
        std::string out;
        for (const unsigned char byte : digest)
            (out += "0123456789abcdef"[byte >> 4]) += "0123456789abcdef"[byte & 15];
        return out;
    }
};

struct Versions
{
    std::string ytdlp, ytdlpSha, deno;
};

// "2026.12.12" or "2026.12.12.1"; also keeps a tag from becoming part of an address it should not
bool IsVersion(const std::string& v)
{
    return !v.empty() && v.size() <= 24 && v.front() != '.' && v.back() != '.' && v.find("..") == std::string::npos &&
           std::all_of(v.begin(), v.end(), [](char c) { return (c >= '0' && c <= '9') || c == '.'; });
}

bool Older(const std::string& a, const std::string& b)
{
    const auto parts = [](const std::string& v)
    {
        std::vector<unsigned long long> out;
        std::istringstream in(v);
        for (std::string part; std::getline(in, part, '.');)
            out.push_back(strtoull(part.c_str(), nullptr, 10));
        return out;
    };
    return parts(a) < parts(b);
}

Versions ReadVersions(const fs::path& folder)
{
    Versions v;
    std::ifstream in(folder / L"versions.txt");
    for (std::string line; std::getline(in, line) && line.size() < 200;)
    {
        std::istringstream words(line);
        std::string name, version, sha;
        words >> name >> version >> sha;
        if (!IsVersion(version))
            continue;
        if (name == "yt-dlp")
            v.ytdlp = version, v.ytdlpSha = sha;
        else if (name == "deno")
            v.deno = version;
    }
    return v;
}

void MoveOver(const fs::path& from, const fs::path& to)
{
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("A file of the link add-on is in use or cannot be replaced. Close other players and try again.");
}

// Follows redirects by hand: every address on the way has to be GitHub's
void Download(const Hop& hop, std::string url, uint64_t cap, const Sink& sink, const std::atomic<bool>& cancel)
{
    uint64_t got = 0;
    for (int i = 0; i < 5; ++i)
    {
        if (cancel)
            throw Cancelled();
        std::string host, rest;
        if (!SplitHttps(url, host, rest) || (host != "github.com" && host != "release-assets.githubusercontent.com" &&
                                             host != "objects.githubusercontent.com"))
            break;
        url = hop(
            url,
            [&](const char* data, size_t size)
            {
                if (cancel)
                    throw Cancelled();
                if ((got += size) > cap)
                    throw std::runtime_error(kBad);
                sink(data, size);
            },
            cancel);
        if (url.empty())
            return;
    }
    throw std::runtime_error("The download was sent to an unexpected place and was stopped.");
}

// Into a file, with its checksum on the way
std::string DownloadFile(const Hop& hop, const std::string& url, const fs::path& file, const std::function<void(size_t)>& count,
                         const std::atomic<bool>& cancel)
{
    std::ofstream out(file, std::ios::binary);
    Sha256 sha;
    Download(
        hop, url, 150u << 20,
        [&](const char* data, size_t size)
        {
            out.write(data, size);
            sha.Add(data, size);
            count(size);
        },
        cancel);
    out.close();
    if (!out)
        throw std::runtime_error("The download could not be written. Is the disk full?");
    return sha.Hex();
}
} // namespace

std::string Sha256File(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return {};
    Sha256 sha;
    std::vector<char> buffer(1 << 20);
    while (in.read(buffer.data(), buffer.size()), in.gcount() > 0)
        sha.Add(buffer.data(), (size_t) in.gcount());
    return in.bad() ? std::string() : sha.Hex();
}

bool SignedBy(const fs::path& file, const wchar_t* signer)
{
    WINTRUST_FILE_INFO info { sizeof(info), file.c_str() };
    WINTRUST_DATA data { sizeof(data) };
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &info;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    bool ok = false;
    if (WinVerifyTrust((HWND) INVALID_HANDLE_VALUE, &action, &data) == ERROR_SUCCESS)
        if (auto* provider = WTHelperProvDataFromStateData(data.hWVTStateData))
            if (auto* first = WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0); first && first->csCertChain > 0)
            {
                wchar_t name[256] {};
                CertGetNameStringW(first->pasCertChain[0].pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256);
                ok = wcscmp(name, signer) == 0;
            }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust((HWND) INVALID_HANDLE_VALUE, &action, &data);
    return ok;
}

Supply Real()
{
    return { HttpHop, kDenoVersion, kDenoZipSha, kDenoExeSha,
             [](const fs::path& file) { return SignedBy(file, kDenoSigner); } };
}

AddOn State(const fs::path& folder)
{
    const Versions v = ReadVersions(folder);
    std::error_code ec;
    AddOn a;
    if (fs::is_regular_file(folder / L"yt-dlp.exe", ec))
        a.ytdlp = v.ytdlp;
    if (fs::is_regular_file(folder / L"deno.exe", ec))
        a.deno = v.deno;
    const bool ytdlp = !a.ytdlp.empty(), deno = a.deno == kDenoVersion;
    a.installed = ytdlp && deno;
    a.downloadBytes = (ytdlp ? 0 : kYtDlpBytes) + (deno ? 0 : kDenoBytes);
    return a;
}

void InstallFrom(const Supply& supply, const fs::path& folder, const std::function<void(const char*, double)>& progress,
                 const std::atomic<bool>& cancel)
{
    if (cancel)
        throw Cancelled();
    try
    {
        const fs::path home = fs::absolute(folder);
        fs::create_directories(home);
        const TempDir work(home);
        const Versions had = ReadVersions(home);
        const fs::path ytdlp = home / L"yt-dlp.exe", deno = home / L"deno.exe";
        std::error_code ec;

        // The newest release's tag, from where "latest" points; then both files of that one release
        std::string host, rest;
        const std::string latest = std::string(kYtDlp) + "latest/download/SHA2-256SUMS",
                          from = std::string(kYtDlp) + "download/";
        const std::string at = supply.hop(latest, [](const char*, size_t) {}, cancel);
        std::string tag = at.rfind(from, 0) == 0 ? at.substr(from.size()) : "";
        tag.resize(std::min(tag.find('/'), tag.size()));
        if (!IsVersion(tag) || at != from + tag + "/SHA2-256SUMS")
            throw std::runtime_error("The newest version of yt-dlp could not be found. Try again later.");

        const bool whole = fs::is_regular_file(ytdlp, ec) && !had.ytdlpSha.empty() && Sha256File(ytdlp) == had.ytdlpSha;
        const bool older = fs::is_regular_file(ytdlp, ec) && !had.ytdlp.empty() && Older(tag, had.ytdlp); // never go back
        const bool needYtDlp = !older && !(whole && tag == had.ytdlp);
        const bool needDeno = Sha256File(deno) != supply.denoExeSha;

        const uint64_t total = (needYtDlp ? kYtDlpBytes : 0) + (needDeno ? kDenoBytes : 0);
        uint64_t done = 0;
        const auto count = [&](const char* what)
        {
            return [&, what](size_t size)
            {
                done += size;
                if (progress)
                    progress(what, std::min(1.0, (double) done / total));
            };
        };

        std::string ytdlpSha = had.ytdlpSha, version = had.ytdlp;
        const fs::path newYtDlp = work.path / L"yt-dlp.exe.part", zip = work.path / L"deno.zip.part";
        if (needYtDlp)
        {
            std::string sums;
            Download(supply.hop, at, 1 << 16, [&](const char* data, size_t size) { sums.append(data, size); }, cancel);
            std::istringstream lines(sums);
            std::string expected;
            for (std::string line; std::getline(lines, line);)
            {
                std::istringstream words(line);
                std::string sha, name;
                words >> sha >> name;
                if (name == "yt-dlp.exe" || name == "*yt-dlp.exe")
                    expected = sha;
            }
            ytdlpSha = DownloadFile(supply.hop, from + tag + "/yt-dlp.exe", newYtDlp, count("yt-dlp"), cancel);
            if (expected.size() != 64 || ytdlpSha != expected)
                throw std::runtime_error(kBad);
            version = tag;
        }

        const fs::path unzipped = work.path / L"unzip" / L"deno.exe";
        if (needDeno)
        {
            const std::string url = "https://github.com/denoland/deno/releases/download/v" + supply.denoVersion +
                                    "/deno-x86_64-pc-windows-msvc.zip";
            if (DownloadFile(supply.hop, url, zip, count("Deno"), cancel) != supply.denoZipSha)
                throw std::runtime_error(kBad);
            // Windows' own tar, the one member by name, into a folder that is new and empty. Relative names: the
            // folder's may hold characters that tar's command line would lose
            fs::create_directory(work.path / L"unzip");
            wchar_t system[MAX_PATH];
            if (!GetSystemDirectoryW(system, MAX_PATH))
                throw std::runtime_error("Deno could not be unpacked.");
            const RunResult tar = Run(fs::path(system) / L"tar.exe",
                                      { L"-xf", L"deno.zip.part", L"-C", L"unzip", L"deno.exe" }, work.path, work.path,
                                      120000, 1 << 16, cancel);
            if (tar.code != 0 || !fs::is_regular_file(unzipped, ec))
                throw std::runtime_error("Deno could not be unpacked.");
            if (Sha256File(unzipped) != supply.denoExeSha || !supply.denoSigned(unzipped))
                throw std::runtime_error(kBad);
        }

        if (cancel)
            throw Cancelled();
        // Everything is checked; only now does anything installed change
        if (needYtDlp)
            MoveOver(newYtDlp, ytdlp);
        if (needDeno)
            MoveOver(unzipped, deno);
        const fs::path list = work.path / L"versions.txt";
        {
            std::ofstream out(list);
            if (!version.empty())
                out << "yt-dlp " << version << ' ' << ytdlpSha << '\n';
            out << "deno " << supply.denoVersion << '\n';
            out.close();
            if (!out)
                throw std::runtime_error("The add-on's version list could not be written.");
        }
        MoveOver(list, home / L"versions.txt");
    }
    catch (const fs::filesystem_error&)
    {
        throw std::runtime_error("The link add-on's folder cannot be written to.");
    }
}

void Install(const fs::path& folder, const std::function<void(const char* what, double share)>& progress,
             const std::atomic<bool>& cancel)
{
    InstallFrom(Real(), folder, progress, cancel);
}

void Remove(const fs::path& folder)
{
    std::error_code ec, failed;
    for (const wchar_t* name : { L"versions.txt", L"yt-dlp.exe", L"deno.exe" })
    {
        for (int tries = 0; !fs::remove(folder / name, ec) && ec && tries < 40; ++tries)
            Sleep(50); // a list that was just cancelled still runs it
        if (ec)
            failed = ec;
    }
    fs::remove_all(folder / L"tmp", ec);
    fs::remove(folder, ec); // only if nothing else is in it
    if (failed)
        throw std::runtime_error("The link add-on is in use and could not be removed completely.");
}
} // namespace youtube
