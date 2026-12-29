#include "Logic.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <sstream>

namespace player
{
Rect VideoRect(uint32_t width, uint32_t height, double pixelAspect, int rotation, int windowWidth, int windowHeight)
{
    if (!width || !height || windowWidth <= 0 || windowHeight <= 0)
        return {};
    if (!(pixelAspect > 0.05 && pixelAspect < 20))
        pixelAspect = 1;
    double w = width * pixelAspect, h = height;
    if (rotation % 180 != 0)
        std::swap(w, h);
    const double scale = (std::min)(windowWidth / w, windowHeight / h);
    Rect r;
    r.width = std::clamp(static_cast<int>(std::lround(w * scale)), 1, windowWidth);
    r.height = std::clamp(static_cast<int>(std::lround(h * scale)), 1, windowHeight);
    r.x = (windowWidth - r.width) / 2;
    r.y = (windowHeight - r.height) / 2;
    return r;
}

int ChooseGenerator(const std::vector<Choice>& choices, const std::string& picked)
{
    int first = -1;
    for (int k = 0; k < static_cast<int>(choices.size()); ++k)
    {
        if (!choices[k].usable || choices[k].crashed)
            continue;
        if (choices[k].name == picked)
            return k;
        if (first < 0)
            first = k;
    }
    return first;
}

std::vector<std::string> Trouble::Read(const std::string& data)
{
    std::vector<std::string> ended;
    std::istringstream lines(data.substr(0, 4096));
    for (std::string line; std::getline(lines, line);)
    {
        const size_t space = line.find(' ');
        const std::string name = space == std::string::npos ? "" : line.substr(space + 1);
        if (name.empty() || name.size() > 32 || !std::all_of(name.begin(), name.end(), [](char c) { return c >= 'a' && c <= 'z'; }))
            continue;
        const std::string what = line.substr(0, space);
        if (what == "trying")
            ended.push_back(name);
        if ((what == "trying" || what == "failed") && name != Neural && name != Ai) // those two are only switched off
            _failed.insert(name);
    }
    _written = Write(); // the caller writes it
    return ended;
}

std::string Trouble::Write() const
{
    std::string out;
    for (const std::string& name : _trying)
        out += "trying " + name + "\n";
    for (const std::string& name : _failed)
        if (!_trying.count(name))
            out += "failed " + name + "\n";
    return out;
}

void Trouble::Changed()
{
    if (std::string now = Write(); now != _written)
    {
        _written = now;
        if (save)
            save(now);
    }
}

void Trouble::Trying(const std::string& generator, bool neural, bool ai)
{
    _trying.clear();
    if (ai && !_works.count(Ai))
    {
        _trying.insert(Ai);
        Changed();
        return;
    }
    if (!generator.empty() && !_works.count(generator))
        _trying.insert(generator);
    if (neural && !_works.count(Neural))
        _trying.insert(Neural);
    Changed();
}

void Trouble::Works(const std::string& name)
{
    _works.insert(name);
    _failed.erase(name);
    _trying.erase(name);
    Changed();
}

void Trouble::Hangs(const std::string& name)
{
    _works.insert(name); // not "trying" any more
    _trying.erase(name);
    _failed.insert(name);
    Changed();
}

void Trouble::Forgive(const std::string& name)
{
    _failed.erase(name);
    Changed();
}

uint32_t ChooseMultiplier(double fps, double refreshHz, uint32_t maxCount, uint32_t picked)
{
    maxCount = (std::max)(maxCount, 1u);
    if (picked)
        return (std::min)(picked, maxCount);
    if (!(fps > 0) || !(refreshHz > 0))
        return 1;
    const double fit = std::floor(refreshHz * 1.005 / fps);
    return fit >= maxCount ? maxCount : (std::max)(static_cast<uint32_t>(fit), 1u);
}

int DefaultSubtitle(int own, bool isDefault, int ownCount, const std::vector<std::wstring>& files, const std::wstring& video)
{
    if (own >= 0 && isDefault)
        return own;
    // the files found beside a video start with its name, so the same length is the same name
    const auto same = [&](const std::wstring& f) { return f.size() == video.size(); };
    if (std::count_if(files.begin(), files.end(), same) == 1)
        return ownCount + static_cast<int>(std::find_if(files.begin(), files.end(), same) - files.begin());
    return own;
}

double ResumeAt(double position, double duration) { return position >= 30 && duration > 0 && position <= 0.95 * duration ? position : 0; }

void VblankTimer::SetRefresh(double hz)
{
    if (!(hz >= 10 && hz <= 1000) || std::abs(1 / hz - _nominal) < 1e-9)
        return;
    _nominal = _period = 1 / hz;
    _sync = _base = _lastTarget = 0; // another screen counts its own vblanks
}

uint64_t VblankTimer::Current(double now) const
{
    // the wait ends around a vblank: a little early still counts as that one
    const double since = std::floor((now - _syncTime) / _period + 0.1);
    return since > 0 ? _sync + static_cast<uint64_t>(since) : _sync;
}

VblankTimer::Target VblankTimer::Predict(double now) const
{
    if (_sync)
    {
        const uint64_t vblank = (std::max)(Current(now) + _latency, _lastTarget + 1);
        const double time = _syncTime + static_cast<double>(vblank - _sync) * _period;
        if (time >= now && time <= now + 6 * _period) // else the statistics are stale or from another counter
            return { vblank, time };
    }
    return { 0, now + _latency * _period };
}

void VblankTimer::Submitted(uint32_t id, double now, const Target& target)
{
    _sent[id % std::size(_sent)] = { id, _sync ? Current(now) : 0, target.vblank };
    _lastTarget = target.vblank;
}

bool VblankTimer::Statistics(uint32_t id, uint64_t shown, uint64_t sync, double syncTime, Result& result)
{
    if (!sync || syncTime <= 0)
        return false;
    if (sync < _sync) // the counter started over
        _sync = _base = _lastTarget = 0;
    _sync = sync;
    _syncTime = syncTime;
    if (!_base)
        _base = sync, _baseTime = syncTime;
    else if (sync - _base >= 120)
    {
        const double measured = (syncTime - _baseTime) / static_cast<double>(sync - _base);
        if (std::abs(measured / _nominal - 1) < 0.02)
            _period = measured;
    }
    Sent& s = _sent[id % std::size(_sent)];
    if (!id || s.id != id || !shown)
        return false;
    result.shown = shown;
    result.time = syncTime - (static_cast<double>(sync) - static_cast<double>(shown)) * _period;
    result.late = s.target ? static_cast<int>(static_cast<int64_t>(shown) - static_cast<int64_t>(s.target)) : 0;
    if (s.at && shown > s.at)
        _latency = static_cast<int>((std::min<uint64_t>)(shown - s.at, 4));
    s.id = 0;
    return true;
}

namespace
{
template <typename T> bool Number(std::string_view s, T& out)
{
    T value {};
    const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (error != std::errc() || end != s.data() + s.size())
        return false;
    out = value;
    return true;
}

std::string Str(double v)
{
    char t[32];
    return std::string(t, std::to_chars(t, t + sizeof(t), v).ptr);
}

std::string_view Line(std::string_view& text)
{
    const size_t end = text.find('\n');
    std::string_view line = text.substr(0, end);
    text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    if (!line.empty() && line.back() == '\r')
        line.remove_suffix(1);
    return line;
}

float Unit(std::string_view s, float otherwise)
{
    float v = 0;
    return Number(s, v) && v >= 0 && v <= 1 ? v : otherwise;
}

constexpr const char* SettingsHead = "F5Low settings 1";
constexpr const char* FoldersHead = "F5Low folders 1";

// True: exactly four numbers, each in the range
bool Four(std::string_view text, int (&v)[4], int least, int most)
{
    for (int k = 0; k < 4; ++k)
    {
        const size_t space = k < 3 ? text.find(' ') : text.size();
        if (space == std::string_view::npos || !Number(text.substr(0, space), v[k]) || v[k] < least || v[k] > most)
            return false;
        text.remove_prefix((std::min)(space + 1, text.size()));
    }
    return true;
}

// A folder's full name on a drive or a network share; no device, no link, nothing relative
bool FolderPath(std::string_view s)
{
    if (s.size() < 3 || s.size() > 32000 || std::any_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; }) || s.find('/') != s.npos || s.find("..\\") != s.npos || s.ends_with(".."))
        return false;
    const bool drive = ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) && s[1] == ':' && s[2] == '\\';
    return drive || (s.starts_with("\\\\") && s[2] != '?' && s[2] != '.' && s[2] != '\\');
}
} // namespace

