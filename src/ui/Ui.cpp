#include "Ui.h"
#include "Art.h"
#include "Figure.h"
#include "RenderDx12.h"
#include "Text.h"

#include <RmlUi/Core.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace
{
constexpr double HideAfter = 3.0, TipAfter = 0.5;
const double Speeds[] = { 0.5, 0.75, 1, 1.25, 1.5, 2 };

std::string Escape(const std::string& s) { return Rml::StringUtilities::EncodeRml(s); }

std::string With(std::string s, const char* mark, const std::string& words)
{
    if (const size_t at = s.find(mark); at != std::string::npos)
        s.replace(at, strlen(mark), words);
    return s;
}
std::string With(std::string s, const char* mark, int value)
{
    const size_t at = s.find(mark);
    if (at != std::string::npos)
        s.replace(at, strlen(mark), std::to_string(value));
    return s;
}

std::string Number(double v)
{
    char t[32];
    snprintf(t, sizeof(t), "%g", std::round(v * 100) / 100);
    return t;
}

std::string Clock(double seconds, bool hours)
{
    const int s = static_cast<int>((std::max)(seconds, 0.0));
    char t[32];
    if (hours)
        snprintf(t, sizeof(t), "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else
        snprintf(t, sizeof(t), "%d:%02d", s / 60, s % 60);
    return t;
}

// The style sheet, the document and the fonts, from the ui folder (whose path may hold any characters).
class Files : public Rml::FileInterface
{
  public:
    std::filesystem::path dir;
    Rml::FileHandle Open(const Rml::String& path) override
    {
        const std::filesystem::path p(reinterpret_cast<const char8_t*>(path.c_str()));
        FILE* file = nullptr;
        _wfopen_s(&file, (dir / p).c_str(), L"rb");
        return reinterpret_cast<Rml::FileHandle>(file);
    }
    void Close(Rml::FileHandle f) override { fclose(reinterpret_cast<FILE*>(f)); }
    size_t Read(void* buffer, size_t size, Rml::FileHandle f) override { return fread(buffer, 1, size, reinterpret_cast<FILE*>(f)); }
    bool Seek(Rml::FileHandle f, long offset, int origin) override { return fseek(reinterpret_cast<FILE*>(f), offset, origin) == 0; }
    size_t Tell(Rml::FileHandle f) override { return ftell(reinterpret_cast<FILE*>(f)); }
};

struct System : Rml::SystemInterface
{
    std::function<void(const std::string&)> log;
    std::function<std::string()> paste;
    void GetClipboardText(Rml::String& text) override { text = paste ? paste() : Rml::String(); }
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override
    {
        if (type <= Rml::Log::LT_WARNING && log)
            log("UI: " + message);
        return true;
    }
    void JoinPath(Rml::String& out, const Rml::String& document, const Rml::String& path) override
    {
        if (path.rfind("icon:", 0) == 0 || path.rfind("thumb:", 0) == 0)
            out = path;
        else
            Rml::SystemInterface::JoinPath(out, document, path);
    }
};

Rml::Input::KeyIdentifier KeyId(int key)
{
    using namespace Rml::Input;
    switch (key)
    {
    case VK_TAB: return KI_TAB;
    case VK_RETURN: return KI_RETURN;
    case VK_SPACE: return KI_SPACE;
    default: return KI_UNKNOWN;
    }
}
} // namespace

struct Ui::Impl : Rml::EventListener
{
    System system;
    Files files;
    std::unique_ptr<RenderDx12> render;
    std::unique_ptr<Rml::DecoratorInstancer> cut;
    std::unique_ptr<Rml::ElementInstancer> figure;
    bool figureMoves = false;
    double figureTime = 0.3; // it stands still while nobody looks
    Rml::Context* context = nullptr;
    Rml::ElementDocument* document = nullptr;

    UiState s;
    std::vector<UiCommand> commands;
    std::map<std::string, std::string> cache; // what an element was last given
    std::map<std::shared_ptr<const Image>, std::string> pictures; // shown now: the renderer's names for them
    unsigned nextPicture = 0;

    bool find = false; // the search shows
    bool twitch = false;    // and there its Twitch side
    bool inside = false;    // a list opened from a row of it
    bool insideWaits = false; // it had no row to give the focus to
    std::string insideOf;   // that row's link
    int started = 0;
    bool atEnd = false;
    std::string beforeCard, beforeFind; // what had the focus
    bool beforeKeys = false; // and whether the keyboard put it there
    bool counting = false;   // the next video of a playlist starts soon
    std::string copied;      // the sign-in code that was copied
    bool eaten = false;      // the key that opened the search types nothing into it
    bool panel = false, keyboard = false, activity = true, hidden = false, wasOpen = false;
    std::string menu; // "tracks", "speed", "quality" or none
    std::string drag; // the slider being dragged
    int width = 1, height = 1;
    float scale = 0;
    int mouseX = -1, mouseY = -1;
    double now = 0, lastActivity = 0, hoverSince = 0;
    Rml::Element* hovered = nullptr;
    Rml::Element* focused = nullptr;

    ~Impl()
    {
        if (context)
            Rml::Shutdown(); // releases geometry and textures through render, which lives on
    }

    Rml::Element* El(const std::string& id) const { return document->GetElementById(id); }

    bool Changed(const std::string& key, const std::string& value)
    {
        auto [at, added] = cache.try_emplace(key, value);
        if (!added && at->second == value)
            return false;
        at->second = value;
        return true;
    }
    void Content(const char* id, const std::string& rml)
    {
        if (!Changed(id, rml))
            return;
        // rebuilding a list loses the focus inside it: give it back to the element of the same name
        const Rml::Element* focus = context->GetFocusElement();
        const std::string had = focus ? focus->GetId() : "";
        El(id)->SetInnerRML(rml);
        hovered = nullptr;
        focused = nullptr;
        if (!had.empty() && context->GetFocusElement() != El(had) && El(had))
            El(had)->Focus(keyboard);
    }
    std::set<std::wstring> fonts; // Windows fonts asked for so far
    void Fonts(const std::string& text);

    void Words(const char* id, const std::string& words) { Content(id, Escape(words)); }
    void Style(const char* id, const char* property, const std::string& value)
    {
        if (Changed(std::string(id) + ' ' + property, value))
            El(id)->SetProperty(property, value);
    }
    void Attribute(const char* id, const char* name, const std::string& value)
    {
        if (Changed(std::string(id) + ' ' + name, value))
            El(id)->SetAttribute(name, value);
    }
    void Show(const char* id, bool on, const char* how = "block") { Style(id, "display", on ? how : "none"); }

    void Emit(UiCommand::Type type, double number = 0, std::string textValue = {}) { commands.push_back({ type, number, std::move(textValue) }); }

    static std::string Item(const std::string& id, const char* cmd, const std::string& arg, const std::string& label, bool on)
    {
        return "<button class=\"item\" id=\"" + id + "\" data-cmd=\"" + cmd + "\" data-arg=\"" + arg + "\"><span>" + Escape(label) + "</span>" +
               (on ? "<img src=\"icon:check\"/>" : "") + "</button>";
    }

    void Slider(const char* fill, const char* thumb, double part)
    {
        const std::string percent = Number(std::clamp(part, 0.0, 1.0) * 100) + "%";
        Style(fill, "width", percent);
        if (thumb)
            Style(thumb, "left", percent);
    }

    std::function<std::string()> paste;

    bool CanGenerate(int k) const { return k >= 0 && k < static_cast<int>(s.generators.size()) && s.generators[k].unavailable.empty(); }
    int MaxCount() const { return !s.noGenerator && CanGenerate(s.generator) ? s.generators[s.generator].maxCount : 1; }
    bool Generating() const { return s.multiplier > 1 && CanGenerate(s.generator) && s.generationProblem.empty(); }
    int Multiplier() const { return !Generating() ? 1 : s.slowedTo ? s.slowedTo : s.multiplier; } // really in use
    int OutputFps() const { return static_cast<int>(std::lround(s.sourceFps * Multiplier())); }

    void FillPanel()
    {
        Words("panelhead", text::PanelHead);
        Words("srcfps", std::to_string(std::lround(s.sourceFps)));
        Words("outfps", std::to_string(OutputFps()));
        Words("unit", text::Fps);
        const int hz = static_cast<int>(std::lround(s.screenHz));
        const bool exact = OutputFps() > 0 && hz % OutputFps() == 0;
        Words("fit", s.multiplier == 1 ? std::string(text::AsMade) : Generating() && hz > 0 ? With(exact ? text::ExactFit : text::NoExactFit, "{hz}", hz) : "");
        const bool slowed = s.multiplier > 1 && s.generationProblem.empty() && s.slowedTo > 1;
        const std::string problem = s.noGenerator                       ? text::NoGenerator
                                    : s.multiplier == 1        ? ""
                                    : !CanGenerate(s.generator) ? s.generators[s.generator].unavailable
                                    : s.slowedTo == 1          ? text::TooSlow
                                                               : s.generationProblem;
        Show("genoff", slowed || !problem.empty());
        Words("genoff", slowed ? With(With(text::Slowed, "{m}", s.multiplier), "{n}", s.slowedTo) : text::GenerationOff + problem);
        Words("genhead", text::GeneratorHead);
        std::string gens;
        for (size_t k = 0; k < s.generators.size(); ++k)
        {
            const UiGenerator& g = s.generators[k];
            const bool off = !g.unavailable.empty();
            const std::string note = off ? g.unavailable : !g.note.empty() ? g.note : g.maxCount == 2 ? std::string(text::TwoOnly) : With(text::UpTo, "{n}", g.maxCount);
            gens += "<button class=\"gen" + std::string(off ? " off" : static_cast<int>(k) == s.generator && !s.noGenerator ? " on" : "") + "\" id=\"gen" +
                    std::to_string(k) + "\" data-cmd=\"gen\" data-arg=\"" + std::to_string(k) + "\"><span class=\"name\">" + Escape(g.name) +
                    "</span><span class=\"note\">" + Escape(note) + "</span></button>";
        }
        Content("gens", gens);
        Words("multhead", text::MultiplierHead);
        std::string mults;
        for (int m = 1; m <= 6; ++m)
        {
            const bool off = m > MaxCount();
            mults += "<button class=\"mult" + std::string(m == s.multiplier && !off ? " on" : off ? " off" : "") + "\" id=\"mult" +
                     std::to_string(m) + "\" data-cmd=\"mult\" data-arg=\"" + std::to_string(m) + "\"><span>" +
                     (m == 1 ? std::string(text::Off) : std::to_string(m) + "x") + "</span></button>";
        }
        Content("mults", mults);
        Words("uphead", text::UpscaleHead);
        std::string ups;
        for (int k = 0; k < 2; ++k)
            ups += "<button class=\"sharp up" + std::string(k == s.upscale ? " on" : "") + "\" id=\"up" + std::to_string(k) + "\" data-cmd=\"up\" data-arg=\"" +
                   std::to_string(k) + "\"><span>" + (k ? text::UpscaleAi : text::UpscalePlain) + "</span></button>";
        Content("ups", ups);
        Words("upnote", s.upscale && !s.aiProblem.empty() ? text::AiProblem + s.aiProblem + "." : std::string());
        Words("sharphead", text::SharpenHead);
        std::string sharps;
        for (int k = 0; k < 3; ++k)
            sharps += "<button class=\"sharp" + std::string(s.sharpenFailed ? " off" : k == s.sharpen ? " on" : "") + "\" id=\"sharp" + std::to_string(k) +
                      "\" data-cmd=\"sharp\" data-arg=\"" + std::to_string(k) + "\"><span>" +
                      (k == 0 ? text::Off : k == 1 ? text::SharpenEnlarged : text::SharpenAlways) + "</span></button>";
        Content("sharps", sharps);
        Words("sharpnote", s.sharpenFailed     ? std::string(text::SharpenFailed)
                           : s.videoHeight == 0 ? std::string()
                                                : With(With(s.shownSize > 0 ? text::Enlarged : s.shownSize < 0 ? text::Smaller : text::FullSize, "{a}", s.videoHeight),
                                                       "{b}", s.shownHeight) +
                                                      (s.aiWorking && s.shownSize > 0 ? text::WithAi : "") + (s.sharpened ? text::Sharpened : text::NotSharpened));
        Show("sharprow", !s.sharpenFailed && s.sharpen > 0, "flex");
        Words("sharplabel", text::Strength);
        Words("sharpvalue", std::to_string(std::lround(s.sharpenStrength * 100)) + "%");
        Slider("sharpfill", "sharpthumb", s.sharpenStrength);
        const bool can = s.neuralUnavailable.empty();
        Words("nrlabel", text::Neural);
        El("nrswitch")->SetClass("on", can && s.neural);
        El("nrswitch")->SetClass("off", !can);
        Show("nrwhy", !can);
        Words("nrwhy", s.neuralUnavailable);
        Show("strengthrow", can && s.neural, "flex");
        Words("strengthlabel", text::Strength);
        Words("strengthvalue", std::to_string(std::lround(s.neuralStrength * 100)) + "%");
        Slider("strengthfill", "strengththumb", s.neuralStrength);
    }

    void FillMenus()
    {
        Show("tracksmenu", menu == "tracks");
        Show("speedmenu", menu == "speed");
        Show("qualitymenu", menu == "quality");
        std::string qualities = "<h2>" + std::string(text::Quality) + "</h2>";
        for (size_t k = 0; k < s.qualities.size(); ++k)
            qualities += Item("qual" + std::to_string(k), "qual", std::to_string(k), s.qualities[k], static_cast<int>(k) == s.quality);
        Content("qualitymenu", qualities);
        std::string tracks = "<h2>" + std::string(text::SubtitlesHead) + "</h2>" + Item("sub-1", "sub", "-1", text::Off, s.subtitleTrack < 0);
        for (size_t k = 0; k < s.subtitleTracks.size(); ++k)
            tracks += Item("sub" + std::to_string(k), "sub", std::to_string(k), s.subtitleTracks[k], static_cast<int>(k) == s.subtitleTrack);
        tracks += "<h2>" + std::string(text::SoundHead) + "</h2>";
        for (size_t k = 0; k < s.audioTracks.size(); ++k)
            tracks += Item("aud" + std::to_string(k), "aud", std::to_string(k), s.audioTracks[k], static_cast<int>(k) == s.audioTrack);
        if (s.audioTracks.empty())
            tracks += "<div class=\"empty\">" + std::string(text::NoSound) + "</div>";
        Content("tracksmenu", tracks);
        std::string speeds = "<h2>" + std::string(text::SpeedHead) + "</h2>";
        for (double v : Speeds)
            speeds += Item("spd" + std::to_string(static_cast<int>(v * 100)), "spd", Number(v), Number(v) + "x", std::abs(v - s.speed) < 0.001);
        Content("speedmenu", speeds);
    }

    // The pictures of this state, each uploaded once while it is in one of the lists
    void TakePictures()
    {
        std::set<std::shared_ptr<const Image>> now_;
        for (const UiRecent& r : s.recent)
            now_.insert(r.thumbnail);
        for (const UiList* list : { &s.more, &s.found })
            for (const UiRow& r : list->rows)
                now_.insert(r.picture);
        now_.erase(nullptr);
        for (auto at = pictures.begin(); at != pictures.end();)
        {
            if (now_.contains(at->first))
            {
                ++at;
                continue;
            }
            Rml::ReleaseTexture("thumb:" + at->second);
            render->SetImage(at->second, nullptr);
            at = pictures.erase(at);
        }
        for (const auto& picture : now_)
            if (auto [at, added] = pictures.try_emplace(picture); added)
                render->SetImage(at->second = std::to_string(nextPicture++), picture);
    }

    struct Line
    {
        const char* cmd;
        std::string title, detail, length;
        std::shared_ptr<const Image> picture;
        float progress = -1;
        std::string link;
        bool opens = false;
    };
    std::map<std::string, std::vector<std::string>> links; // of the rows as they are drawn
    // Pictures come in later one by one: they are set on their rows, which are not built anew under the user's hands
    void Rows(const char* id, const char* kind, const std::vector<Line>& lines)
    {
        const std::string name = kind;
        std::string rml;
        for (size_t k = 0; k < lines.size(); ++k)
        {
            const Line& l = lines[k];
            const std::string n = std::to_string(k);
            rml += "<button class=\"" + name + "\" id=\"" + id + n + "\" data-cmd=\"" + l.cmd + "\" data-arg=\"" + n + "\"><span class=\"" + name + "pic\"><img id=\"" + id + "pic" + n +
                   "\" class=\"none\" src=\"icon:play\"/>" + (l.length.empty() ? "" : "<span class=\"length\">" + Escape(l.length) + "</span>") +
                   (l.progress < 0 ? "" : "<span class=\"progress\"><div style=\"width: " + Number(std::clamp(l.progress, 0.0f, 1.0f) * 100) + "%;\"/></span>") +
                   "</span><span class=\"words\"><span class=\"name\">" + Escape(l.title) + "</span>" +
                   (l.detail.empty() ? "" : "<span class=\"info\">" + Escape(l.detail) + "</span>") + "</span>" + (l.opens ? "<img class=\"goes\" src=\"icon:arrow\"/>" : "") + "</button>";
        }
        const auto at = cache.find(id);
        const bool rebuilt = at == cache.end() || at->second != rml;
        if (rebuilt)
        {
            // the focus stays with the video, wherever it is in the new list, and does not go to another one
            std::vector<std::string> now_;
            for (const Line& l : lines)
                now_.push_back(l.link);
            const std::vector<std::string> before = std::exchange(links[id], now_);
            const Rml::Element* focus = context->GetFocusElement();
            while (focus && focus->GetId().empty()) // a click gives it to the words inside the row, which have no name
                focus = focus->GetParentNode();
            const std::string had = Within(focus, id) && focus->GetId().starts_with(id) ? focus->GetId().substr(strlen(id)) : "";
            const size_t row = had.empty() || had.find_first_not_of("0123456789") != std::string::npos ? before.size() : std::stoul(had);
            const bool keys = keyboard;
            Content(id, rml);
            if (row < before.size() && !before[row].empty() && (row >= now_.size() || now_[row] != before[row]))
            {
                const auto place = std::find(now_.begin(), now_.end(), before[row]);
                if (place != now_.end())
                    El(id + std::to_string(place - now_.begin()))->Focus(keyboard = keys);
                else
                    Unfocus();
            }
        }
        for (size_t k = 0; k < lines.size(); ++k)
        {
            const std::string picture = id + std::string("pic") + std::to_string(k);
            if (rebuilt)
                cache.erase(picture + " src");
            if (lines[k].picture)
            {
                Attribute(picture.c_str(), "src", "thumb:" + pictures[lines[k].picture]);
                El(picture)->SetClass("none", false);
            }
        }
    }
    static std::vector<Line> Lines(const UiList& list, const char* cmd)
    {
        std::vector<Line> lines;
        for (const UiRow& r : list.rows)
            lines.push_back({ cmd, r.title, r.detail, r.length, r.picture, -1, r.link, r.opens });
        return lines;
    }

    void FillEnd()
    {
        document->SetClass("ended", s.ended);
        Show("end", s.ended, "flex");
        if (!s.ended)
            return;
        const bool channel = !s.channel.empty();
        Words("endfin", text::Finished);
        Words("endtitle", s.title);
        Show("endchan", channel);
        Words("endchan", s.channel);
        Words("againwords", text::PlayAgain);
        document->SetClass("counting", s.upNext > 0);
        Show("upnext", s.upNext > 0);
        if (s.upNext > 0)
        {
            Words("upwords", With(text::UpNext, "{n}", static_cast<int>(std::ceil(s.upNext))));
            Words("uptitle", s.upTitle);
            Style("upfill", "width", Number(std::clamp(s.upNext / 5, 0.0f, 1.0f) * 100) + "%");
            Words("playnow", text::PlayNow);
            Words("upcancel", text::Cancel);
        }
        Words("endfindwords", text::SearchVideos);
        Attribute("endfind", "data-tip", text::FindTip);
        Show("endopen", !channel);
        Words("endopen", text::ChooseFile);
        std::vector<Line> recent;
        for (const UiRecent& r : s.recent)
            recent.push_back({ "recent", r.title, r.detail, "", r.thumbnail, r.progress });
        std::vector<Line> few(recent.begin(), recent.begin() + (std::min<size_t>)(recent.size(), document->IsClassSet("short") ? 0 : document->IsClassSet("compact") ? 2 : 3));
        Show("minihead", channel && !few.empty());
        Words("minihead", text::RecentHead);
        Rows("minis", "mini", channel ? few : std::vector<Line>());
        Words("morehead", s.next ? text::NextInList : channel ? With(text::MoreFrom, "{channel}", s.channel) : text::RecentHead);
        const std::string note = !channel ? (recent.empty() ? text::NoRecent : "")
                                 : s.more.loading           ? text::Loading
                                 : !s.more.error.empty()    ? std::string(text::ListFailed) + " " + s.more.error
                                 : s.more.rows.empty()      ? text::ListNone
                                                            : "";
        Show("morenote", !note.empty());
        Words("morenote", note);
        Show("moreagain", channel && !s.more.error.empty());
        Words("moreagain", text::TryAgain);
        Rows("more", "row", channel ? Lines(s.more, "listed") : recent);
    }

    std::string Sought() const { return static_cast<Rml::ElementFormControl*>(El("findfield"))->GetValue(); }

    bool Twitch() const { return twitch && s.accountOffered; }
    bool Inside() const { return Twitch() && s.opened && !s.accountName.empty(); }
    const UiList& Found() const { return !Twitch() ? s.found : Inside() ? s.inside : s.twitch; } // what #found shows

    // Into a list opened from a row, and out of it: the focus goes along
    void FollowInside(bool keys)
    {
        const bool now_ = Inside() && find;
        if (!find || (now_ == inside && !insideWaits))
            return;
        context->Update();
        if (now_)
        {
            Rml::Element* first = FirstRow();
            const Rml::Element* focus = context->GetFocusElement();
            if (keys && (now_ != inside || focus == El("findback")))
                (first ? first : El("findback"))->Focus(keyboard = true);
            insideWaits = !first && s.inside.loading;
        }
        else
        {
            insideWaits = false;
            for (size_t k = 0; k < Found().rows.size() && Twitch(); ++k)
                if (Rml::Element* row = Found().rows[k].link == insideOf ? El("found" + std::to_string(k)) : nullptr; row && row->IsVisible(true))
                {
                    if (keys)
                        row->Focus(keyboard = true);
                    row->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest, Rml::ScrollAlignment::Nearest));
                }
        }
        inside = now_;
    }

    void OpenRow(size_t k)
    {
        const UiRow& row = Found().rows[k];
        if (row.opens)
            insideOf = row.link, Emit(UiCommand::OpenInside, 0, row.link);
        else
            Emit(UiCommand::PlayFound, static_cast<double>(k), row.link);
    }

    void FocusFind() // where the search begins
    {
        context->Update();
        for (const char* id : { "findfield", "connect", "found0", "findback" })
            if (Rml::Element* e = El(id); e && e->IsVisible(true))
            {
                e->Focus(keyboard);
                return;
            }
    }

    void Side(bool other)
    {
        twitch = other;
        FillFind();
        FocusFind();
        LookLive();
    }

    void LookLive()
    {
        if (Twitch() && !s.accountName.empty())
            Emit(UiCommand::LookLive);
    }

    void FillFind()
    {
        Show("find", find, "flex");
        Show("findshade", find && !s.open);
        document->SetClass("covered", find);
        Style("findfield", "tab-index", Card() ? "none" : "auto");
        if (!find)
            return;
        Style("find", "bottom", s.open ? Number(El("foot")->GetBox().GetSize(Rml::BoxArea::Border).y) + "px" : "0px");
        Words("findhead", text::SearchVideos);
        Attribute("findclose", "data-tip", text::Close);
        const bool side = Twitch(), in = !s.accountName.empty(), within = Inside();
        const UiList& list = Found();
        Show("findtabs", s.accountOffered && !within, "flex");
        Words("findyt", text::TabYouTube);
        Words("findtw", text::TabTwitch);
        El("findyt")->SetClass("on", !side);
        El("findtw")->SetClass("on", side);
        Show("findbox", !within && (!side || in), "flex");
        Show("findback", within, "flex");
        Words("findbackwords", text::BackToResults);
        Attribute("findfield", "placeholder", side ? text::TwitchHint : text::FindHint);
        Words("findgo", text::FindGo);
        El("findgo")->SetClass("on", Sought().find_first_not_of(' ') != std::string::npos);
        // where the results are not in the way: before a search, and when its words are gone
        const bool words = Sought().find_first_not_of(' ') != std::string::npos;
        const bool account = side && !within && !list.loading && (!in || !words || !list.done);
        Show("findnote", !side || in);
        Words("findnote", list.loading          ? std::string(side ? text::LiveWait : text::FindWait)
                          : account             ? std::string(text::TwitchStart)
                          : !list.error.empty() ? std::string(within ? text::ListFailed : text::FindFailed) + " " + list.error
                          : !list.done          ? std::string(text::FindStart)
                          : within              ? (list.rows.empty() ? s.insideNone : s.insideHead)
                          : list.rows.empty()   ? std::string(side ? text::TwitchNone : text::FindNone)
                          : side                ? std::string(text::TwitchPick)
                                                : With(text::FindCount, "{n}", static_cast<int>(list.rows.size())));
        Show("found", !account);
        FillAccount(account);
        Show("findcancel", list.loading ? !within : !list.error.empty() && !account && (words || within)); // from inside, Back is the way out
        Words("findcancel", list.loading ? text::Cancel : text::TryAgain);
        Rows("found", side ? "onair" : "row", Lines(list, "found"));
    }

    void FillAccount(bool shown)
    {
        Show("acct", shown, "flex");
        if (!shown)
            return;
        const bool in = !s.accountName.empty();
        Show("accthead", in);
        Words("accthead", text::AcctHead);
        Show("acctline", in, "flex");
        Words("acctname", With(text::ConnectedAs, "{name}", s.accountName));
        Words("signout", text::SignOut);
        const std::string note = !s.onAir.error.empty() ? s.onAir.error + (in ? "" : std::string(" ") + text::AcctOffer)
                                 : !in                  ? text::AcctOffer
                                 : !s.onAir.done         ? text::LiveWait
                                 : s.onAir.rows.empty()  ? text::LiveNone
                                 : s.onAir.rows.size() >= 20 ? With(text::LiveFirst, "{n}", static_cast<int>(s.onAir.rows.size()))
                                                        : "";
        Show("acctnote", !note.empty());
        Words("acctnote", note);
        Show("connect", !in);
        Words("connect", text::ConnectTwitch);
        Show("onair", in);
        Rows("onair", "onair", in ? Lines(s.onAir, "onair") : std::vector<Line>());
    }

    void OpenFind(bool on)
    {
        if (find == on)
            return;
        const Rml::Element* focus = context->GetFocusElement();
        if (on)
            beforeFind = focus ? focus->GetId() : "", panel = false, menu.clear();
        find = on;
        if (on && s.upNext > 0)
            Emit(UiCommand::CancelNext);
        if (on)
            LookLive();
        FillFind();
        context->Update();
        if (on)
            FocusFind();
        else if (Rml::Element* back = keyboard && !beforeFind.empty() ? El(beforeFind) : nullptr; back && back->IsVisible(true))
            back->Focus(true);
        else
            Unfocus();
    }

    Rml::Element* FirstRow() const
    {
        for (const char* id : { "found0", "onair0" })
            if (Rml::Element* e = El(id); e && e->IsVisible(true))
                return e;
        return nullptr;
    }

    void SubmitSearch()
    {
        if (Sought().find_first_not_of(' ') != std::string::npos)
            Emit(Twitch() ? UiCommand::SearchTwitch : UiCommand::Search, 0, Sought());
    }

    // The list a focused element is in, for the arrow keys: they stay in it
    const char* Column(const Rml::Element* e) const
    {
        for (const char* id : { "endleft", "endright", "found", "onair" })
            if (Within(e, id))
                return id;
        return nullptr;
    }

    void FillHome()
    {
        Words("openhead", text::OpenHead);
        Words("openhint", text::OpenHint);
        Words("choose", text::ChooseFile);
        Attribute("linkfield", "placeholder", text::LinkHint);
        Words("linkplay", text::PlayLink);
        El("linkplay")->SetClass("on", !Link().empty());
        Show("linkwhy", !s.linkProblem.empty());
        Words("linkwhy", s.linkProblem);
        Show("addon", !s.addOn.empty(), "flex");
        Words("addontext", s.addOn);
        Words("addonupdate", text::AddOnUpdate);
        Words("addonremove", text::AddOnRemove);
        Words("recenthead", text::RecentHead);
        Words("norecent", text::NoRecent);
        Show("norecent", s.recent.empty());
        Words("siteshead", text::SitesHead);
        Words("siteshint", s.siteNote.empty() ? text::SitesHint : s.siteNote);
        std::string sites;
        for (size_t k = 0; k < std::size(text::Sites); ++k)
            sites += "<button class=\"site\" id=\"site" + std::to_string(k) + "\" data-cmd=\"site\" data-arg=\"" + std::to_string(k) + "\" data-tip=\"" +
                     With(text::SiteTip, "{address}", text::Sites[k].shown) + "\"><span><span class=\"name\">" + text::Sites[k].name + "</span><span class=\"info\">" +
                     text::Sites[k].shown + "</span></span><img src=\"icon:out\"/></button>";
        Content("sites", sites);
        Words("findbtnwords", text::SearchVideos);
        Attribute("findbtn", "data-tip", text::FindTip);
        std::string cards;
        for (size_t k = 0; k < s.recent.size(); ++k)
        {
            const UiRecent& r = s.recent[k];
            const std::string picture = r.thumbnail ? "<img src=\"thumb:" + pictures[r.thumbnail] + "\"/>" : "<img src=\"icon:play\" class=\"none\"/>";
            cards += "<button class=\"card\" id=\"rec" + std::to_string(k) + "\" data-cmd=\"recent\" data-arg=\"" + std::to_string(k) +
                     "\"><div><span class=\"picture\">" + picture + "</span><span class=\"progress\"><div style=\"width: " +
                     Number(std::clamp(r.progress, 0.0f, 1.0f) * 100) + "%;\"/></span><span class=\"name\">" + Escape(r.title) +
                     "</span><span class=\"info\">" + Escape(r.detail) + "</span></div></button>";
        }
        Content("recent", cards);
    }

    Rml::ElementFormControl* Field() const { return static_cast<Rml::ElementFormControl*>(El("linkfield")); }
    std::string Link() const { return Field()->GetValue(); }
    bool Seeking() const { return context->GetFocusElement() == El("findfield"); }
    bool Typing() const { return Seeking() || context->GetFocusElement() == El("linkfield"); }
    bool Card() const { return !s.cardHead.empty(); }

    void FillCard()
    {
        document->SetClass("asking", Card()); // not "card": that is a recent entry's class
        Show("shade", Card(), "flex");
        // RmlUi gives a text box its tab-index on the element itself, which no style sheet rule overrides
        Style("linkfield", "tab-index", Card() || find ? "none" : "auto");
        Show("cardlink", !s.cardLink.empty());
        Words("cardlink", s.cardLink);
        Show("cardmore", !s.cardMore.empty());
        Words("cardmore", s.cardMore);
        Words("cardhead", s.cardHead);
        Words("cardtext", s.cardText);
        document->SetClass("signing", s.signing);
        Show("sign", s.signing && !s.signCode.empty());
        if (s.signing)
        {
            Words("step1", text::SignStep1);
            Words("signopenwords", text::SignOpen);
            Words("step2", text::SignStep2);
            Words("signcode", s.signCode);
            Words("signcopy", !s.signCode.empty() && copied == s.signCode ? text::Copied : text::CopyCode);
            Words("step3", text::SignStep3);
            Words("fact1", text::SignFact1);
            Words("fact2", text::SignFact2);
            Words("fact3", text::SignFact3);
            Words("signwait", With(text::SignWaiting, "{n}", s.signMinutes));
        }
        else
            Words("signcode", ""), copied.clear();
        Show("cardbar", s.cardShare >= 0);
        Slider("cardfill", nullptr, s.cardShare);
        Show("cardyes", !s.cardYes.empty());
        Words("cardyes", s.cardYes);
        Show("cardno", !s.cardNo.empty());
        Words("cardno", s.cardNo);
    }

    bool Animating() const { return s.animate && !s.open && !document->IsClassSet("compact"); }

    void Update(double seconds)
    {
        if (std::exchange(figureMoves, Animating()) && figureMoves) // not the time it stood still
            figureTime += seconds - now;
        SetFigureTime(figureTime);
        now = seconds;
        if (activity || s.open != wasOpen)
            lastActivity = now;
        activity = false;
        if (!s.open)
            panel = false, menu.clear(), drag.clear();
        const bool switched = s.open != wasOpen;
        if (switched && s.open)
            Field()->SetValue("");
        wasOpen = s.open;
        // a message takes the focus from what it covers; neither it nor Home or the player leaves it on a hidden button,
        // where Tab would go on among the hidden ones
        const bool changed = Changed("cardkind", s.cardHead + '\n' + s.cardYes);
        const Rml::Element* focus = context->GetFocusElement();
        const bool inCard = Within(focus, "shade");
        const bool leaves = changed && !Card(), keys = keyboard;
        if (Card() && focus && !inCard && focus != document)
            beforeCard = focus->GetId(), beforeKeys = keyboard;
        if (switched || (changed && (Card() || inCard)) || (Card() && focus != document && !inCard))
            Unfocus();
        if (find && (switched || s.started != started) && Within(context->GetFocusElement(), "find"))
            Unfocus();
        if (switched || s.started != started)
            find = false, started = s.started, beforeCard.clear();
        TakePictures();
        if (Card())
            menu.clear(), panel = false;

        document->SetClass("home", !s.open);
        document->SetClass("playing", s.open);
        document->SetClass("compact", width / scale < 1000 || height / scale < 620);
        document->SetClass("short", height / scale < 560);
        Words("appname", text::AfterMark);
        Attribute("backbtn", "data-tip", text::Back);
        Attribute("minbtn", "data-tip", text::Minimise);
        Attribute("maxbtn", "data-tip", s.maximised ? text::Restore : text::Maximise);
        Attribute("maximg", "src", s.maximised ? "icon:restore" : "icon:maximise");
        Attribute("closebtn", "data-tip", text::Close);

        if (!s.open)
            FillHome();
        FillEnd();
        const bool byKeys = keyboard;
        FillFind();
        FollowInside(byKeys);
        if (atEnd != s.ended)
        {
            atEnd = s.ended;
            const bool within = Within(context->GetFocusElement(), "end");
            context->Update();
            if (atEnd && !Card() && !find)
                El("again")->Focus(keyboard);
            else if (!atEnd && within)
                Unfocus();
        }
        if (find && s.upNext > 0) // nothing starts while the user searches
            Emit(UiCommand::CancelNext);
        if (const bool on = s.upNext > 0; std::exchange(counting, on) != on && atEnd && !Card() && !find)
        {
            context->Update();
            if (const Rml::Element* e = context->GetFocusElement(); (on && !(keyboard && Within(e, "endright"))) || !e || e == document || !e->IsVisible(true))
                El(on ? "playnow" : "again")->Focus(keyboard);
        }
        if (leaves && !beforeCard.empty())
        {
            context->Update();
            if (Rml::Element* back = El(beforeCard); back && back->IsVisible(true))
                back->Focus(keyboard = keys || beforeKeys);
            beforeCard.clear();
        }
        const bool hours = s.duration >= 3600;
        document->SetClass("live", s.live);
        Words("now", s.live ? text::Live : Clock(s.position, hours));
        Words("total", Clock(s.duration, hours));
        const double length = s.duration > 0 ? s.duration : 1;
        Slider("played", "seekthumb", s.position / length);
        Slider("buffered", nullptr, s.buffered / length);
        Words("title", s.title);
        Words("detail", s.detail);
        Attribute("back10", "data-tip", text::Back10);
        Attribute("fwd30", "data-tip", text::Forward30);
        Show("prevbtn", s.inList, "flex");
        Show("nextbtn", s.inList, "flex");
        El("prevbtn")->SetClass("off", !s.previous);
        El("nextbtn")->SetClass("off", !s.next);
        Attribute("prevbtn", "data-tip", text::Previous);
        Attribute("nextbtn", "data-tip", text::Next);
        Attribute("playimg", "src", s.ended ? "icon:again" : s.paused ? "icon:play" : "icon:pause");
        Attribute("playbtn", "data-tip", s.ended ? text::PlayAgainTip : s.paused ? text::Play : text::Pause);
        Words("fpsbtn", std::to_string(OutputFps()) + " " + text::Fps);
        El("fpsbtn")->SetClass("on", panel);
        Attribute("fpsbtn", "data-tip", text::Smoothness);
        Attribute("tracksbtn", "data-tip", text::Tracks);
        Words("speedbtn", Number(s.speed) + "x");
        Attribute("speedbtn", "data-tip", text::Speed);
        Attribute("muteimg", "src", s.muted ? "icon:muted" : "icon:speaker");
        Attribute("mutebtn", "data-tip", s.muted ? text::Unmute : text::Mute);
        Attribute("volume", "data-tip", std::string(text::Volume) + " " + std::to_string(std::lround(s.volume * 100)) + "%");
        Slider("volumefill", "volumethumb", s.muted ? 0 : s.volume);
        Attribute("fsimg", "src", s.fullscreen ? "icon:windowed" : "icon:fullscreen");
        Attribute("fsbtn", "data-tip", s.fullscreen ? text::LeaveFullscreen : text::Fullscreen);

        Show("panel", s.open && panel);
        FillPanel();
        Show("qualbtn", !s.qualities.empty());
        Words("qualbtn", s.quality >= 0 && s.quality < static_cast<int>(s.qualities.size()) ? s.qualities[s.quality] : "");
        Attribute("qualbtn", "data-tip", text::Quality);
        document->SetClass("link", !s.qualities.empty());
        FillMenus();
        FillCard();
        Show("error", s.open && !s.error.empty());
        Words("errorhead", text::ErrorHead);
        Words("errortext", s.error);
        Words("erroropen", text::OpenAnother);
        const std::string toast = !s.notice.empty() ? s.notice : s.buffering ? text::Loading : "";
        Show("toast", s.open && !toast.empty());
        Words("toast", toast);

        const bool overControls = Within(context->GetHoverElement(), "head") || Within(context->GetHoverElement(), "foot") ||
                                  Within(context->GetHoverElement(), "panel") || find;
        hidden = s.open && !s.paused && !s.buffering && !Card() && s.error.empty() && s.notice.empty() && !panel && menu.empty() && drag.empty() &&
                 !(keyboard && focused) && !overControls &&
                 now - lastActivity > HideAfter;
        document->SetClass("hidden", hidden);
        context->Update();
        // Space and Enter would press what is not there any more. RmlUi itself gives the focus of what was hidden to its parent.
        if (const Rml::Element* e = context->GetFocusElement();
            !hidden && e && e != document && (!e->IsVisible(true) || (keyboard && e->GetComputedValues().tab_index() == Rml::Style::TabIndex::None)))
            Unfocus();
        PlaceRingAndTip();
        context->Update();
    }

    static bool Within(const Rml::Element* e, const char* id)
    {
        for (; e; e = e->GetParentNode())
            if (e->GetId() == id)
                return true;
        return false;
    }

    // The focus frame (after keyboard use) and the tip of the element under the pointer or in focus.
    void PlaceRingAndTip()
    {
        const float dp = scale;
        Rml::Element* focus = context->GetFocusElement();
        if (focus == document || !focus || !focus->IsVisible(true))
            focus = nullptr;
        focused = focus;
        const bool ring = keyboard && focus && !hidden;
        Show("ring", ring);
        if (ring)
        {
            const Rml::Vector2f at = focus->GetAbsoluteOffset(Rml::BoxArea::Border), size = focus->GetBox().GetSize(Rml::BoxArea::Border);
            const float out = 4 * dp;
            const float x0 = (std::max)(at.x - out, 0.0f), y0 = (std::max)(at.y - out, 0.0f);
            const float x1 = (std::min)(at.x + size.x + out, float(width)), y1 = (std::min)(at.y + size.y + out, float(height));
            Style("ring", "left", Number(x0) + "px");
            Style("ring", "top", Number(y0) + "px");
            Style("ring", "width", Number(x1 - x0) + "px");
            Style("ring", "height", Number(y1 - y0) + "px");
        }

        Rml::Element* hover = context->GetHoverElement();
        while (hover && !hover->HasAttribute("data-tip"))
            hover = hover->GetParentNode();
        if (hover != hovered)
        {
            hovered = hover;
            hoverSince = now;
        }
        const bool seeking = hover && hover->GetId() == "seek" && s.duration > 0;
        Rml::Element* of = hover && (seeking || now - hoverSince >= TipAfter) ? hover : ring && focus->HasAttribute("data-tip") ? focus : nullptr;
        Show("tip", of && !hidden);
        if (!of || hidden)
            return;
        const Rml::Vector2f at = of->GetAbsoluteOffset(Rml::BoxArea::Border), size = of->GetBox().GetSize(Rml::BoxArea::Border);
        float centre = at.x + size.x / 2;
        std::string words = of->GetAttribute<Rml::String>("data-tip", "");
        if (seeking)
        {
            const float x = drag == "seek" || of == hover ? static_cast<float>(mouseX) : centre;
            words = Clock(std::clamp((x - at.x) / size.x, 0.0f, 1.0f) * s.duration, s.duration >= 3600);
            centre = std::clamp(x, at.x, at.x + size.x);
        }
        Words("tip", words);
        context->Update(); // for the tip's size
        const Rml::Vector2f tip = El("tip")->GetBox().GetSize(Rml::BoxArea::Border);
        const float above = at.y - tip.y - 8 * dp;
        Style("tip", "left", Number(std::clamp(centre - tip.x / 2, 4 * dp, (std::max)(4 * dp, width - tip.x - 4 * dp))) + "px");
        Style("tip", "top", Number(above >= 0 ? above : at.y + size.y + 8 * dp) + "px");
    }

    void OpenMenu(const std::string& which)
    {
        const std::string was = menu;
        menu = menu == which ? "" : which;
        FillMenus();
        context->Update();
        if (keyboard)
        {
            Rml::Element* first = menu.empty() ? El(was == "quality" ? "qualbtn" : was + "btn")
                                               : El(menu == "tracks" ? "sub-1" : menu == "speed" ? "spd50" : "qual0");
            if (first)
                first->Focus(true);
        }
    }

    void Skip(double by)
    {
        if (!s.live)
            Emit(UiCommand::Seek, std::clamp(s.position + by, 0.0, (std::max)(s.duration, 0.0)));
    }
    void Volume(double v)
    {
        Emit(UiCommand::SetVolume, std::clamp(v, 0.0, 1.0));
        if (s.muted)
            Emit(UiCommand::SetMuted, 0);
    }
    void Neural()
    {
        if (s.neuralUnavailable.empty())
            Emit(UiCommand::SetNeural, !s.neural);
    }
    void SpeedStep(int by)
    {
        if (s.live)
            return;
        int at = 0;
        for (int k = 0; k < static_cast<int>(std::size(Speeds)); ++k)
            if (std::abs(Speeds[k] - s.speed) < std::abs(Speeds[at] - s.speed))
                at = k;
        Emit(UiCommand::SetSpeed, Speeds[std::clamp(at + by, 0, static_cast<int>(std::size(Speeds)) - 1)]);
    }

    // What a press on an element with data-cmd does.
    void Press(const std::string& cmd, double arg)
    {
        const int k = static_cast<int>(arg);
        if (cmd == "play")
            Emit(s.paused ? UiCommand::Play : UiCommand::Pause);
        else if (cmd == "video")
        {
            if (!menu.empty())
                OpenMenu(menu);
            else if (s.open && s.error.empty())
                Press("play", 0);
        }
        else if (cmd == "skip")
            Skip(arg);
        else if (cmd == "panel")
        {
            OpenFind(false);
            panel = !panel;
            menu.clear();
        }
        else if (cmd == "tracks" || cmd == "speed" || cmd == "quality")
            OpenMenu(cmd);
        else if (cmd == "sub" || cmd == "aud" || cmd == "spd" || cmd == "qual")
        {
            Emit(cmd == "sub"   ? UiCommand::SetSubtitleTrack
                 : cmd == "aud" ? UiCommand::SetAudioTrack
                 : cmd == "spd" ? UiCommand::SetSpeed
                                : UiCommand::SetQuality,
                 arg);
            OpenMenu(menu);
        }
        else if (cmd == "link")
            SubmitLink();
        else if (cmd == "find")
            OpenFind(!find);
        else if (cmd == "search")
            SubmitSearch();
        else if (cmd == "cancelsearch")
        {
            if (Inside())
                Emit(UiCommand::OpenInside);
            else if (Found().loading)
                Emit(Twitch() ? UiCommand::StopTwitch : UiCommand::CancelSearch);
            else
                SubmitSearch();
        }
        else if (cmd == "listagain" && !s.more.error.empty())
            Emit(UiCommand::ListAgain);
        else if (cmd == "listed" && k < static_cast<int>(s.more.rows.size()))
            Emit(UiCommand::PlayListed, k, s.more.rows[k].link);
        else if (cmd == "found" && k < static_cast<int>(Found().rows.size()))
            OpenRow(k);
        else if (cmd == "side")
            Side(k == 1);
        else if (cmd == "leave" && Inside())
            Emit(UiCommand::LeaveInside);
        else if (cmd == "site" && k < static_cast<int>(std::size(text::Sites)))
            Emit(UiCommand::OpenSite, k);
        else if (cmd == "next" && s.next)
            Emit(UiCommand::NextVideo);
        else if (cmd == "previous" && s.previous)
            Emit(UiCommand::PreviousVideo);
        else if (cmd == "cancelnext")
            Emit(UiCommand::CancelNext);
        else if (cmd == "connect")
            Emit(UiCommand::ConnectAccount);
        else if (cmd == "signout")
            Emit(UiCommand::SignOut);
        else if (cmd == "signopen")
            Emit(UiCommand::OpenSignIn);
        else if (cmd == "signcopy")
            copied = s.signCode, Emit(UiCommand::CopyCode);
        else if (cmd == "onair" && k < static_cast<int>(s.onAir.rows.size()))
            Emit(UiCommand::PlayLive, k, s.onAir.rows[k].link);
        else if (cmd == "more")
            Emit(UiCommand::CardMore);
        else if (cmd == "yes")
            Emit(UiCommand::CardYes);
        else if (cmd == "no")
            Emit(UiCommand::CardNo);
        else if (cmd == "update")
            Emit(UiCommand::UpdateAddOn);
        else if (cmd == "remove")
            Emit(UiCommand::RemoveAddOn);
        else if (cmd == "gen" && CanGenerate(k))
        {
            Emit(UiCommand::SetGenerator, k);
            if (s.multiplier > s.generators[k].maxCount)
                Emit(UiCommand::SetMultiplier, s.generators[k].maxCount);
        }
        else if (cmd == "mult" && k <= MaxCount())
            Emit(UiCommand::SetMultiplier, k);
        else if (cmd == "up")
            Emit(UiCommand::SetUpscale, k);
        else if (cmd == "sharp" && !s.sharpenFailed)
            Emit(UiCommand::SetSharpen, k);
        else if (cmd == "neural")
            Neural();
        else if (cmd == "mute")
            Emit(UiCommand::SetMuted, !s.muted);
        else if (cmd == "full")
            Emit(UiCommand::SetFullscreen, !s.fullscreen);
        else if (cmd == "open")
            Emit(UiCommand::OpenFileDialog);
        else if (cmd == "recent" && k < static_cast<int>(s.recent.size()))
            Emit(UiCommand::OpenRecent, k, s.recent[k].path);
        else if (cmd == "home")
            Emit(UiCommand::GoHome);
        else if (cmd == "minimise")
            Emit(UiCommand::Minimise);
        else if (cmd == "maximise")
            Emit(UiCommand::ToggleMaximise);
        else if (cmd == "close")
            Emit(UiCommand::Close);
    }

    void SubmitLink()
    {
        if (!Link().empty())
            Emit(UiCommand::OpenLink, 0, Link());
    }

    // What was said about the box's text no longer holds once it changes.
    template <typename Work> void Change(Work work)
    {
        const std::string before = Link();
        work();
        if (!s.linkProblem.empty() && Link() != before)
            Emit(UiCommand::LinkEdited);
    }

    // The keys the link box edits with; everything it types arrives through Ui::Text.
    void Edit(int key, bool ctrl, bool shift)
    {
        using namespace Rml::Input;
        const KeyIdentifier id = key == VK_LEFT              ? KI_LEFT
                                 : key == VK_RIGHT           ? KI_RIGHT
                                 : key == VK_HOME            ? KI_HOME
                                 : key == VK_END             ? KI_END
                                 : key == VK_BACK            ? KI_BACK
                                 : key == VK_DELETE          ? KI_DELETE
                                 : ctrl && key == 'A'        ? KI_A
                                 : ctrl && key == 'V'        ? KI_V
                                                             : KI_UNKNOWN;
        if (id != KI_UNKNOWN)
            Change([&] { context->ProcessKeyDown(id, (ctrl ? KM_CTRL : 0) | (shift ? KM_SHIFT : 0)); });
    }

    static Rml::Element* Command(Rml::Element* e)
    {
        while (e && !e->HasAttribute("data-cmd"))
            e = e->GetParentNode();
        return e;
    }

    void ProcessEvent(Rml::Event& event) override
    {
        Rml::Element* e = Command(event.GetTargetElement());
        if (!e)
            return;
        const std::string cmd = e->GetAttribute<Rml::String>("data-cmd", "");
        if (event.GetId() == Rml::EventId::Dblclick)
        {
            if (cmd == "video" && s.open)
                Press("full", 0);
        }
        // the panel, menus and error card lie in the video area but are not the video
        else if (cmd != "video" || event.GetTargetElement() == e)
            Press(cmd, std::atof(e->GetAttribute<Rml::String>("data-arg", "0").c_str()));
    }

    void Drag()
    {
        Rml::Element* slider = El(drag);
        const float x0 = slider->GetAbsoluteOffset(Rml::BoxArea::Border).x, w = slider->GetBox().GetSize(Rml::BoxArea::Border).x;
        const double part = std::clamp((mouseX - x0) / (std::max)(w, 1.0f), 0.0f, 1.0f);
        if (drag == "seek" && s.live)
            return;
        if (drag == "seek")
            Emit(UiCommand::Seek, part * s.duration);
        else if (drag == "volume")
            Volume(part);
        else if (drag == "sharpness")
            Emit(UiCommand::SetSharpenStrength, part);
        else
            Emit(UiCommand::SetNeuralStrength, part);
    }

    // not Element::Blur, which hands the focus to the parent, where Space and Enter would be swallowed
    void Unfocus()
    {
        document->Focus();
        keyboard = false;
    }

    bool MoveFocus(bool back)
    {
        keyboard = true;
        context->ProcessKeyDown(Rml::Input::KI_TAB, back ? Rml::Input::KM_SHIFT : 0);
        if (Rml::Element* now_ = context->GetFocusElement(); now_ && now_ != document)
            now_->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest, Rml::ScrollAlignment::Nearest));
        return true;
    }

    void GoRight() // on the end card
    {
        for (const char* id : { "more0", "moreagain" })
            if (Rml::Element* e = El(id); e && e->IsVisible(true))
            {
                e->Focus(true);
                return;
            }
    }

    void Key(int key, bool ctrl, bool shift)
    {
        activity = true;
        eaten = false;
        if (key == VK_SHIFT || key == VK_CONTROL || key == VK_MENU)
            return;
        if (hidden) // any key brings the controls back, so that Tab can reach them
        {
            hidden = false;
            document->SetClass("hidden", false);
        }
        context->Update();
        if (key == VK_TAB)
        {
            MoveFocus(shift);
            return;
        }
        if (Typing()) // no shortcut fires while the user types
        {
            if (key == VK_ESCAPE)
                Unfocus();
            else if (key == VK_RETURN)
                Seeking() ? SubmitSearch() : SubmitLink();
            else if (Rml::Element* first = key == VK_DOWN && Seeking() ? FirstRow() : nullptr)
                keyboard = true, first->Focus(true);
            else if (key == VK_UP && Seeking() && s.accountOffered)
                keyboard = true, El(twitch ? "findtw" : "findyt")->Focus(true);
            else
                Edit(key, ctrl, shift);
            return;
        }
        if (key == VK_ESCAPE && Card())
        {
            Emit(UiCommand::CardNo);
            return;
        }
        if (key == VK_ESCAPE)
        {
            if (!menu.empty())
                OpenMenu(menu);
            else if (find && Inside())
                Emit(UiCommand::LeaveInside);
            else if (find)
                OpenFind(false);
            else if (panel)
            {
                panel = false;
                if (keyboard)
                    El("fpsbtn")->Focus(true);
            }
            else if (s.upNext > 0)
                Emit(UiCommand::CancelNext);
            else if (s.ended)
                Emit(UiCommand::GoHome);
            else if (s.fullscreen)
                Emit(UiCommand::SetFullscreen, 0);
            else
                Unfocus();
            return;
        }
        Rml::Element* focus = keyboard ? context->GetFocusElement() : nullptr;
        const std::string id = focus ? focus->GetId() : "";
        const bool arrow = key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN;
        if (arrow && focus && focus->IsClassSet("slider"))
        {
            const int way = key == VK_RIGHT || key == VK_UP ? 1 : -1;
            if (id == "seek")
                Skip(way > 0 ? 30 : -10);
            else if (id == "volume")
                Volume(s.volume + 0.05 * way);
            else if (id == "sharpness")
                Emit(UiCommand::SetSharpenStrength, std::clamp(s.sharpenStrength + 0.05 * way, 0.0, 1.0));
            else
                Emit(UiCommand::SetNeuralStrength, std::clamp(s.neuralStrength + 0.05 * way, 0.0, 1.0));
            return;
        }
        if ((key == VK_UP || key == VK_DOWN) && !menu.empty())
        {
            MoveFocus(key == VK_UP);
            return;
        }
        if (s.ended && !Card() && !find && !focus && (arrow || key == VK_RETURN))
        {
            keyboard = true;
            El(s.upNext > 0 ? "playnow" : "again")->Focus(true);
            if (key == VK_RIGHT)
                GoRight();
            if (key == VK_RETURN)
                context->ProcessKeyDown(KeyId(key), 0);
            return;
        }
        if (arrow && !Card() && (id == "findyt" || id == "findtw"))
        {
            if (key == VK_DOWN)
                FocusFind();
            else if (key != VK_UP)
                El(key == VK_LEFT ? "findyt" : "findtw")->Focus(true);
            return;
        }
        if (arrow && !Card() && id == "findback")
        {
            if (Rml::Element* first = key == VK_DOWN ? FirstRow() : nullptr)
                first->Focus(true);
            return;
        }
        if (const char* column = arrow && !Card() ? Column(focus) : nullptr)
        {
            if (key == VK_UP || key == VK_DOWN)
            {
                MoveFocus(key == VK_UP);
                if (!Within(context->GetFocusElement(), column))
                    El(id)->Focus(true);
            }
            else if (key == VK_RIGHT && std::string(column) == "endleft")
                GoRight();
            else if (key == VK_LEFT && std::string(column) == "endright")
                El("again")->Focus(true);
            else if (key == VK_LEFT && std::string(column) == "found" && Inside())
                Emit(UiCommand::LeaveInside);
            else if (const size_t row = std::atoi(id.c_str() + 5); key == VK_RIGHT && std::string(column) == "found" && row < Found().rows.size() && Found().rows[row].opens)
                OpenRow(row);
            return;
        }
        if ((key == VK_RETURN || key == VK_SPACE) && focus && focus != document && !focus->IsClassSet("slider"))
        {
            context->ProcessKeyDown(KeyId(key), 0);
            return;
        }
        if (ctrl && key == 'V' && paste)
            Emit(UiCommand::PasteLink, 0, paste());
        if (ctrl && key != 'O')
            return;
        if (key == 'O')
            Press("open", 0);
        if (key == 'Y' && !Card())
            Press("find", 0), eaten = true;
        if (!s.open || Card())
            return;
        switch (key)
        {
        case VK_SPACE:
        case 'K': Press("play", 0); break;
        case VK_LEFT: Skip(-10); break;
        case VK_RIGHT: Skip(30); break;
        case VK_UP: Volume(s.volume + 0.05); break;
        case VK_DOWN: Volume(s.volume - 0.05); break;
        case 'M': Press("mute", 0); break;
        case 'F':
        case VK_F11: Press("full", 0); break;
        case 'G': Press("panel", 0); break;
        case 'S': Press("tracks", 0); break;
        case 'N': Neural(); break;
        case VK_NEXT:
        case VK_PRIOR:
            if (!find)
                Press(key == VK_NEXT ? "next" : "previous", 0);
            break;
        case VK_OEM_4: SpeedStep(-1); break;
        case VK_OEM_6: SpeedStep(1); break;
        case VK_BACK: Press("home", 0); break;
        }
    }
};

