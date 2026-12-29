#include "Crunchyroll.h"
#include "youtube/Internal.h"
#include "youtube/Json.h"

#include <wincrypt.h>

#include <algorithm>
#include <fstream>

namespace crunchyroll
{
using namespace winrt::Windows::Data::Json;
using namespace youtube;

namespace
{
constexpr const char* kOdd = "Crunchyroll sent an answer the player does not understand. Try again later.";
constexpr const char* kSilent = "Crunchyroll did not answer. Check the internet connection.";
constexpr const char* kNoList = "Crunchyroll did not hand out the list.";
constexpr const char* kHost = "beta-api.crunchyroll.com";
constexpr const char* kScope = "offline_access";
constexpr const char* kDeviceName = "F5Low Player";
constexpr const char* kDeviceType = "ANDROID_TV"; // the one Crunchyroll was seen to take for a sign-in with a code
constexpr const char* kKeyLetters = "-._~+/="; // what may stand in an Authorization line (RFC 6750)
constexpr size_t kKey = 4096, kBody = 4u << 20;

std::string At(const std::string& path) { return std::string("https://") + kHost + path; }

bool Plain(const std::string& s, size_t most, const char* more = "")
{
    return !s.empty() && s.size() <= most && std::all_of(s.begin(), s.end(), [&](unsigned char c) { return (c < 128 && isalnum(c)) || (c && strchr(more, c)); });
}
std::string Word(const JsonObject& o, const wchar_t* key, size_t most, const char* more = "")
{
    const std::string s = winrt::to_string(Text(o, key));
    return Plain(s, most, more) ? s : std::string();
}

JsonObject Read(const Answer& a)
{
    JsonObject root { nullptr };
    if (a.body.size() > kBody || !Shallow(a.body) || !JsonObject::TryParse(winrt::to_hstring(a.body), root))
        throw std::runtime_error(kOdd);
    return root;
}

std::string Encoded(const std::string& s)
{
    std::string out;
    char hex[4];
    for (const unsigned char c : s)
        if (c < 128 && isalnum(c))
            out += static_cast<char>(c);
        else
            snprintf(hex, sizeof(hex), "%%%02X", c), out += hex;
    return out;
}

std::string Json(std::initializer_list<std::pair<const wchar_t*, std::string>> fields)
{
    JsonObject o;
    for (const auto& [name, value] : fields)
        o.Insert(name, JsonValue::CreateStringValue(winrt::to_hstring(value)));
    return winrt::to_string(o.Stringify());
}

void Refused(const Answer& a)
{
    if (a.status == 429)
        throw std::runtime_error("Crunchyroll asks the player to wait. Try again in a minute.");
    if (a.status >= 500)
        throw std::runtime_error("Crunchyroll is busy. Try again later.");
}

// Why it says no: "authorization_pending", in "error" or in "code", there maybe behind other words and a dot
bool Says(const JsonObject& root, const std::string& what)
{
    for (const wchar_t* key : { L"error", L"code" })
    {
        const std::string why = winrt::to_string(Text(root, key));
        if (why == what || why.ends_with("." + what))
            return true;
    }
    return false;
}

std::string NewDevice() // for one sign-in, so that two of them have nothing in common
{
    unsigned char bytes[16];
    if (BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        throw std::runtime_error("Windows could not start the sign-in.");
    bytes[6] = (bytes[6] & 0x0F) | 0x40, bytes[8] = (bytes[8] & 0x3F) | 0x80;
    std::string out;
    char hex[3];
    for (int k = 0; k < 16; ++k)
    {
        if (k == 4 || k == 6 || k == 8 || k == 10)
            out += '-';
        snprintf(hex, sizeof(hex), "%02x", bytes[k]), out += hex;
    }
    return out;
}

Key Keys(const Answer& a)
{
    const JsonObject root = Read(a);
    Key key;
    key.access = Word(root, L"access_token", kKey, kKeyLetters);
    key.refresh = Word(root, L"refresh_token", kKey, kKeyLetters);
    if (key.access.empty() || key.refresh.empty())
        throw std::runtime_error(kOdd);
    return key;
}

// --- what an answer holds

JsonObject Inside(const JsonObject& o, const wchar_t* key) // null: not there
{
    const IJsonValue v = Get(o, key, JsonValueType::Object);
    return v ? v.GetObject() : JsonObject { nullptr };
}

template <typename Work> void EachIn(const JsonObject& o, const wchar_t* key, Work work)
{
    if (const IJsonValue list = Get(o, key, JsonValueType::Array))
        for (const IJsonValue& v : list.GetArray())
            if (v.ValueType() == JsonValueType::Object)
                work(v.GetObject());
}

// The objects in the answer's "data"; what else is in there is left out
template <typename Work> void Each(const Answer& a, Work work)
{
    try
    {
        const JsonObject root = Read(a);
        if (!Get(root, L"data", JsonValueType::Array))
            throw std::runtime_error(kOdd);
        EachIn(root, L"data", work);
    }
    catch (const winrt::hresult_error&)
    {
        throw std::runtime_error(kOdd);
    }
}

// Of a picture's sizes the smallest that is at least `least` pixels on that side, else the largest one; none the player would not take
std::string Pick(const JsonObject& images, std::initializer_list<const wchar_t*> names, const wchar_t* side, double least)
{
    std::string best;
    double size = 0;
    const auto look = [&](const auto& self, const IJsonValue& v, int depth) -> void {
        if (v.ValueType() == JsonValueType::Array && depth < 2) // the sizes are in a list inside a list
        {
            for (const IJsonValue& one : v.GetArray())
                self(self, one, depth + 1);
        }
        else if (v.ValueType() == JsonValueType::Object)
        {
            const JsonObject o = v.GetObject();
            const double at = Number(o, side);
            const std::string source = winrt::to_string(Text(o, L"source"));
            if (source.empty() || source.size() > 2000 || !(at > 0) || Number(o, L"width") > 640 || Number(o, L"height") > 360)
                return;
            if (best.empty() || (size < least ? at > size : at >= least && at < size))
                best = source, size = at;
        }
        else if (v.ValueType() == JsonValueType::String && depth == 0) // the front page's have one, and do not say how large
            if (const std::string source = winrt::to_string(v.GetString()); source.size() <= 2000)
                best = source;
    };
    for (const wchar_t* name : names)
        if (images && best.empty() && images.HasKey(name))
            look(look, images.GetNamedValue(name), 0);
    return best;
}

int Whole(double v) { return v >= 1 && v < 100000 ? static_cast<int>(v) : 0; }

// What the front page, the lists, the search and a season say of an episode or a show. Without an id of either: nothing to open
Entry Of(const JsonObject& o)
{
    Entry e;
    JsonObject more = Inside(o, L"episode_metadata"); // a season's episodes have the same words beside the others
    const bool episode = more || !Text(o, L"season_id").empty();
    if (!more)
        more = o;
    const std::string id = Word(o, L"id", 32);
    if (episode)
    {
        e.id = id;
        e.series = Word(more, L"series_id", 32);
        e.season = Word(more, L"season_id", 32);
        e.show = Title(Text(more, L"series_title"));
        e.seasonName = Title(Text(more, L"season_title"));
        e.number = Whole(Number(more, L"episode_number"));
        e.seasonNumber = Whole(Number(more, L"season_number"));
        const double length = Number(more, L"duration_ms") / 1000;
        e.duration = length > 0 && length < 1e6 ? length : 0;
    }
    else if (Text(o, L"type") == L"series")
        e.series = id;
    else // the front page's own: only the address of its page says what it is
    {
        const std::string link = winrt::to_string(Text(o, L"link"));
        if (link.starts_with("https://www.crunchyroll.com/"))
        {
            const std::string plain = link.substr(0, link.find_first_of("?#"));
            if (const size_t at = link.find("/watch/"); at != std::string::npos)
            {
                const std::string rest = link.substr(at + strlen("/watch/"));
                const std::string one = rest.substr(0, rest.find_first_of("/?#"));
                if (one == "musicvideo" && rest.size() > 11 && rest[10] == '/') // a music video's address has the word before its id
                {
                    const std::string two = rest.substr(11), id = two.substr(0, two.find_first_of("/?#"));
                    if (Id(id))
                        e.id = id, e.link = plain; // the address opens it as it is
                }
                else if (Id(one))
                    e.id = one;
            }
            else if (const size_t at = link.find("/series/"); at != std::string::npos)
            {
                const std::string rest = link.substr(at + strlen("/series/"));
                const std::string one = rest.substr(0, rest.find_first_of("/?#"));
                if (Id(one))
                    e.series = one;
            }
            else // artists, channels and collections: their address is all there is
                e.link = plain;
        }
    }
    e.title = Title(Text(o, L"title"));
    const JsonObject images = Inside(o, L"images");
    e.wide = Pick(images, { L"thumbnail", L"landscape_poster", L"poster_wide" }, L"width", 320);
    e.tall = Pick(images, { L"portrait_poster", L"poster_tall" }, L"height", 300); // on the show's page it is that high
    return e;
}
Entry InPanel(const JsonObject& o)
{
    const JsonObject panel = Inside(o, L"panel");
    return Of(panel ? panel : o);
}
bool Opens(const Entry& e) { return !e.id.empty() || !e.series.empty() || !e.link.empty(); }

std::string Says(const std::string& body) // the server's own words about a refusal
{
    std::string out;
    for (const char c : body.substr(0, 160))
        if (c > 32 && c < 127)
            out += c;
    return out;
}

bool List(const Answer& a) // false: the key is not taken
{
    if (a.status == 401)
        return false;
    Refused(a);
    if (a.status != 200)
        throw std::runtime_error(std::string(kNoList) + " (" + std::to_string(a.status) + "). " + Says(a.body));
    return true;
}
} // namespace

bool Id(const std::string& s) { return Plain(s, 32); }

Registration ReadRegistration(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    std::string data(1025, 0);
    in.read(data.data(), data.size());
    data.resize(static_cast<size_t>((std::max)(in.gcount(), std::streamsize(0))));
    if (data.empty() || data.size() > 1024)
        return {};
    if (data.starts_with("\xEF\xBB\xBF"))
        data.erase(0, 3);
    std::erase(data, '\r');
    while (data.ends_with('\n'))
        data.pop_back();
    const size_t end = data.find('\n');
    if (end == std::string::npos)
        return {};
    const Registration r { data.substr(0, end), data.substr(end + 1) };
    return Plain(r.id, 200, "-_.") && Plain(r.secret, 400, "-_.~+/=") ? r : Registration {};
}

Code Service::Begin(const std::atomic<bool>& cancel) const
{
    Code code;
    code.pc = NewDevice();
    const Answer a = call({ At("/auth/v1/device/code"), "",
                            Json({ { L"client_id", registration.id }, { L"scope", kScope }, { L"device_name", kDeviceName }, { L"device_type", kDeviceType }, { L"device_id", code.pc } }), true },
                          registration, cancel);
    Refused(a);
    if (a.status == 400 || a.status == 401)
        throw std::runtime_error("Crunchyroll does not take the registration in crunchyroll.client.");
    if (a.status != 200)
        throw std::runtime_error("Crunchyroll does not let the player sign in right now.");
    const JsonObject root = Read(a);
    code.device = Word(root, L"device_code", kKey, kKeyLetters);
    code.user = Word(root, L"user_code", 16, "-");
    code.seconds = (std::min)(Number(root, L"expires_in"), 3600.0);
    code.interval = std::clamp(Number(root, L"interval"), 1.0, 5.0); // it says 500 for a code that is good for 300 s
    if (code.device.empty() || code.user.empty() || code.seconds < 30)
        throw std::runtime_error(kOdd);
    code.page = "https://www.crunchyroll.com/activate?code=" + code.user; // not from the answer: the browser goes to this page and to no other
    return code;
}

Said Service::Ask(const Code& code, Key& key, const std::atomic<bool>& cancel) const
{
    const Answer a = call({ At("/auth/v1/device/token"), "", Json({ { L"device_code", code.device }, { L"grant_type", "device_code" }, { L"client_id", registration.id } }), true }, registration, cancel);
    if (a.status == 429 || a.status >= 500) // it asks again anyway
        return Said::Waiting;
    if (a.status != 200)
    {
        const JsonObject root = Read(a);
        return Says(root, "authorization_pending") ? Said::Waiting : Says(root, "slow_down") ? Said::Slower : Said::No;
    }
    key = Keys(a);
    key.pc = code.pc;
    return Said::Yes;
}

bool Service::Validate(Key& key, const std::atomic<bool>& cancel) const
{
    const Answer a = call({ At("/accounts/v1/me"), key.access }, registration, cancel);
    if (a.status == 401)
        return false;
    Refused(a);
    if (a.status != 200)
        throw std::runtime_error(kOdd);
    const bool first = key.id.empty();
    key.id = Word(Read(a), L"account_id", 64, "-"); // and nothing else of it: the e-mail address is in there too
    if (key.id.empty())
        throw std::runtime_error(kOdd);
    if (!first)
        return true;
    // The name is worth one question; without it the player says only that it is connected
    try
    {
        if (const Answer who = call({ At("/accounts/v1/me/profile"), key.access }, registration, cancel); who.status == 200)
            key.login = Title(Text(Read(who), L"profile_name"), 60);
        if (key.login.find('@') != std::string::npos)
            key.login.clear();
    }
    catch (const Cancelled&)
    {
        throw;
    }
    catch (const std::exception&)
    {
        key.login.clear();
    }
    return true;
}

bool Service::Renew(Key& key, const std::atomic<bool>& cancel) const
{
    const Answer a = call({ At("/auth/v1/token"), "",
                            "scope=" + Encoded(kScope) + "&grant_type=refresh_token&refresh_token=" + Encoded(key.refresh) + "&client_id=" + Encoded(registration.id) + "&client_secret=" +
                                Encoded(registration.secret) + "&device_id=" + Encoded(key.pc) + "&device_name=" + Encoded(kDeviceName) + "&device_type=" + Encoded(kDeviceType) },
                          registration, cancel);
    Refused(a);
    if (a.status == 400 || a.status == 401)
        return false;
    if (a.status != 200)
        throw std::runtime_error(kOdd);
    const Key fresh = Keys(a);
    key.access = fresh.access, key.refresh = fresh.refresh;
    return true;
}

bool Service::History(const Key& key, std::vector<Entry>& found, const std::atomic<bool>& cancel) const
{
    const Answer a = call({ At("/content/v2/discover/" + key.id + "/history"), key.access }, registration, cancel);
    if (!List(a))
        return false;
    found.clear();
    Each(a, [&](const JsonObject& o) {
        Entry e = InPanel(o);
        if (found.size() >= kListed || e.id.empty())
            return;
        const IJsonValue all = Get(o, L"fully_watched", JsonValueType::Boolean);
        e.watched = all && all.GetBoolean();
        e.position = std::clamp(Number(o, L"playhead"), 0.0, e.duration);
        found.push_back(std::move(e));
    });
    return true;
}

bool Service::Watchlist(const Key& key, std::vector<Entry>& found, const std::atomic<bool>& cancel, size_t most) const
{
    // the id stands bare: Encoded would turn its dashes into %2D, and the watchlist route takes no %2D
    const Answer a = call({ At("/content/v2/discover/" + key.id + "/watchlist?n=" + std::to_string(most)), key.access }, registration, cancel);
    if (!List(a))
        return false;
    found.clear();
    Each(a, [&](const JsonObject& o) {
        if (Entry e = InPanel(o); found.size() < most && Opens(e))
            found.push_back(std::move(e));
    });
    return true;
}

bool Service::Feed(const Key& key, std::vector<Shelf>& found, const std::atomic<bool>& cancel) const
{
    const Answer a = call({ At("/content/v2/discover/" + key.id + "/home_feed?n=" + std::to_string(kListed)), key.access }, registration, cancel);
    if (!List(a))
        return false;
    found.clear();
    Each(a, [&](const JsonObject& o) {
        Shelf shelf { Title(Text(o, L"title")) };
        EachIn(o, L"items", [&](const JsonObject& item) {
            Entry e = InPanel(item);
            if (shelf.entries.size() >= kListed || !Opens(e))
                return;
            if (e.title.empty()) // the large pictures at the top have none of their own
                e.title = shelf.name;
            shelf.entries.push_back(std::move(e));
        });
        if (found.size() < kListed && !shelf.entries.empty() && !shelf.name.empty()) // a shelf without a name has no head to draw
            found.push_back(std::move(shelf));
    });
    return true;
}

bool Service::Search(const Key& key, const std::string& words, std::vector<Entry>& found, const std::atomic<bool>& cancel) const
{
    const Answer a = call({ At("/content/v2/discover/search?q=" + Encoded(words) + "&n=" + std::to_string(kListed)), key.access }, registration, cancel);
    if (!List(a))
        return false;
    found.clear();
    const auto take = [&](const JsonObject& o) {
        Entry e = InPanel(o);
        const bool twice = std::any_of(found.begin(), found.end(), [&](const Entry& f) { return e.series.empty() ? f.id == e.id : f.series == e.series; });
        if (found.size() < kListed && Opens(e) && !twice)
            found.push_back(std::move(e));
    };
    Each(a, [&](const JsonObject& o) { // the results, or one list of them for each kind
        if (Get(o, L"items", JsonValueType::Array))
            EachIn(o, L"items", take);
        else
            take(o);
    });
    return true;
}

bool Service::About(const Key& key, const std::string& series, const std::string& season, Show& found, const std::atomic<bool>& cancel) const
{
    if (!Id(series) || !(season.empty() || Id(season)))
        throw std::runtime_error(kOdd);
    found = {};
    const Answer about = call({ At("/content/v2/cms/series/" + series), key.access }, registration, cancel);
    if (!List(about))
        return false;
    std::string named = season;
    bool first = true;
    Each(about, [&](const JsonObject& o) {
        if (!std::exchange(first, false))
            return;
        const Entry e = Of(o);
        found.title = e.title, found.tall = e.tall;
        std::wstring words(Text(o, L"description"));
        std::replace_if(words.begin(), words.end(), [](wchar_t c) { return c == L'\n' || c == L'\r' || c == L'\t'; }, L' '); // Title would leave them out
        found.text = Title(words, 600);
        if (named.empty())
            named = Word(o, L"season_id", 32);
    });
    // The show's seasons, in the order Crunchyroll lists them; a show of one season is still listed, so the page can say so
    const Answer seasons = call({ At("/content/v2/cms/series/" + series + "/seasons"), key.access }, registration, cancel);
    if (!List(seasons))
        return false;
    Each(seasons, [&](const JsonObject& o) {
        Season s;
        s.id = Word(o, L"id", 32);
        if (!Id(s.id))
            return;
        s.number = Whole(Number(o, L"season_number"));
        s.name = Title(Text(o, L"season_title"), 60);
        if (s.name.empty())
            s.name = Title(Text(o, L"title"), 60);
        if (s.name.empty() && s.number > 0)
            s.name = std::string("Season ") + std::to_string(s.number);
        found.seasons.push_back(std::move(s));
    });
    std::stable_sort(found.seasons.begin(), found.seasons.end(), [](const Season& a, const Season& b) {
        if ((a.number == 0) != (b.number == 0))
            return a.number != 0; // the numbered ones first
        return a.number != b.number ? a.number < b.number : a.id < b.id;
    });
    if (named.empty() && !found.seasons.empty())
        named = found.seasons.front().id; // the first season, when nobody chose one
    if (named.empty()) // the show has no seasons and no season was asked for
        return true;
    const Answer a = call({ At("/content/v2/cms/seasons/" + named + "/episodes?n=" + std::to_string(kPlaylist)), key.access }, registration, cancel);
    if (!List(a))
        return false;
    found.season = true;
    Each(a, [&](const JsonObject& o) {
        Entry e = Of(o);
        if (found.episodes.size() >= kPlaylist || e.id.empty())
            return;
        if (found.seasonName.empty())
            found.seasonName = e.seasonName;
        if (found.title.empty())
            found.title = e.show;
        found.episodes.push_back(std::move(e));
    });
    return true;
}

bool GetsKey(const std::string& url)
{
    std::string host, rest;
    return SplitHttps(url, host, rest) && host == kHost;
}

Answer Http(const Request& request, const Registration& registration, const std::atomic<bool>& cancel)
{
    if (!GetsKey(request.url))
        throw std::invalid_argument(kSilent);
    std::string headers = "Accept: application/json\r\nAuthorization: ";
    if (!request.key.empty())
        headers += "Bearer " + request.key;
    else
    {
        const std::string both = registration.id + ":" + registration.secret;
        char coded[1024];
        DWORD size = sizeof(coded);
        if (!CryptBinaryToStringA(reinterpret_cast<const BYTE*>(both.data()), static_cast<DWORD>(both.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, coded, &size))
            throw std::runtime_error(kSilent);
        headers += "Basic ";
        headers += coded;
    }
    if (!request.body.empty())
        headers += request.json ? "\r\nContent-Type: application/json" : "\r\nContent-Type: application/x-www-form-urlencoded";
    Answer a;
    try
    {
        a.status = HttpAsk(request.url, headers, request.body, [&](const char* bytes, size_t size) {
            if (a.body.size() + size > kBody)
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
        throw std::runtime_error(kSilent);
    }
    return a;
}
} // namespace crunchyroll