Shown ShownSize(int width, int height, int outWidth, int outHeight)
{
    const double ratio = double(outWidth) * outHeight / (double(width) * height);
    return ratio > 1.01 ? Shown::Enlarged : ratio >= 0.99 ? Shown::Full : Shown::Smaller; // a rounded pixel is no change
}

bool Sharpens(int which, float strength, Shown size, bool hdr10)
{
    return strength > 0 && (size == Shown::Enlarged ? which != SharpenOff : which == SharpenAlways && !hdr10);
}

std::string WriteSettings(const Settings& s)
{
    std::string out = std::string(SettingsHead) + "\nvolume=" + Str(s.volume) + "\nmuted=" + (s.muted ? "1" : "0") + "\ngenerator=" + s.generator +
                      "\nmultiplier=" + std::to_string(s.multiplier) + "\nneural=" + (s.neural ? "1" : "0") + "\nstrength=" + Str(s.neuralStrength) +
                      "\nupscale=" + std::to_string(s.upscale) + "\nsharpen=" + std::to_string(s.sharpen) + "\nsharpness=" + Str(s.sharpenStrength) + "\nsource=" + std::to_string(s.source) + "\ntabs=";
    for (int k = 0; k < Sources; ++k)
        out += std::to_string(s.tabs[k]) + (k + 1 < Sources ? " " : "\n");
    if (s.placed)
        out += "window=" + std::to_string(s.x) + " " + std::to_string(s.y) + " " + std::to_string(s.width) + " " + std::to_string(s.height) +
               "\nmaximised=" + (s.maximised ? "1" : "0") + "\n";
    return out;
}