Ui::Ui(ID3D12Device* device, DXGI_FORMAT targetFormat, const std::filesystem::path& dir, std::function<void(const std::string&)> log,
       std::function<std::string()> paste)
    : _impl(std::make_unique<Impl>())
{
    Impl& i = *_impl;
    i.system.log = log;
    i.system.paste = paste;
    i.paste = std::move(paste);
    i.files.dir = dir;
    i.render = std::make_unique<RenderDx12>(device, targetFormat, std::move(log));
    Rml::SetSystemInterface(&i.system);
    Rml::SetFileInterface(&i.files);
    Rml::SetRenderInterface(i.render.get());
    if (!Rml::Initialise())
        throw std::runtime_error("the UI library did not start");
    i.cut = RegisterCutDecorator();
    i.figure = RegisterFigure();
    i.context = Rml::CreateContext("player", { 1, 1 });
    if (!i.context)
        throw std::runtime_error("the UI library did not start");
    for (const char* font : { "Inter-Regular", "Inter-Medium", "Inter-SemiBold", "ChakraPetch-Medium", "ChakraPetch-SemiBold", "ChakraPetch-Bold" })
        if (!Rml::LoadFontFace(std::string("fonts/") + font + ".ttf"))
            throw std::runtime_error(std::string("the UI font ") + font + " is missing");
    i.document = i.context->LoadDocument("player.rml");
    if (!i.document)
        throw std::runtime_error("the UI's player.rml is missing or broken");
    i.document->AddEventListener(Rml::EventId::Click, &i);
    i.document->AddEventListener(Rml::EventId::Dblclick, &i);
    i.document->Show();
    Resize(1280, 720, 1);
}

