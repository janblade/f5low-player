#include "Ui.h"
#include "Art.h"
#include "Figure.h"
#include "player/Logic.h"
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
    double figureTime = 0.6; // coming in; it stands still while nobody looks
    Rml::Context* context = nullptr;
    Rml::ElementDocument* document = nullptr;

    UiState s;
    std::vector<UiCommand> commands;
    std::map<std::string, std::string> cache; // what an element was last given
    std::map<std::shared_ptr<const Image>, std::string> pictures; // shown now: the renderer's names for them
    unsigned nextPicture = 0;

    bool find = false; // the search shows: beside a video, or on Home as a source's Browse
    bool twitch = false;    // and there the side of a source with an account: Twitch's, on Home also Crunchyroll's
    int sought = player::SourceYouTube; // whose words are in its field
    std::string words[player::Sources]; // of those that do not show, on Home
    std::string insideShown; // the page opened from a row of it that shows; empty: none
    struct Opened
    {
        std::string page, link; // on this page (as insideShown) this row was opened
    };
    std::vector<Opened> way;  // to where it is, for the way back
    bool forward = false;     // the next page is one of those, not one gone back to
    bool insideWaits = false; // it had no row to give the focus to
    std::string insideOf;   // back on a page: the row that was opened there
    int started = 0;
    bool atEnd = false;
    std::string beforeCard, beforeFind; // what had the focus
    bool beforeKeys = false; // and whether the keyboard put it there
    bool counting = false;   // the next video of a playlist starts soon
    std::string copied;      // the sign-in code that was copied
    enum class To
    {
        View,  // its first control
        Field, // the search
        Tabs
    };
    struct // where the focus goes once this place shows
    {
        bool on = false;
        int source = 0, tab = -1;
        To to = To::View;
    } going;
    std::string folderShown; // the folder that was open
    bool folderWaits = false; // it had no row to give the focus to
    std::string removing;    // the entry of the Remove button that shows
    int refocus = -1;        // the card that gets the focus once the one before it is gone
    size_t refocusOf = 0;    // how many there were
    bool pointing = false;   // the mouse was used last, not the keys
    int fills = 0;
    UiInView inView;         // as it was told
    int looked = -1;         // the source with an account that was asked since it shows
    bool eaten = false;      // the key that opened the search types nothing into it
    bool panel = false, keyboard = false, activity = true, begun = false, hidden = false, wasOpen = false;
    std::string menu; // "tracks", "speed", "quality" or none
    std::string drag; // the slider being dragged
    int width = 1, height = 1;
    float scale = 0;
    int mouseX = -1, mouseY = -1;
    const Rml::Element* wheeled = nullptr; // compared only
    float wheelTo = 0;                     // where the wheel is taking it
    ULONGLONG wheelAt = 0;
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
        for (const UiList* list : { &s.more, &s.found, &s.onAir, &s.twitch, &s.inside })
            for (const UiRow& r : list->rows)
                now_.insert(r.picture);
        now_.insert(s.inside.picture);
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
        bool opens = false, live = false;
        std::string tag {}; // on the picture
        std::string text {};
        bool here = false;
    };
    std::map<std::string, std::vector<std::string>> links; // of the rows as they are drawn
    static std::string RowRml(const std::string& id, size_t k, const std::string& name, const Line& l)
    {
        const std::string n = std::to_string(k);
        const std::string start = "<button class=\"" + name + (l.here ? " on" : "") + "\" id=\"" + id + n + "\" data-cmd=\"" + l.cmd + "\" data-arg=\"" + n + "\">";
        if (name == "chip")
            return start + Escape(l.title) + "</button>";
        if (name == "lrow")
            return start + "<span class=\"name\">" + Escape(l.title) + "</span><span class=\"info\">" + Escape(l.live ? text::LiveRecent : !l.detail.empty() ? l.detail : l.length) + "</span>" +
                   (l.opens ? "<img src=\"icon:chevron\" class=\"chevron\"/>" : "") + "</button>";
        if (name == "hero" || name == "feature")
            return start + "<span class=\"heropic\"><img id=\"" + id + "pic" + n + "\" class=\"none\" src=\"icon:play\"/><span class=\"herofade\"/></span><span class=\"herowords\"><span class=\"name\">" + Escape(l.title) +
                   "</span><span class=\"info\">" + Escape(l.detail) + "</span><span class=\"text\">" + Escape(l.text) + "</span></span></button>";
        return start + "<span class=\"" + name + "pic\"><img id=\"" + id + "pic" + n + "\" class=\"none\" src=\"icon:play\"/>" +
               (l.tag.empty() ? "" : "<span class=\"tag\">" + Escape(l.tag) + "</span>") + (l.length.empty() ? "" : "<span class=\"length\">" + Escape(l.length) + "</span>") +
               (l.progress < 0 ? "" : "<span class=\"progress\"><div style=\"width: " + Number(std::clamp(l.progress, 0.0f, 1.0f) * 100) + "%;\"/></span>") +
               "</span><span class=\"words\"><span class=\"name\">" + Escape(l.title) + "</span>" +
               (l.detail.empty() ? "" : "<span class=\"info\">" + Escape(l.detail) + "</span>") + "</span>" + (l.opens && (name == "row" || name == "onair") ? "<img class=\"goes\" src=\"icon:arrow\"/>" : "") + "</button>";
    }

    // The first sentence stands out
    static std::string Message(const std::string& words)
    {
        const size_t end = words.find(". ");
        return "<div class=\"strong\">" + Escape(words.substr(0, end == words.npos ? end : end + 1)) + "</div>" + (end == words.npos ? "" : "<div>" + Escape(words.substr(end + 2)) + "</div>");
    }

    void Rows(const char* id, const char* kind, const std::vector<Line>& lines)
    {
        std::string rml;
        for (size_t k = 0; k < lines.size(); ++k)
            rml += RowRml(id, k, kind, lines[k]);
        Draw(id, id, rml, lines);
    }

    // A source's page on Home: its sections, each in its own way. The rows are numbered through
    void Sections(const char* box, const char* id, const char* cmd, const UiList& list)
    {
        static constexpr const char *kinds[] = { "lrow", "tile", "tile", "row", "chip", "tall", "tall", "hero", "feature" }, *groups[] = { "list", "grid", "posters", "list", "chips", "posters", "grid", "list", "list" }; // by player::RowsAs
        std::vector<Line> lines = Lines(list, cmd);
        for (Line& l : lines)
            if (l.live)
                l.tag = std::exchange(l.length, {});
        std::vector<UiSection> all = list.sections;
        if (all.empty())
            all.push_back({ .rows = lines.size() });
        std::string rml;
        if (list.about) // one show's: what it is beside its rows
            rml = "<div id=\"about\"><div id=\"aboutframe\"><img id=\"aboutpic\" class=\"none\" src=\"icon:play\"/></div><div id=\"aboutside\"><h1 id=\"abouthead\">" + Escape(s.insideHead) +
                  "</h1><div id=\"aboutline\">" + Escape(list.line) + "</div><div id=\"abouttext\">" + Escape(list.text) + "</div>";
        size_t k = 0;
        for (const UiSection& part : all)
        {
            const int as = std::clamp(part.as, 0, static_cast<int>(std::size(kinds)) - 1);
            if (!part.head.empty())
                rml += "<div class=\"parthead\"><h2>" + Escape(part.head) + "</h2><span>" + Escape(part.hint) + "</span></div>";
            if (part.rows == 0 && !part.none.empty() && list.error.empty())
                rml += "<div class=\"message\">" + Message(part.none) + "</div>";
            rml += std::string("<div class=\"") + groups[as] + "\">";
            for (const size_t end = (std::min)(k + part.rows, lines.size()); k < end; ++k)
                rml += RowRml(id, k, kinds[as], lines[k]);
            rml += "</div>";
        }
        if (list.about)
            rml += "</div></div>";
        lines.resize(k);
        const bool rebuilt = Draw(box, id, rml, lines);
        if (list.about)
            Picture("aboutpic", list.picture, rebuilt);
    }

    void Picture(const std::string& id, const std::shared_ptr<const Image>& picture, bool rebuilt)
    {
        if (rebuilt)
            cache.erase(id + " src");
        if (!picture) // none yet, or not kept any more
        {
            if (const auto at = cache.find(id + " src"); at == cache.end() || !at->second.starts_with("thumb:") || !El(id))
                return;
            Attribute(id.c_str(), "src", "icon:play");
            El(id)->SetClass("none", true);
            return El(id)->SetClass("wide", false);
        }
        if (!El(id))
            return;
        Attribute(id.c_str(), "src", "thumb:" + pictures[picture]);
        El(id)->SetClass("none", false);
        El(id)->SetClass("wide", picture->width > picture->height); // it is not drawn out in an upright frame
    }

    // Pictures come in later one by one: they are set on their rows, which are not built anew under the user's hands
    bool Draw(const char* box, const char* id, const std::string& rml, const std::vector<Line>& lines) // true: built anew
    {
        const auto at = cache.find(box);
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
            const std::string had = Within(focus, box) && focus->GetId().starts_with(id) ? focus->GetId().substr(strlen(id)) : "";
            const size_t row = had.empty() || had.find_first_not_of("0123456789") != std::string::npos ? before.size() : std::stoul(had);
            const bool keys = keyboard;
            Content(box, rml);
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
            Picture(id + std::string("pic") + std::to_string(k), lines[k].picture, rebuilt);
        return rebuilt;
    }
    static std::vector<Line> Lines(const UiList& list, const char* cmd)
    {
        std::vector<Line> lines;
        for (const UiRow& r : list.rows)
            lines.push_back({ cmd, r.title, r.detail, r.length, r.picture, r.progress, r.link, r.opens, r.live, {}, r.text, r.here });
        return lines;
    }

    // A show's text has room for three lines, and RmlUi's own "..." is for one: the most words that fit, and "..."
    void CutAbout()
    {
        Rml::Element* e = El("abouttext");
        if (!e || !e->IsVisible(true))
            return;
        const std::string room = std::to_string(e->GetClientWidth()) + ' ' + std::to_string(scale);
        if (e->GetAttribute<Rml::String>("data-cut", "") == room) // a list built anew has a new element
            return;
        const std::string& all = s.inside.text;
        const auto fits = [&](const std::string& words) {
            e->SetInnerRML(Escape(words));
            context->Update();
            return e->GetScrollHeight() <= e->GetClientHeight() + 1;
        };
        if (!fits(all))
        {
            std::vector<size_t> ends; // behind each word; behind each letter where there are no spaces
            for (size_t k = 1; k < all.size(); ++k)
                if (all[k] == ' ' || (all.find(' ') == std::string::npos && (all[k] & 0xC0) != 0x80))
                    ends.push_back(k);
            size_t low = 0, high = ends.size(); // the first that does not fit
            while (low < high)
                if (const size_t middle = (low + high) / 2; fits(all.substr(0, ends[middle]) + "..."))
                    low = middle + 1;
                else
                    high = middle;
            fits((low ? all.substr(0, ends[low - 1]) : "") + "...");
        }
        e->SetAttribute("data-cut", room);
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
            recent.push_back({ "recent", r.title, r.detail, "", r.thumbnail, r.progress, r.path });
        std::vector<Line> few(recent.begin(), recent.begin() + (std::min<size_t>)(recent.size(), document->IsClassSet("short") ? 0 : document->IsClassSet("compact") ? 2 : 3));
        Show("minihead", channel && !few.empty());
        const std::string recents = With(text::EndRecents, "{source}", std::string(text::SourceNames[std::clamp(s.endSource, 0, 3)]));
        Words("minihead", recents);
        Rows("minis", "mini", channel ? few : std::vector<Line>());
        Words("morehead", s.next ? text::NextInList : channel ? With(text::MoreFrom, "{channel}", s.channel) : recents);
        const std::string note = !channel ? (!recent.empty() ? "" : s.endSource == player::SourceLocal ? text::NoRecent : text::NoRecentOf[std::clamp(s.endSource, 0, player::Sources - 1)])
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
    bool In() const { return s.connected; }
    bool Crunchyroll() const { return !s.open && s.source == player::SourceCrunchyroll; }
    const text::Service& Said() const { return text::WordsOf(Crunchyroll() ? player::SourceCrunchyroll : player::SourceTwitch); }
    bool Inside() const { return s.opened && (Twitch() ? In() : !s.open); } // of YouTube on Home only
    const UiList& Found() const { return Inside() ? s.inside : Twitch() ? s.twitch : s.found; } // what #found shows

    std::string PageIn() const { return !Inside() ? "" : s.insidePage.empty() ? "?" : s.insidePage; }
    void OpenInside(const std::string& link)
    {
        if (link == insideShown) // the button of the page that is there already
            return;
        way.push_back({ insideShown, link }), forward = true;
        Emit(UiCommand::OpenInside, 0, link);
    }

    // Into a list opened from a row, from there into another one, and back out: the focus goes along
    void FollowInside(bool keys)
    {
        const std::string page = PageIn();
        const bool fresh = page != insideShown;
        if (!find || (!fresh && !insideWaits))
            return;
        context->Update();
        if (fresh)
        {
            insideOf.clear();
            const auto from = std::find_if(way.rbegin(), way.rend(), [&](const Opened& o) { return o.page == page; });
            if (!std::exchange(forward, false) && from != way.rend())
                insideOf = from->link, way.erase(from.base() - 1, way.end());
        }
        if (!page.empty())
        {
            Rml::Element *first = FirstRow(), *to = nullptr;
            for (const std::string& link : { insideOf, page }) // where it was left; else the one that says which of several this is
                for (size_t k = 0; k < s.inside.rows.size() && !to && !link.empty(); ++k)
                    if (s.inside.rows[k].link == link)
                        to = El("found" + std::to_string(k));
            if (keys && (fresh || context->GetFocusElement() == El("findback")))
                (to ? to : first ? first : El("findback"))->Focus(keyboard = true);
            if (to && !insideOf.empty())
                to->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest, Rml::ScrollAlignment::Nearest));
            insideWaits = !first && s.inside.loading;
        }
        else
        {
            insideWaits = false;
            const auto look = [&](const char* id, const std::vector<UiRow>& from) {
                for (size_t k = 0; k < from.size(); ++k)
                    if (Rml::Element* row = from[k].link == insideOf ? El(id + std::to_string(k)) : nullptr; row && row->IsVisible(true))
                    {
                        if (keys)
                            row->Focus(keyboard = true);
                        row->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest, Rml::ScrollAlignment::Nearest));
                        return true; // the same show may be in several rows
                    }
                return false;
            };
            if (!Twitch())
                look("chip", s.channels);
            else if (!look("found", Found().rows))
                look("onair", s.onAir.rows);
        }
        insideShown = page;
    }

    void OpenRow(size_t k)
    {
        const UiRow& row = Found().rows[k];
        if (row.opens)
            OpenInside(row.link);
        else
            Emit(UiCommand::PlayFound, static_cast<double>(k), row.link);
    }

    void FocusFind() // where the search begins
    {
        context->Update();
        for (const char* id : { "findfield", "connect", "addonget", "found0", "findback" })
            if (Rml::Element* e = El(id); e && e->IsVisible(true))
            {
                e->Focus(keyboard);
                return;
            }
    }

    void Turn(int source) // each has its own words in the field
    {
        if (source == sought)
            return;
        auto* field = static_cast<Rml::ElementFormControl*>(El("findfield"));
        words[sought] = field->GetValue();
        field->SetValue(words[source]);
        sought = source;
        twitch = source != player::SourceYouTube;
        insideShown = PageIn(), way.clear(), forward = false;
    }

    void Side(bool other)
    {
        twitch = other;
        sought = other ? player::SourceTwitch : player::SourceYouTube;
        FillFind();
        FocusFind();
        LookLive();
    }

    void LookLive()
    {
        if ((Crunchyroll() ? !Blocked() : Twitch()) && In())
            Emit(UiCommand::LookLive);
    }

    void FillFind()
    {
        Show("find", find, "flex");
        document->SetClass("finding", find && !s.open);
        document->SetClass("covered", find && s.open);
        Style("findfield", "tab-index", Card() ? "none" : "auto");
        if (!find)
            return;
        if (s.open)
            Style("find", "bottom", Number(El("foot")->GetBox().GetSize(Rml::BoxArea::Border).y) + "px");
        else
            Style("find", "bottom", "auto");
        Words("findhead", text::SearchVideos);
        Attribute("findclose", "data-tip", text::Close);
        const bool side = Twitch(), in = In(), within = Inside();
        const text::Service& said = Said();
        const UiList& list = Found();
        const bool home = !s.open;
        Show("findtabs", !home && s.accountOffered && !within, "flex");
        Words("findyt", text::TabYouTube);
        Words("findtw", text::TabTwitch);
        El("findyt")->SetClass("on", !side);
        El("findtw")->SetClass("on", side);
        const bool lacks = home && !side && !s.addOnWhy.empty();
        Show("addonpane", lacks);
        Words("addonneed", With(text::AddOnNeedHead, "{source}", std::string(text::SourceNames[player::SourceYouTube])));
        Words("addonwhy", s.addOnWhy);
        Words("addonget", text::AddOnGet);
        Words("addonnone", s.addOn.empty() ? text::AddOnNone : s.addOn);
        Show("findbox", !lacks && !within && (!side || in), "flex");
        Show("findback", !lacks && within, "flex");
        const bool words = Sought().find_first_not_of(' ') != std::string::npos;
        Words("findbackwords", s.deeper ? text::BackOne : !side ? text::BackToChannels : Crunchyroll() && !(words && s.twitch.done) ? text::BackToRows : text::BackToResults);
        Show("insidehead", home && !lacks && within && !list.about);
        Words("insidehead", s.insideHead);
        Attribute("findfield", "placeholder", side ? said.hint : home ? text::YouTubeHint : text::FindHint);
        Attribute("findfield", "maxlength", home && !side ? "20000" : "100"); // a link may be longer than words
        Words("findgo", text::FindGo);
        El("findgo")->SetClass("on", words);
        // where the results are not in the way: before a search, and when its words are gone
        const bool account = side && !within && !list.loading && (!in || !words || !list.done);
        const bool start = home && !side && !within && !list.loading && (!words || !list.done); // the same for YouTube: the channels watched here
        const std::string none = !list.sections.empty() && !list.sections[0].none.empty() ? list.sections[0].none : side ? text::TwitchNone : text::FindNone;
        const bool failed = !list.error.empty() && !account && !start;
        const std::string note = list.loading                             ? std::string(within && !side ? text::Loading : side ? said.wait : text::FindWait)
                                 : account                                ? std::string(said.start)
                                 : failed                                 ? std::string(within ? text::ListFailed : text::FindFailed) + " " + list.error
                                 : home && !side && !s.linkProblem.empty() ? s.linkProblem
                                 : start                                  ? std::string(text::YouTubeStart)
                                 : !list.done                             ? std::string(text::FindStart)
                                 : home && (within || list.rows.empty())  ? std::string() // the page says it
                                 : list.rows.empty()                      ? none
                                 : within                                 ? s.insideHead
                                 : side                                   ? std::string(said.pick)
                                                                          : With(text::FindCount, "{n}", static_cast<int>(list.rows.size()));
        Show("findnote", !lacks && (!side || in) && !note.empty());
        El("findnote")->SetClass("message", home && failed);
        Content("findnote", home && failed ? Message(note) : Escape(note));
        Show("found", !lacks && !account);
        FillAccount(account);
        Show("findcancel", !lacks && (list.loading ? !within : failed && (words || within))); // from inside, Back is the way out
        Words("findcancel", list.loading ? text::Cancel : text::TryAgain);
        Show("watched", start && !s.channels.empty());
        Words("watchedhead", text::ChannelsHead);
        Words("watchednote", text::ChannelsNote);
        std::vector<Line> chips;
        for (const UiRow& r : home ? s.channels : std::vector<UiRow>())
            chips.push_back({ .cmd = "chip", .title = r.title, .link = r.link });
        Rows("chip", "chip", chips);
        const bool site = home && !side && !within && !lacks && !list.loading;
        Show("openyt", site, "flex");
        Words("openytwords", text::OpenYouTube);
        Attribute("openyt", "data-tip", With(text::SiteTip, "{address}", text::Sites[0].shown));
        Show("openytnote", site && !s.siteNote.empty());
        Words("openytnote", s.siteNote);
        if (home)
            Sections("foundrows", "found", "found", start ? UiList() : list);
        else
            Beside("foundrows", "found", list, side);
    }

    // Which rows are on screen, of the one list that shows
    UiInView Seen() const
    {
        const bool plain = s.open && Twitch(); // no pictures there
        struct
        {
            const char *box, *view; // view: what scrolls it
            UiInView::List list;
            bool pictures;
        } const lists[] = { { "foundrows", "found", Inside() ? UiInView::Inside : Twitch() ? UiInView::Account : UiInView::Found, !plain },
                            { "onair", "onair", UiInView::OnAir, !plain },
                            { "rec", "view", UiInView::Recent, true },
                            { "more", "more", UiInView::More, true } };
        for (const auto& l : lists)
        {
            Rml::Element *box = El(l.box), *view = El(l.view);
            if (!l.pictures || !box->IsVisible(true))
                continue;
            const float top = view->GetAbsoluteOffset(Rml::BoxArea::Padding).y, bottom = top + view->GetClientHeight();
            UiInView seen { l.list, 0, 0 };
            int k = 0;
            const auto look = [&](const auto& self, Rml::Element* e) -> void {
                for (int n = 0; n < e->GetNumChildren(); ++n)
                {
                    Rml::Element* const c = e->GetChild(n);
                    if (c->GetTagName() != "button")
                    {
                        self(self, c);
                        continue;
                    }
                    const float y = c->GetAbsoluteOffset(Rml::BoxArea::Border).y;
                    if (y < bottom && y + c->GetBox().GetSize(Rml::BoxArea::Border).y > top)
                        seen.first = seen.end ? seen.first : k, seen.end = k + 1;
                    ++k;
                }
            };
            look(look, box);
            if (seen.end)
                return seen;
        }
        return {};
    }

    // The same beside a video: one row each. Twitch's have no picture there, so what stands on it goes into the words
    void Beside(const char* box, const char* id, const UiList& list, bool plain)
    {
        std::vector<Line> lines = Lines(list, id);
        std::string rml;
        for (size_t k = 0; k < lines.size(); ++k)
        {
            Line& l = lines[k];
            if (plain)
                l.picture = nullptr;
            if (plain && !l.length.empty())
                l.detail = l.live ? l.length + (l.detail.empty() ? "" : " \xC2\xB7 " + l.detail) : (l.detail.empty() ? "" : l.detail + " \xC2\xB7 ") + l.length, l.length.clear();
            rml += RowRml(id, k, plain ? "onair" : "row", l);
        }
        Draw(box, id, rml, lines);
    }

    void FillAccount(bool shown)
    {
        Show("acct", shown, "flex");
        if (!shown)
            return;
        const bool in = In(), home = !s.open;
        const text::Service& said = Said();
        El("acct")->SetClass("pane", home && !in);
        Show("accthead", in || home);
        const bool drawn = home && in && !s.onAir.sections.empty(); // with its own head
        Show("acctop", !drawn && !(in && Crunchyroll()), home ? "flex" : "block"); // its rows have their own heads
        Words("accthead", !home ? text::AcctHead : in ? text::LiveHead : said.head);
        Show("acctline", in && !home, "flex"); // on Home beside the tabs
        Words("pane1", said.fact1);
        Words("pane2", said.fact2);
        Words("pane3", said.fact3);
        Words("acctname", With(said.named, "{name}", s.accountName));
        Words("signout", text::SignOut);
        const char* offer = home ? said.pane : said.offer;
        const std::string note = !s.onAir.error.empty() ? s.onAir.error + (in ? "" : std::string(" ") + offer)
                                 : !in                  ? offer
                                 : s.onAir.loading && s.onAir.rows.empty() ? said.wait
                                 : !s.onAir.done         ? "" // nobody was asked yet
                                 : s.onAir.rows.empty()  ? drawn ? "" : text::LiveNone
                                 : !home && s.onAir.rows.size() >= 20 ? With(text::LiveFirst, "{n}", static_cast<int>(s.onAir.rows.size()))
                                                        : "";
        Show("acctnote", !note.empty());
        Words("acctnote", note);
        Show("acctagain", in && !s.onAir.error.empty() && !s.onAir.loading);
        Words("acctagain", text::TryAgain);
        Show("connect", !in);
        Words("connect", said.connect);
        Show("onair", in);
        if (home)
            Sections("onair", "onair", "onair", in ? s.onAir : UiList());
        else
            Beside("onair", "onair", in ? s.onAir : UiList(), true);
    }

    void OpenFind(bool on)
    {
        if (!s.open) // the field is not there while a list is open: Arrive sees to it
            return Go(s.source == player::SourceTwitch && !Blocked() ? player::SourceTwitch : player::SourceYouTube, player::TabBrowse, To::Field);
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

    bool Blocked() const { return (s.source == player::SourceCrunchyroll || s.source == player::SourceTwitch) && !s.accountOffered; } // it cannot work on this PC
    bool Shows(int source, int tab) const { return !s.open && !Blocked() && s.source == source && s.tab == tab; }

    static std::string Row(const char* id, size_t k, const char* cmd, const UiRow& r, bool folder)
    {
        const std::string n = std::to_string(k);
        return "<button class=\"lrow\" id=\"" + (id + n) + "\" data-cmd=\"" + cmd + "\" data-arg=\"" + n + "\"" + (folder ? std::string(" data-tip=\"") + text::FolderTip + "\"" : "") + ">" +
               (folder ? "<img src=\"icon:folder\" class=\"i20\"/>" : "") + "<span class=\"name\">" + Escape(r.title) + "</span><span class=\"info\">" +
               Escape(folder ? r.detail : r.length) + "</span>" + (folder ? "<img src=\"icon:chevron\" class=\"chevron\"/>" : "") + "</button>";
    }

    void FillHome()
    {
        // the bar and the tabs are one stop each for Tab: the one in focus, else the one that is picked
        const Rml::Element* focus = context->GetFocusElement();
        const std::string at = focus ? focus->GetId() : "";
        const auto stops = [&](const std::string& name, int picked, int count) {
            const int in = at.size() == name.size() + 1 && at.starts_with(name) ? at.back() - '0' : picked;
            for (int k = 0; k < count; ++k)
            {
                const std::string id = name + std::to_string(k);
                El(id)->SetClass("on", k == picked);
                Style(id.c_str(), "tab-index", k == in && !Card() ? "auto" : "none");
            }
        };
        std::string sources, tabs;
        for (int k = 0; k < player::Sources; ++k)
            sources += "<button class=\"src\" id=\"src" + std::to_string(k) + "\" data-cmd=\"source\" data-arg=\"" + std::to_string(k) + "\" data-tip=\"" +
                       With(With(text::SourceTip, "{name}", std::string(text::SourceNames[k])), "{n}", k + 1) + "\">" + text::SourceNames[k] + "</button>";
        Content("sources", sources);
        stops("src", s.source, player::Sources);
        const int tabCount = static_cast<int>(std::size(text::TabNames));
        for (int k = 0; k < tabCount; ++k)
            tabs += "<button class=\"tab\" id=\"tab" + std::to_string(k) + "\" data-cmd=\"tab\" data-arg=\"" + std::to_string(k) + "\" data-tip=\"" +
                    With(text::TabTip, "{name}", std::string(text::TabNames[k])) + "\">" + text::TabNames[k] + "</button>";
        Content("tabs", tabs);
        stops("tab", s.tab, tabCount);
        Show("tabrow", !Blocked(), "flex");
        const bool account = (s.source == player::SourceTwitch || (Crunchyroll() && !Blocked())) && In();
        Show("homename", account);
        Words("homename", s.accountName.empty() ? std::string(Said().nameless) : With(Said().named, "{name}", s.accountName));
        Show("homeout", account);
        Words("homeout", text::SignOut);

        Show("blocked", Blocked());
        Words("blockedhead", s.source == player::SourceTwitch ? text::SourceNames[s.source] : text::CrunchyBlockedHead);
        Words("blockedtext", !s.blocked.empty() ? s.blocked : s.source == player::SourceTwitch ? text::TwitchBlocked : text::CrunchyBlockedBuild);

        const bool recents = !Blocked() && s.tab == player::TabRecents && !find; // not connected, Crunchyroll has the same on both tabs
        Show("recents", recents);
        if (recents)
        {
            Show("norecent", s.recent.empty() && s.recentKnown);
            Show("recentagain", s.recentFailed);
            Words("recentagain", text::TryAgain);
            const bool note = s.recentFixed && !s.recentNote.empty();
            Words("norecent", note ? s.recentNote : text::NoRecentOf[s.source]);
            Show("recentnote", note && !s.recent.empty());
            Words("recentnote", s.recentNote);
            std::vector<Line> cards;
            for (const UiRecent& r : s.recent)
                cards.push_back({ .cmd = "recent", .title = r.title, .detail = r.detail, .picture = r.thumbnail, .progress = r.progress, .link = r.path, .tag = r.live ? text::Live : "" });
            Rows("rec", "tile", cards);
            Show("clearlist", !s.recent.empty() && !s.recentFixed, "inline-block");
            Words("clearlist", text::ClearList);
            Words("recremovewords", text::RemoveRecent);
            Attribute("recremove", "data-tip", text::RemoveTip);
        }

        const bool local = Shows(player::SourceLocal, player::TabBrowse);
        Show("local", local && s.folder.empty(), "flex");
        Show("inside", local && !s.folder.empty());
        if (!local)
            return;
        Words("choose", text::OpenFile);
        Attribute("choose", "data-tip", text::OpenFileTip);
        Words("drophint", text::DropHint);
        Words("foldershead", text::FoldersHead);
        Show("foldersnone", s.folders.empty());
        Words("foldersnone", text::FoldersNone);
        std::string rows;
        for (size_t k = 0; k < s.folders.size(); ++k)
            rows += Row("folder", k, "folder", s.folders[k], true);
        Content("folder", rows);

        Words("linkhead", text::LinkHead);
        Attribute("linkfield", "placeholder", text::LinkHint);
        Words("linkplay", text::PlayLink);
        El("linkplay")->SetClass("on", !Link().empty());
        Show("linkwhy", !s.linkProblem.empty());
        Words("linkwhy", s.linkProblem);
        Words("linknote", text::LinkNote);
        Words("addontext", s.addOn.empty() ? text::AddOnNone : s.addOn);
        Words("addonupdate", s.addOn.empty() ? text::AddOnGet : text::AddOnUpdate);
        Show("addonremove", !s.addOn.empty());
        Words("addonremove", text::AddOnRemove);
        Words("siteshead", text::OtherSites);
        Words("siteshint", s.siteNote.empty() ? text::OtherSitesHint : s.siteNote);
        std::string sites;
        for (size_t k = 1; k < std::size(text::Sites); ++k) // the first is a source, and has its own button
            sites += "<button class=\"site\" id=\"site" + std::to_string(k) + "\" data-cmd=\"site\" data-arg=\"" + std::to_string(k) + "\" data-tip=\"" +
                     With(text::SiteTip, "{address}", text::Sites[k].shown) + "\"><span><span class=\"name\">" + text::Sites[k].name + "</span><span class=\"info\">" +
                     text::Sites[k].shown + "</span></span><img src=\"icon:out\"/></button>";
        Content("sites", sites);

        if (s.folder.empty())
            return;
        Words("folderbackwords", text::BackToFolders);
        Attribute("folderback", "data-tip", With(text::BackTip, "{name}", std::string(text::BackToFolders)));
        Words("foldername", s.folder);
        const int count = static_cast<int>(s.files.rows.size());
        Words("foldernote", s.files.loading        ? std::string(text::Loading)
                            : !s.files.error.empty() ? s.files.error
                            : !count                 ? std::string(text::FolderEmpty)
                            : s.filesMore > count    ? With(With(text::FolderFirst, "{n}", count), "{all}", s.filesMore)
                                                     : With(text::FindCount, "{n}", count));
        rows.clear();
        for (size_t k = 0; k < s.files.rows.size(); ++k)
            rows += Row("file", k, "file", s.files.rows[k], false);
        Content("file", rows);
    }

    // Into a folder, and out of it: the focus goes along
    void FollowFolder(bool keys)
    {
        const bool changed = s.folder != folderShown;
        if (!Shows(player::SourceLocal, player::TabBrowse) || (!changed && !folderWaits))
            return;
        context->Update();
        Rml::Element* to = nullptr;
        if (!s.folder.empty())
        {
            Rml::Element* first = El("file0");
            if (changed || context->GetFocusElement() == El("folderback"))
                to = first ? first : El("folderback");
            folderWaits = !first && s.files.loading;
        }
        else
        {
            folderWaits = false;
            for (size_t k = 0; k < s.folders.size(); ++k)
                if (s.folders[k].link == folderShown)
                    to = El("folder" + std::to_string(k));
        }
        folderShown = s.folder;
        if (to && keys && !Card())
            to->Focus(keyboard = true);
    }

    // Home's source and tab are the player's to change: the focus goes along when they show
    void Go(int source, int tab, To to)
    {
        if (source != s.source)
            Emit(UiCommand::PickSource, source);
        if (tab >= 0 && (source != s.source || tab != s.tab))
            Emit(UiCommand::PickTab, tab);
        going = { true, source, tab, to };
    }

    void Arrive()
    {
        if (s.fills != fills)
        {
            fills = s.fills;
            Field()->SetValue(s.fill);
            going = { true, player::SourceLocal, player::TabBrowse, To::Field };
        }
        if (!going.on || Card() || s.open || s.source != going.source || (going.tab >= 0 && s.tab != going.tab && !Blocked()))
            return;
        if (going.to == To::Field && find && Inside())
            return Emit(UiCommand::LeaveInside);
        going.on = false;
        if (going.to == To::Field && find)
            return keyboard = true, FocusFind(); // where there is a button instead of the field Enter presses it
        context->Update();
        const std::vector<Rml::Element*> all = Controls();
        Rml::Element* to = going.to == To::Field ? El("linkfield") : going.to == To::View && !all.empty() ? all.front() : El((Blocked() ? "src" : "tab") + std::to_string(Blocked() ? s.source : s.tab));
        if (const std::string id = to->GetId(); id.starts_with("tab") || id.starts_with("src")) // FillHome gave the one stop of its row to the one before
            Style(id.c_str(), "tab-index", "auto");
        to->Focus(keyboard = true);
    }

    // What the keyboard reaches in the view, in its order
    std::vector<Rml::Element*> Controls() const
    {
        std::vector<Rml::Element*> out;
        const auto look = [&](const auto& self, Rml::Element* e) -> void {
            if (!e->IsVisible())
                return;
            if (e->GetComputedValues().tab_index() == Rml::Style::TabIndex::Auto)
                out.push_back(e);
            else
                for (int k = 0; k < e->GetNumChildren(); ++k)
                    self(self, e->GetChild(k));
        };
        look(look, El(find ? "find" : "view"));
        return out;
    }

    // The nearest of them beside `from`, that way; null: there is none
    Rml::Element* Near(Rml::Element* from, int key) const
    {
        const bool upright = key == VK_UP || key == VK_DOWN, forth = key == VK_DOWN || key == VK_RIGHT;
        const auto span = [](Rml::Element* e, bool y) {
            const Rml::Vector2f at = e->GetAbsoluteOffset(Rml::BoxArea::Border), size = e->GetBox().GetSize(Rml::BoxArea::Border);
            return y ? std::pair(at.y, at.y + size.y) : std::pair(at.x, at.x + size.x);
        };
        const auto [low, high] = span(from, upright);
        const auto [left, right] = span(from, !upright);
        Rml::Element* best = nullptr;
        float least = 0;
        for (Rml::Element* e : Controls())
        {
            const auto [a, b] = span(e, upright);
            const auto [c, d] = span(e, !upright);
            const float away = forth ? a - high : low - b, aside = (std::max)({ c - right, left - d, 0.0f });
            if (e == from || away < -2 || (!upright && aside > 0))
                continue;
            const float cost = away + 3 * aside;
            if (!best || cost < least)
                best = e, least = cost;
        }
        return best;
    }

    void Reach(Rml::Element* e)
    {
        e->Focus(keyboard = true);
        e->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest, Rml::ScrollAlignment::Nearest));
    }

    // True: the key was one of Home's
    bool HomeKey(int key, bool ctrl)
    {
        if (ctrl && key >= '1' && key < '1' + player::Sources)
            return Go(key - '1', -1, To::View), true;
        if (ctrl && key == VK_TAB)
        {
            if (!Blocked())
                Go(s.source, 1 - s.tab, To::Tabs);
            return true;
        }
        Rml::Element* focus = context->GetFocusElement();
        while (focus && focus != document && focus->GetId().empty()) // a click gives it to the words inside a row
            focus = focus->GetParentNode();
        const std::string id = focus ? focus->GetId() : "";
        const bool bar = Within(focus, "sources"), tabs = Within(focus, "tabrow"), view = Within(focus, "view") || Within(focus, "find");
        if (key == VK_DELETE && focus && focus->IsClassSet("tile") && id.starts_with("rec"))
            return Remove(std::atoi(id.c_str() + 3)), true;
        if ((key == VK_LEFT || key == VK_RIGHT) && !Typing())
        {
            const int by = key == VK_RIGHT ? 1 : -1;
            const size_t row = id.starts_with("found") && focus->IsClassSet("lrow") ? std::atoi(id.c_str() + 5) : Found().rows.size();
            if (bar)
                Reach(El("src" + std::to_string(std::clamp(id.back() - '0' + by, 0, player::Sources - 1))));
            else if (tabs && key == VK_RIGHT && (id == "homeout" || (id == "tab1" && El("homeout")->IsVisible(true))))
                Reach(El("homeout"));
            else if (tabs)
                Reach(El(id == "homeout" || key == VK_RIGHT ? "tab1" : "tab0"));
            else if (Rml::Element* to = view ? Near(focus, key) : nullptr)
                Reach(to);
            else if (key == VK_RIGHT && row < Found().rows.size() && Found().rows[row].opens)
                OpenRow(row);
            return true;
        }
        if (key != VK_UP && key != VK_DOWN && key != VK_ESCAPE && key != VK_BACK)
            return false;
        const bool folder = Shows(player::SourceLocal, player::TabBrowse) && !s.folder.empty();
        const player::HomeAt at { .place = bar ? player::HomePlace::Bar : tabs ? player::HomePlace::Tabs : view ? player::HomePlace::View : player::HomePlace::None,
                                  .field = Typing(),
                                  .top = view && !Near(focus, VK_UP),
                                  .hasTabs = !Blocked(),
                                  .opened = folder || (find && Inside()) };
        switch (player::HomeStep(at, key == VK_UP ? player::HomeKey::Up : key == VK_DOWN ? player::HomeKey::Down : key == VK_ESCAPE ? player::HomeKey::Escape : player::HomeKey::Backspace))
        {
        case player::HomeGo::Bar: Reach(El("src" + std::to_string(s.source))); break;
        case player::HomeGo::Tabs: Reach(El("tab" + std::to_string(s.tab))); break;
        case player::HomeGo::View:
            if (const auto all = Controls(); !all.empty())
                Reach(all.front());
            break;
        case player::HomeGo::Move:
            if (Rml::Element* to = Near(focus, key))
                Reach(key == VK_UP && to == El("findgo") ? El("findfield") : to); // the field and its button are one thing
            break;
        case player::HomeGo::Back: Emit(folder ? UiCommand::LeaveFolder : UiCommand::LeaveInside); break;
        case player::HomeGo::Stay:
            if (Typing())
                return false; // the field's own key
            if (key == VK_ESCAPE && s.fullscreen)
                Emit(UiCommand::SetFullscreen, 0);
            break;
        }
        return true;
    }

    void Remove(size_t k)
    {
        if (k >= s.recent.size() || s.recentFixed || !Shows(s.source, player::TabRecents))
            return;
        refocus = keyboard ? static_cast<int>(k) : -1;
        refocusOf = s.recent.size();
        Emit(UiCommand::RemoveRecent, 0, s.recent[k].path);
    }

    // The entry is gone: the next one gets the focus, or the one before, or the tab
    void AfterRemove()
    {
        if (refocus < 0 || s.recent.size() == refocusOf)
            return;
        const int k = (std::min)(refocus, static_cast<int>(s.recent.size()) - 1);
        refocus = -1;
        if (!Shows(s.source, player::TabRecents))
            return;
        context->Update();
        Reach(El(k < 0 ? "tab0" : "rec" + std::to_string(k)));
    }

    // One Remove button, over the picture of the card under the pointer or in focus
    void PlaceRemove()
    {
        Rml::Element* card = nullptr;
        if (Shows(s.source, player::TabRecents) && !Card() && !s.recentFixed)
        {
            Rml::Element* e = pointing ? context->GetHoverElement() : keyboard ? context->GetFocusElement() : nullptr;
            if (Within(e, "recremove"))
                return;
            while (e && !e->IsClassSet("tile"))
                e = e->GetParentNode();
            card = e;
        }
        const size_t k = card ? std::atoi(card->GetId().c_str() + 3) : s.recent.size();
        Show("recremove", k < s.recent.size(), "flex");
        if (k >= s.recent.size())
            return;
        removing = s.recent[k].path;
        context->Update(); // for its width
        const Rml::Vector2f at = card->GetAbsoluteOffset(Rml::BoxArea::Border) - El("recents")->GetAbsoluteOffset(Rml::BoxArea::Padding);
        Style("recremove", "left", Number(at.x + card->GetBox().GetSize(Rml::BoxArea::Border).x - El("recremove")->GetBox().GetSize(Rml::BoxArea::Border).x) + "px");
        Style("recremove", "top", Number(at.y) + "px");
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
            const text::Service& said = text::WordsOf(s.signsTo);
            Words("step1", said.step1);
            Words("signopenwords", said.open);
            Words("step2", text::SignStep2);
            Words("signcode", s.signCode);
            Words("signcopy", !s.signCode.empty() && copied == s.signCode ? text::Copied : text::CopyCode);
            Words("step3", said.step3);
            Words("fact1", said.fact1);
            Words("fact2", said.fact2);
            Words("fact3", said.fact3);
            Words("signwait", With(said.waiting, "{n}", s.signMinutes));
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

    bool Animating() const { return s.animate && !s.open && !s.still; }

    void Update(double seconds)
    {
        if (std::exchange(figureMoves, Animating()) && figureMoves) // not the time it stood still
            figureTime += seconds - now;
        SetFigureTime(figureTime, s.still);
        now = seconds;
        const bool acts = std::exchange(begun, true) && activity; // the first of it is the start, not the user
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
            find = false, started = s.started, beforeCard.clear(), going.on = false;
        if (!s.open)
        {
            find = !Blocked() && s.source != player::SourceLocal && (s.tab == player::TabBrowse || (Crunchyroll() && !In()));
            if (find)
                Turn(s.source);
        }
        else if (sought == player::SourceCrunchyroll) // it has no side beside a video
            Turn(player::SourceYouTube);
        TakePictures();
        if (Card())
            menu.clear(), panel = false;

        document->SetClass("home", !s.open);
        document->SetClass("playing", s.open);
        document->SetClass("compact", width / scale < 1000 || height / scale < 620);
        document->SetClass("short", height / scale < 560);
        document->SetClass("narrow", width / scale < 760);
        Words("appname", text::AfterMark);
        Attribute("backbtn", "data-tip", text::Back);
        Attribute("minbtn", "data-tip", text::Minimise);
        Attribute("maxbtn", "data-tip", s.maximised ? text::Restore : text::Maximise);
        Attribute("maximg", "src", s.maximised ? "icon:restore" : "icon:maximise");
        Attribute("closebtn", "data-tip", text::Close);

        const bool byKeys = keyboard;
        if (!s.open)
            FillHome();
        FillEnd();
        FillFind();
        FollowInside(byKeys);
        FollowFolder(byKeys);
        AfterRemove();
        Arrive();
        // Twitch is asked who is live once its Browse shows, but not at the player's start by itself: only when it is used
        // Crunchyroll's Recents are the account's too
        const bool live = !s.open && (Crunchyroll() ? !Blocked() : find && Twitch()) && In();
        if (live && acts && looked != s.source)
            looked = s.source, LookLive();
        if (!live)
            looked = -1;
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
        if (find && s.open && s.upNext > 0) // nothing starts while the user searches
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
        CutAbout();
        for (const char* id : { "found", "onair" }) // the bar takes its room from the margin, not from the cards
            El(id)->SetClass("scrolls", El(id)->GetScrollHeight() > El(id)->GetClientHeight() + 1);
        // Space and Enter would press what is not there any more. RmlUi itself gives the focus of what was hidden to its parent.
        if (const Rml::Element* e = context->GetFocusElement();
            !hidden && e && e != document && (!e->IsVisible(true) || (keyboard && e->GetComputedValues().tab_index() == Rml::Style::TabIndex::None)))
            Unfocus();
        PlaceRemove();
        PlaceRingAndTip();
        context->Update();
        if (const UiInView at = Seen(); at != inView)
            Emit(UiCommand::InView, (inView = at).Number());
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
            Rml::Element* of = !s.open && Typing() ? focus->GetParentNode() : focus; // on Home a field and its button are one thing
            const Rml::Vector2f at = of->GetAbsoluteOffset(Rml::BoxArea::Border), size = of->GetBox().GetSize(Rml::BoxArea::Border);
            const float out = focus->IsClassSet("lrow") ? 0 : 4 * dp; // those lie close together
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
        else if (cmd == "lookagain")
            Emit(UiCommand::LookLive, 1);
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
        else if (cmd == "chip" && k < static_cast<int>(s.channels.size()))
            OpenInside(s.channels[k].link);
        else if (cmd == "getaddon")
            Emit(UiCommand::GetAddOn);
        else if (cmd == "onair" && k < static_cast<int>(s.onAir.rows.size()))
        {
            const UiRow& row = s.onAir.rows[k];
            if (row.opens)
                OpenInside(row.link);
            else
                Emit(UiCommand::PlayLive, k, row.link);
        }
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
        else if (cmd == "source")
            Emit(UiCommand::PickSource, k);
        else if (cmd == "tab")
            Emit(UiCommand::PickTab, k);
        else if (cmd == "clearlist")
            Emit(UiCommand::ClearRecent);
        else if (cmd == "removerecent")
        {
            for (size_t n = 0; n < s.recent.size(); ++n)
                if (s.recent[n].path == removing)
                    return Remove(n);
        }
        else if (cmd == "folder" && k < static_cast<int>(s.folders.size()))
            Emit(UiCommand::OpenFolder, k, s.folders[k].link);
        else if (cmd == "leavefolder")
            Emit(UiCommand::LeaveFolder);
        else if (cmd == "file" && k < static_cast<int>(s.files.rows.size()))
            Emit(UiCommand::PlayFile, k, s.files.rows[k].link);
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
        const std::string before = Link() + '\n' + Sought();
        work();
        if (!s.linkProblem.empty() && Link() + '\n' + Sought() != before)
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
        pointing = eaten = going.on = false;
        if (key == VK_SHIFT || key == VK_CONTROL || key == VK_MENU)
            return;
        if (hidden) // any key brings the controls back, so that Tab can reach them
        {
            hidden = false;
            document->SetClass("hidden", false);
        }
        context->Update();
        if (!s.open && !Card() && HomeKey(key, ctrl))
            return;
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
        if (ctrl && key == 'V' && paste && !Card())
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
    i.Fonts(state.accountName);
    i.Fonts(state.folder);
    for (const std::vector<UiRow>* rows : { &state.folders, &state.channels })
        for (const UiRow& r : *rows)
            i.Fonts(r.title);
    for (const UiRow& r : state.files.rows)
        i.Fonts(r.title);
    for (const UiList* list : { &state.more, &state.found, &state.onAir, &state.twitch, &state.inside })
    {
        for (const UiRow& r : list->rows)
            i.Fonts(r.title), i.Fonts(r.detail), i.Fonts(r.text);
        for (const UiSection& part : list->sections)
            i.Fonts(part.head), i.Fonts(part.hint);
        i.Fonts(list->line);
        i.Fonts(list->text);
    }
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
        i.activity = i.pointing = true;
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
    {
        // what scrolls up and down, not the row under the pointer that only goes sideways: RmlUi gives the wheel to either
        Rml::Element* page = i.context->GetHoverElement();
        for (; page; page = page->GetParentNode())
            if (page->GetComputedValues().overflow_y() == Rml::Style::Overflow::Auto && page->GetScrollHeight() > page->GetClientHeight())
                break;
        if (!page)
            return;
        const float at = page->GetScrollTop(), way = -notches * 80 * i.context->GetDensityIndependentPixelRatio();
        const ULONGLONG now = GetTickCount64();
        const bool goesOn = page == i.wheeled && now - i.wheelAt < 300 && (i.wheelTo - at) * way > 0; // still gliding there: further from where it was going
        i.wheelTo = std::clamp((goesOn ? i.wheelTo : at) + way, 0.0f, page->GetScrollHeight() - page->GetClientHeight());
        i.wheeled = page, i.wheelAt = now;
        page->ScrollTo({ page->GetScrollLeft(), i.wheelTo }, Rml::ScrollBehavior::Auto);
    }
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

std::string Ui::Shown(const std::string& id) const
{
    const Rml::Element* e = _impl->El(id);
    return e ? e->GetInnerRML() : "";
}

bool Ui::DragArea(int x, int y) const
{
    const Impl& i = *_impl;
    const Rml::Element* e = i.context->GetElementAtPoint({ float(x), float(y) });
    return e && Impl::Within(e, "head") && !Impl::Command(const_cast<Rml::Element*>(e));
}