Settings ReadSettings(std::string_view text)
{
    Settings s;
    if (Line(text) != SettingsHead)
        return s;
    while (!text.empty())
    {
        const std::string_view line = Line(text);
        const size_t at = line.find('=');
        if (at == std::string_view::npos)
            continue;
        const std::string_view key = line.substr(0, at), value = line.substr(at + 1);
        if (key == "volume")
            s.volume = Unit(value, s.volume);
        else if (key == "muted")
            s.muted = value == "1";
        else if (key == "generator" && value.size() < 64)
            s.generator = value;
        else if (key == "multiplier")
        {
            int m = 0;
            if (Number(value, m) && m >= 0 && m <= 6)
                s.multiplier = m;
        }
        else if (key == "neural")
            s.neural = value == "1";
        else if (key == "strength")
            s.neuralStrength = Unit(value, s.neuralStrength);
        else if (key == "upscale")
            s.upscale = value == "1" ? UpscaleAi : UpscalePlain;
        else if (key == "sharpen")
        {
            int k = 0;
            if (Number(value, k) && k >= SharpenOff && k <= SharpenAlways)
                s.sharpen = k;
        }
        else if (key == "sharpness")
            s.sharpenStrength = Unit(value, s.sharpenStrength);
        else if (key == "source")
        {
            int k = 0;
            if (Number(value, k) && k >= 0 && k < Sources)
                s.source = k;
        }
        else if (key == "tabs")
        {
            static_assert(Sources == 4);
            if (int v[4] {}; Four(value, v, TabRecents, 2)) // 2: a build had a third tab, whose list is under Browse now
                std::transform(v, v + 4, s.tabs, [](int tab) { return (std::min)(tab, static_cast<int>(TabBrowse)); });
        }
        else if (key == "maximised")
            s.maximised = value == "1";
        else if (key == "window")
        {
            int v[4] {};
            if (Four(value, v, -99999, 99999) && v[2] >= 200 && v[3] >= 150)
                s.x = v[0], s.y = v[1], s.width = v[2], s.height = v[3], s.placed = true;
        }
    }
    return s;
}