Ui::~Ui() = default;

void Ui::Resize(int width, int height, float scale)
{
    Impl& i = *_impl;
    i.width = (std::max)(width, 1);
    i.height = (std::max)(height, 1);
    i.render->SetViewport(i.width, i.height);
    if (scale != i.scale)
    {
        i.scale = scale;
        i.render->IconScale = scale;
        Rml::ReleaseTextures(); // icons are drawn anew at their new size
        i.context->SetDensityIndependentPixelRatio(scale);
    }
    i.context->SetDimensions({ i.width, i.height });
}

// Letters the two families lack (file and track names): Windows' own fonts, each loaded when a name first needs it,
// because reading them all takes 0.4 s.
void Ui::Impl::Fonts(const std::string& text)
{
    if (std::all_of(text.begin(), text.end(), [](unsigned char c) { return c < 0xD6; })) // below Hebrew: nothing to do
        return;
    std::wstring wide(MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), wide.data(), int(wide.size()));
    struct Script
    {
        const wchar_t* file;
        wchar_t first, last;
    };
    static constexpr Script scripts[] = {
        { L"segoeui.ttf", 0x0590, 0x08FF }, { L"segoeui.ttf", 0xFB1D, 0xFDFF }, { L"segoeui.ttf", 0xFE70, 0xFEFC }, // Hebrew, Arabic
        { L"LeelawUI.ttf", 0x0E00, 0x0E7F },                                                                         // Thai
        { L"YuGothM.ttc", 0x3040, 0x30FF },                                                                          // Japanese kana
        { L"msyh.ttc", 0x3000, 0x303F },    { L"msyh.ttc", 0x3400, 0x9FFF },    { L"msyh.ttc", 0xFF00, 0xFF60 },    // Han
        { L"seguiemj.ttf", 0x2600, 0x27BF }, { L"seguiemj.ttf", 0xD83C, 0xD83E },                                   // emoji
        { L"malgun.ttf", 0x1100, 0x11FF },  { L"malgun.ttf", 0x3130, 0x318F },  { L"malgun.ttf", 0xAC00, 0xD7AF },  // Korean
    };
    for (const Script& s : scripts)
    {
        if (fonts.contains(s.file) || std::none_of(wide.begin(), wide.end(), [&](wchar_t c) { return c >= s.first && c <= s.last; }))
            continue;
        fonts.insert(s.file);
        wchar_t windows[MAX_PATH] {};
        GetWindowsDirectoryW(windows, MAX_PATH);
        const std::filesystem::path path = std::filesystem::path(windows) / L"Fonts" / s.file;
        std::error_code error;
        if (std::filesystem::exists(path, error))
            Rml::LoadFontFace(reinterpret_cast<const char*>(path.u8string().c_str()), true);
    }
}

