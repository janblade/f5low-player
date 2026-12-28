#include "Twitch.h"
#include "youtube/Internal.h"
#include "youtube/Json.h"

#include <wincrypt.h>

#include <algorithm>
#include <fstream>

namespace twitch
{
using namespace winrt::Windows::Data::Json;
using namespace youtube;

namespace
{
constexpr const char* kOdd = "Twitch sent an answer the player does not understand. Try again later.";
constexpr const char* kScope = "user:read:follows";

JsonObject Read(const Answer& a)
{
    JsonObject root { nullptr };
    if (a.body.size() > 1u << 20 || !Shallow(a.body) || !JsonObject::TryParse(winrt::to_hstring(a.body), root))
        throw std::runtime_error(kOdd);
    return root;
}

bool Plain(const std::string& s, size_t most, const char* more = "")
{
    return !s.empty() && s.size() <= most && std::all_of(s.begin(), s.end(), [&](unsigned char c) { return isalnum(c) || (c && strchr(more, c)); });
}
std::string Word(const JsonObject& o, const wchar_t* key, size_t most, const char* more = "")
{
    const std::string s = winrt::to_string(Text(o, key));
    return Plain(s, most, more) ? s : std::string();
}
bool Login(const std::string& s) { return Plain(s, 25, "_"); }

std::string Encoded(const std::string& s)
{
    std::string out;
    char hex[4];
    for (const unsigned char c : s)
        if (isalnum(c))
            out += static_cast<char>(c);
        else
            snprintf(hex, sizeof(hex), "%%%02X", c), out += hex;
    return out;
}

void Refused(const Answer& a)
{
    if (a.status == 429)
        throw std::runtime_error("Twitch asks the player to wait. Try again in a minute.");
    if (a.status >= 500)
        throw std::runtime_error("Twitch is busy. Try again later.");
}

bool Id(const std::string& s) { return Plain(s, 20) && s.find_first_not_of("0123456789") == std::string::npos; }

// The objects in the answer's "data"; what else is in there is left out
template <typename Work> void Each(const Answer& a, Work work)
{
    try
    {
        const IJsonValue data = Get(Read(a), L"data", JsonValueType::Array);
        if (!data)
            throw std::runtime_error(kOdd);
        for (const IJsonValue& v : data.GetArray())
            if (v.ValueType() == JsonValueType::Object)
                work(v.GetObject());
    }
    catch (const winrt::hresult_error&)
    {
        throw std::runtime_error(kOdd);
    }
}

double Seconds(const std::string& s) // "3h8m33s"; 0: something else
{
    double all = 0, number = 0;
    int digits = 0;
    const char* unit = "hms";
    for (const char c : s)
        if (isdigit(static_cast<unsigned char>(c)) && ++digits <= 4)
            number = number * 10 + (c - '0');
        else if (const char* at = c && digits > 0 && digits <= 4 ? strchr(unit, c) : nullptr)
            all += number * (c == 'h' ? 3600 : c == 'm' ? 60 : 1), number = 0, digits = 0, unit = at + 1;
        else
            return 0;
    return digits ? 0 : all;
}

std::string Day(const std::string& s) // of "2026-12-28T10:11:12Z"
{
    if (s.size() < 10)
        return {};
    for (int k = 0; k < 10; ++k)
        if (k == 4 || k == 7 ? s[k] != '-' : !isdigit(static_cast<unsigned char>(s[k])))
            return {};
    return s.substr(0, 10);
}
} // namespace

Code Service::Begin(const std::atomic<bool>& cancel) const
{
    const Answer a = call({ "https://id.twitch.tv/oauth2/device", "", std::string("client_id=") + clientId + "&scopes=" + Encoded(kScope) }, clientId, cancel);
    Refused(a);
    if (a.status != 200)
        throw std::runtime_error("Twitch does not let the player connect right now.");
    const JsonObject root = Read(a);
    Code code;
    code.device = Word(root, L"device_code", 200, "-_");
    code.user = Word(root, L"user_code", 16, "-");
    code.page = winrt::to_string(Text(root, L"verification_uri"));
    code.seconds = (std::min)(Number(root, L"expires_in"), 3600.0);
    code.interval = std::clamp(Number(root, L"interval"), 5.0, 60.0);
    std::string host, rest;
    // the browser is sent to Twitch's page and to no other
    if (code.device.empty() || code.user.empty() || code.seconds < 30 || !SplitHttps(code.page, host, rest) || host != "www.twitch.tv" ||
        !(rest == "/activate" || rest.starts_with("/activate?")) || !std::all_of(rest.begin(), rest.end(), [](unsigned char c) { return isalnum(c) || strchr("/?&=-_%.", c); }))
        throw std::runtime_error(kOdd);
    return code;
}

namespace
{
Key Keys(const Answer& a)
{
    const JsonObject root = Read(a);
    Key key;
    key.access = Word(root, L"access_token", 200, "-_");
    key.refresh = Word(root, L"refresh_token", 200, "-_");
    if (key.access.empty() || key.refresh.empty())
        throw std::runtime_error(kOdd);
    return key;
}

} // namespace

bool Service::Validate(Key& key, const std::atomic<bool>& cancel) const
{
    const Answer a = call({ "https://id.twitch.tv/oauth2/validate", key.access, "" }, clientId, cancel);
    Refused(a);
    if (a.status == 401)
        return false;
    if (a.status != 200)
        throw std::runtime_error(kOdd);
    const JsonObject root = Read(a);
    key.login = winrt::to_string(Text(root, L"login"));
    key.id = Word(root, L"user_id", 20);
    if (!Login(key.login) || key.id.empty() || winrt::to_string(Text(root, L"client_id")) != clientId)
        throw std::runtime_error(kOdd);
    // a key that can do more than the player says is not kept
    const IJsonValue scopes = Get(root, L"scopes", JsonValueType::Array);
    if (!scopes || scopes.GetArray().Size() != 1 || scopes.GetArray().GetAt(0).ValueType() != JsonValueType::String ||
        winrt::to_string(scopes.GetArray().GetStringAt(0)) != kScope)
        throw std::runtime_error(kOdd);
    return true;
}

Said Service::Ask(const Code& code, Key& key, const std::atomic<bool>& cancel) const
{
    const Answer a = call({ "https://id.twitch.tv/oauth2/token", "",
                            std::string("client_id=") + clientId + "&scopes=" + Encoded(kScope) + "&device_code=" + Encoded(code.device) +
                                "&grant_type=" + Encoded("urn:ietf:params:oauth:grant-type:device_code") }, clientId, cancel);
    if (a.status == 429 || a.status >= 500) // it asks again anyway
        return Said::Waiting;
    if (a.status != 200)
        // only "pending" is documented; everything else ends this code
    {
        const std::string why = winrt::to_string(Text(Read(a), L"message"));
        return why == "authorization_pending" ? Said::Waiting : why == "slow_down" ? Said::Slower : Said::No;
    }
    key = Keys(a);
    return Said::Yes;
}

bool Service::Renew(Key& key, const std::atomic<bool>& cancel) const
{
    const Answer a = call({ "https://id.twitch.tv/oauth2/token", "",
                            std::string("client_id=") + clientId + "&grant_type=refresh_token&refresh_token=" + Encoded(key.refresh) }, clientId, cancel);
    Refused(a);
    if (a.status == 400 || a.status == 401)
        return false;
    if (a.status != 200)
        throw std::runtime_error(kOdd);
    const Key fresh = Keys(a);
    key.access = fresh.access, key.refresh = fresh.refresh;
    return true;
}

bool Service::Live(const Key& key, std::vector<Found>& found, const std::atomic<bool>& cancel) const
{
    const Answer a = call({ "https://api.twitch.tv/helix/streams/followed?first=" + std::to_string(kListed) + "&user_id=" + Encoded(key.id), key.access, "" }, clientId, cancel);
    Refused(a);
    if (a.status == 401)
        return false;
    if (a.status != 200)
        throw std::runtime_error("Twitch did not hand out the list.");
    found.clear();
    Each(a, [&](const JsonObject& o) {
        const std::string login = winrt::to_string(Text(o, L"user_login"));
        const std::string name = Title(Text(o, L"user_name")), title = Title(Text(o, L"title"));
        const std::string link = "https://www.twitch.tv/" + login;
        if (found.size() < kListed && Login(login) && PageLink(link) == link)
            found.push_back({ link, name.empty() ? login : name, title, 0, true });
    });
    return true;
}

bool Service::Search(const Key& key, const std::string& words, std::vector<Entry>& found, const std::atomic<bool>& cancel) const
{
    const Answer games = call({ "https://api.twitch.tv/helix/search/categories?first=3&query=" + Encoded(words), key.access, "" }, clientId, cancel);
    Refused(games);
    if (games.status == 401)
        return false;
    const Answer channels = call({ "https://api.twitch.tv/helix/search/channels?first=10&query=" + Encoded(words), key.access, "" }, clientId, cancel);
    Refused(channels);
    if (channels.status == 401)
        return false;
    if (games.status != 200 || channels.status != 200)
        throw std::runtime_error("Twitch did not hand out the list.");
    found.clear();
    const std::wstring start(winrt::to_hstring(words));
    Each(games, [&](const JsonObject& o) {
        const std::wstring name = Text(o, L"name");
        const std::string id = winrt::to_string(Text(o, L"id")), shown = Title(name);
        // Twitch also finds other spellings, and words inside the name: more than the window says
        if (found.size() < 3 && Id(id) && !shown.empty() && !start.empty() && name.size() >= start.size() &&
            CompareStringOrdinal(name.c_str(), static_cast<int>(start.size()), start.c_str(), static_cast<int>(start.size()), TRUE) == CSTR_EQUAL)
            found.push_back({ Entry::Game, id, shown });
    });
    Each(channels, [&](const JsonObject& o) {
        const std::string login = winrt::to_string(Text(o, L"broadcaster_login")), id = winrt::to_string(Text(o, L"id"));
        const std::string name = Title(Text(o, L"display_name")), link = "https://www.twitch.tv/" + login;
        const IJsonValue live = Get(o, L"is_live", JsonValueType::Boolean);
        if (found.size() + 2 > kListed || !Id(id) || !Login(login) || PageLink(link) != link)
            return;
        if (live && live.GetBoolean())
            found.push_back({ Entry::Live, id, name.empty() ? login : name, Title(Text(o, L"title")), "", 0, link });
        found.push_back({ Entry::Channel, id, name.empty() ? login : name });
    });
    return true;
}

bool Service::Videos(const Key& key, bool ofGame, const std::string& id, std::vector<Entry>& found, const std::atomic<bool>& cancel) const
{
    if (!Id(id))
        throw std::runtime_error(kOdd);
    const Answer a = call({ "https://api.twitch.tv/helix/videos?first=" + std::to_string(kListed) + (ofGame ? "&sort=views&period=week&game_id=" : "&sort=time&type=all&user_id=") + id,
                            key.access, "" }, clientId, cancel);
    Refused(a);
    if (a.status == 401)
        return false;
    if (a.status != 200 && a.status != 404) // 404: Twitch has nothing under that game
        throw std::runtime_error("Twitch did not hand out the list.");
    found.clear();
    if (a.status == 404)
        return true;
    Each(a, [&](const JsonObject& o) {
        const std::string link = "https://www.twitch.tv/videos/" + winrt::to_string(Text(o, L"id")), title = Title(Text(o, L"title"));
        if (found.size() < kListed && PageLink(link) == link)
            found.push_back({ Entry::Video, "", title.empty() ? "Twitch" : title, Title(Text(o, L"user_name")), Day(winrt::to_string(Text(o, L"created_at"))),
                              Seconds(winrt::to_string(Text(o, L"duration"))), link });
    });
    return true;
}

void Service::Revoke(const Key& key, const std::atomic<bool>& cancel) const
{
    const Answer a = call({ "https://id.twitch.tv/oauth2/revoke", "", std::string("client_id=") + clientId + "&token=" + Encoded(key.access) }, clientId, cancel);
    if (a.status != 200 && a.status != 400) // 400: it was not good any more
        throw std::runtime_error(kOdd);
}

// --- the file

void Save(const std::filesystem::path& file, const Key& key)
{
    std::string plain = key.access + "\n" + key.refresh + "\n" + key.login + "\n" + key.id;
    DATA_BLOB in { static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(plain.data()) }, out {};
    const BOOL ok = CryptProtectData(&in, L"F5Low Player: Twitch", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out);
    SecureZeroMemory(plain.data(), plain.size());
    if (!ok)
        throw std::runtime_error("Windows could not keep the connection to Twitch.");
    const std::filesystem::path fresh = file.wstring() + L".new";
    bool written = false;
    {
        std::ofstream f(fresh, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(out.pbData), out.cbData);
        f.flush();
        written = f.good();
    }
    LocalFree(out.pbData);
    if (!written || !MoveFileExW(fresh.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileW(fresh.c_str());
        throw std::runtime_error("Windows could not keep the connection to Twitch.");
    }
}

bool Delete(const std::filesystem::path& file)
{
    bool gone = true;
    for (const std::filesystem::path& f : { file, std::filesystem::path(file.wstring() + L".new") })
    {
        std::error_code none;
        for (int tries = 0; std::filesystem::exists(f, none) && !DeleteFileW(f.c_str()) && tries < 5; ++tries)
            Sleep(20); // somebody reads it: a virus scanner
        if (std::filesystem::exists(f, none))
        {
            std::ofstream(f, std::ios::binary | std::ios::trunc); // at least nothing in it
            gone = gone && std::filesystem::file_size(f, none) == 0;
        }
    }
    return gone;
}

Key Load(const std::filesystem::path& file)
{
    std::ifstream f(file, std::ios::binary);
    std::string data(4096, 0);
    f.read(data.data(), data.size());
    data.resize(static_cast<size_t>((std::max)(f.gcount(), std::streamsize(0))));
    if (data.empty())
        return {};
    DATA_BLOB in { static_cast<DWORD>(data.size()), reinterpret_cast<BYTE*>(data.data()) }, out {};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return {};
    std::string plain(reinterpret_cast<const char*>(out.pbData), out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    Key key;
    std::string* const parts[] = { &key.access, &key.refresh, &key.login, &key.id };
    size_t at = 0;
    for (const char c : plain)
        if (c == '\n')
            ++at;
        else if (at < 4)
            *parts[at] += c;
    SecureZeroMemory(plain.data(), plain.size());
    if (at != 3 || !Plain(key.access, 200, "-_") || !Plain(key.refresh, 200, "-_") || !Login(key.login) || !Plain(key.id, 20))
        return {};
    return key;
}

Answer Http(const Request& request, const char* clientId, const std::atomic<bool>& cancel)
{
    std::string host, rest;
    if (!SplitHttps(request.url, host, rest) || (host != "id.twitch.tv" && host != "api.twitch.tv")) // the key goes nowhere else
        throw std::runtime_error("Twitch did not answer. Check the internet connection.");
    std::string headers = std::string("Client-Id: ") + clientId;
    if (!request.key.empty())
        headers += (request.url.ends_with("/oauth2/validate") ? "\r\nAuthorization: OAuth " : "\r\nAuthorization: Bearer ") + request.key;
    if (!request.form.empty())
        headers += "\r\nContent-Type: application/x-www-form-urlencoded";
    Answer a;
    try
    {
        a.status = HttpAsk(request.url, headers, request.form, [&](const char* bytes, size_t size) {
            if (a.body.size() + size > 1u << 20)
                throw std::runtime_error(kOdd);
            a.body.append(bytes, size);
        }, cancel);
    }
    catch (const Cancelled&)
    {
        throw;
    }
    catch (const std::exception&)
    {
        throw std::runtime_error("Twitch did not answer. Check the internet connection.");
    }
    return a;
}
} // namespace twitch