std::string WriteRecent(const std::vector<Recent>& recent, const char* head)
{
    const auto text = [](std::string s) { // comes from a web page
        std::replace_if(s.begin(), s.end(), [](char c) { return c == '\t' || c == '\r' || c == '\n'; }, ' ');
        return "\t" + s;
    };
    std::string out = std::string(head) + "\n"; // no Windows path or URL holds a tab or a line break
    for (const Recent& r : recent)
    {
        out += r.path + "\t" + Str(r.position) + "\t" + Str(r.duration) + "\t" + r.detail + "\t" + r.thumbnail;
        if (!r.title.empty() || !r.channel.empty() || !r.channelId.empty())
            out += text(r.title);
        if (!r.channel.empty() || !r.channelId.empty())
            out += text(r.channel) + text(r.channelId);
        out += "\n";
    }
    return out;
}

std::vector<Recent> ReadRecent(std::string_view text, size_t most, const char* head)
{
    std::vector<Recent> recent;
    if (Line(text) != head)
        return recent;
    while (!text.empty() && recent.size() < most)
    {
        std::string_view line = Line(text), field[8];
        size_t fields = 0;
        while (fields < std::size(field))
        {
            const size_t tab = line.find('\t');
            field[fields++] = line.substr(0, tab);
            if (tab == std::string_view::npos)
                break;
            line.remove_prefix(tab + 1);
        }
        Recent r;
        if (fields < 5 || field[0].empty() || field[0].size() > 32768 || !Number(field[1], r.position) || !Number(field[2], r.duration) ||
            !std::isfinite(r.position) || !std::isfinite(r.duration) || r.position < 0 || r.duration < 0)
            continue;
        r.path = field[0];
        r.detail = field[3];
        // a name of ours only: nothing that leaves the data folder
        if (field[4].ends_with(".thumb") && field[4].find_first_of("\\/:") == std::string_view::npos)
            r.thumbnail = field[4];
        r.title = field[5].substr(0, 1000);
        r.channel = field[6].substr(0, 1000);
        r.channelId = field[7].substr(0, 100);
        recent.push_back(std::move(r));
    }
    return recent;
}

std::vector<Recent> Remember(std::vector<Recent>& recent, Recent entry, const std::function<bool(const Recent&)>& counts)
{
    std::erase_if(recent, [&](const Recent& r) { return r.path == entry.path; });
    recent.insert(recent.begin(), std::move(entry));
    std::vector<Recent> dropped;
    size_t kept = 0;
    for (auto r = recent.begin(); r != recent.end();)
        if ((!counts || counts(*r)) && ++kept > MaxRecent)
            dropped.push_back(std::move(*r)), r = recent.erase(r);
        else
            ++r;
    return dropped;
}

std::vector<Recent> Forget(std::vector<Recent>& recent, const std::function<bool(const Recent&)>& which)
{
    std::vector<Recent> gone, kept;
    for (Recent& r : recent)
        (which(r) ? gone : kept).push_back(std::move(r));
    recent = std::move(kept);
    return gone;
}

void RememberFolder(std::vector<std::string>& folders, const std::string& folder)
{
    if (!FolderPath(folder))
        return;
    std::erase(folders, folder);
    folders.insert(folders.begin(), folder);
    if (folders.size() > MaxFolders)
        folders.resize(MaxFolders);
}

std::string WriteFolders(const std::vector<std::string>& folders)
{
    std::string out = std::string(FoldersHead) + "\n";
    for (const std::string& f : folders)
        out += f + "\n";
    return out;
}

std::vector<std::string> ReadFolders(std::string_view text)
{
    std::vector<std::string> folders;
    if (Line(text) != FoldersHead)
        return folders;
    while (!text.empty() && folders.size() < MaxFolders)
    {
        const std::string folder(Line(text));
        if (FolderPath(folder) && std::find(folders.begin(), folders.end(), folder) == folders.end())
            folders.push_back(folder);
    }
    return folders;
}
} // namespace player