void Ui::Update(const UiState& state, double seconds)
{
    Impl& i = *_impl;
    for (const std::string* text : { &state.title, &state.detail, &state.error, &state.notice, &state.cardText })
        i.Fonts(*text);
    i.Fonts(i.Link());
    i.Fonts(i.Sought());
    i.Fonts(state.channel);
    i.Fonts(state.insideHead);
    for (const UiList* list : { &state.more, &state.found, &state.onAir, &state.twitch, &state.inside })
        for (const UiRow& r : list->rows)
            i.Fonts(r.title), i.Fonts(r.detail);
    for (const auto* list : { &state.audioTracks, &state.subtitleTracks })
        for (const std::string& text : *list)
            i.Fonts(text);
    for (const UiRecent& r : state.recent)
    {
        i.Fonts(r.title);
        i.Fonts(r.detail);
    }
    _impl->s = state;
    _impl->Update(seconds);
}

void Ui::Render(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target, uint64_t submit, uint64_t completed)
{
    _impl->render->Begin(list, target, submit, completed);
    _impl->context->Render();
    _impl->render->End();
}

void Ui::MouseMove(int x, int y)
{
    Impl& i = *_impl;
    if (std::abs(x - i.mouseX) + std::abs(y - i.mouseY) > 1)
        i.activity = true;
    i.mouseX = x;
    i.mouseY = y;
    i.context->ProcessMouseMove(x, y, 0);
    if (!i.drag.empty())
        i.Drag();
}

void Ui::MouseDown(int button)
{
    Impl& i = *_impl;
    i.activity = true;
    i.keyboard = false;
    i.context->Update();
    i.context->ProcessMouseButtonDown(button, 0);
    if (button != 0)
        return;
    for (Rml::Element* e = i.context->GetHoverElement(); e; e = e->GetParentNode())
        if (e->IsClassSet("slider"))
        {
            i.drag = e->GetId();
            i.Drag();
            break;
        }
}

void Ui::MouseUp(int button)
{
    _impl->activity = true;
    if (button == 0)
        _impl->drag.clear();
    _impl->context->ProcessMouseButtonUp(button, 0);
}

void Ui::MouseWheel(float notches)
{
    Impl& i = *_impl;
    i.activity = true;
    const Rml::Element* hover = i.context->GetHoverElement();
    if (!i.s.open || Impl::Within(hover, "panel") || Impl::Within(hover, "tracksmenu") || Impl::Within(hover, "speedmenu") || Impl::Within(hover, "find") || Impl::Within(hover, "end"))
        i.context->ProcessMouseWheel(Rml::Vector2f(0, -notches), 0);
    else
        i.Volume(i.s.volume + 0.05 * notches);
}

void Ui::MouseLeave()
{
    _impl->mouseX = _impl->mouseY = -1;
    _impl->context->ProcessMouseLeave();
}

void Ui::Key(int key, bool ctrl, bool shift) { _impl->Key(key, ctrl, shift); }

bool Ui::Typing() const { return _impl->Typing(); }

void Ui::Text(uint32_t codepoint)
{
    if (_impl->eaten) // until the next key: more than one while it is held down, and another letter on other keyboards
        return;
    if (codepoint < 32 || (codepoint >= 127 && codepoint < 160) || (codepoint >= 0xD800 && codepoint < 0xE000) || !_impl->Typing())
        return;
    _impl->activity = true;
    _impl->Change([&] { _impl->context->ProcessTextInput(static_cast<Rml::Character>(codepoint)); });
}

std::vector<UiCommand> Ui::TakeCommands() { return std::exchange(_impl->commands, {}); }

bool Ui::Animating() const { return _impl->Animating(); }
bool Ui::CursorHidden() const { return _impl->hidden; }

bool Ui::Find(const std::string& id, int& x, int& y) const
{
    Rml::Element* e = _impl->El(id);
    if (!e || !e->IsVisible(true))
        return false;
    const Rml::Vector2f at = e->GetAbsoluteOffset(Rml::BoxArea::Border), size = e->GetBox().GetSize(Rml::BoxArea::Border);
    x = static_cast<int>(at.x + size.x / 2);
    y = static_cast<int>(at.y + size.y / 2);
    return true;
}

std::string Ui::Focused() const
{
    const Rml::Element* e = _impl->context->GetFocusElement();
    return e && e != _impl->document ? e->GetId() : "";
}

bool Ui::DragArea(int x, int y) const
{
    const Impl& i = *_impl;
    const Rml::Element* e = i.context->GetElementAtPoint({ float(x), float(y) });
    return e && Impl::Within(e, "head") && !Impl::Command(const_cast<Rml::Element*>(e));
}
