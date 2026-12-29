#pragma once
// What a source of videos is to the player: Local, YouTube, Twitch, Crunchyroll. Each is one Source, and the player asks it for everything through
// here. The list of them is fixed at link time (Links.h: LinkBackend). The player keeps the threads, cancelling, the
// add-on, the pictures' download, the file with the key, the window and the playback.
//
// A source touches none of these, nor the log, and starts nothing by itself: it only answers. Its answers are not trusted; Checked
// goes over them. Its calls block, are made on the player's worker threads (ready: on any), stop within a second of
// `cancel` with youtube::Cancelled, and else throw a sentence for the user. An empty function: it has no such thing.
#include "Logic.h"
#include "youtube/YouTube.h"

namespace player
{
struct Row // of a page: something to play, or another page
{
    std::string id; // to play: its page's link, one the source claims. Else what Source::open takes
    std::string title, detail;
    double duration = 0; // seconds; 0: unknown
    double watched = -1; // how much of it, 0..1; below 0: unknown
    bool live = false;
    std::string picture; // for LinkBackend::picture: a video's page, or an address on one of Source::pictureHosts; empty: none
    bool opens = false;
    std::string head; // opens: what stands over that page while it is on its way, or has no head of its own
    std::string text; // AsHero and AsFeature: some words under the detail
    bool instead = false; // opens: in the place of the page it is on, so that Back leads past that one
    bool here = false;    // it is what this page shows: one of several to pick from
};

struct Section
{
    int as = AsList; // RowsAs
    std::string head, hint;
    std::string none; // what it says without rows; the first sentence stands out
    std::vector<Row> rows;
};

struct Page // drawn from top to bottom
{
    std::string head;
    // of one show, beside its rows: a line under the head, some words, and an upright picture. Any of them there: it is one
    std::string line, text, picture;
    bool About() const { return !line.empty() || !text.empty() || !picture.empty(); }
    std::vector<Section> sections;
    std::vector<Row> Rows() const; // of all sections, in their order
};

// The pictures to have while the rows first..end - 1 are on screen, each once: theirs, then as many rows' after them, then before them
std::vector<std::string> PicturesAt(const std::vector<Row>& rows, int first, int end);

struct Resolved
{
    youtube::Video video;
    std::vector<Row> list; // of a link to a playlist: what is in it, and video.link is the first one's
    std::string refused;   // not empty: it cannot be played here, and this says why. Then there is no video
};

struct Readiness
{
    enum State
    {
        Ready,
        NeedsAddOn,
        NeedsSignIn,
        CannotWork,
    } state = Ready;
    std::string why; // CannotWork: a sentence. For the others the player has its own cards
};

struct NeedsSignIn : std::runtime_error // open: the service does not take the key (any more), or wants one
{
    NeedsSignIn() : std::runtime_error("Connect first.") {}
};

// Sign-in by a code that is typed on the service's own page
struct Code
{
    std::string device; // a secret of this sign-in
    std::string user;   // to type on the page
    std::string page;   // https
    double seconds = 0; // how long it is good for
    double interval = 5;
    std::string pc; // for Key::pc
};
struct Key
{
    std::string access, refresh, login, id; // login: the account's name, id: its number
    std::string pc; // what this PC is called in this sign-in, where the service wants one: made for it, says nothing of the PC
};
enum class Said { Waiting, Slower, Yes, No };

struct SignIn
{
    std::function<Code(const std::atomic<bool>& cancel)> begin;
    std::function<Said(const Code& code, Key& key, const std::atomic<bool>& cancel)> ask; // Yes: a key was given out, once; look at it next
    std::function<bool(Key& key, const std::atomic<bool>& cancel)> validate; // whose it is goes into it. False: it is not taken
    std::function<bool(Key& key, const std::atomic<bool>& cancel)> renew;    // works once for a key. False: refused
    std::function<void(const Key& key, const std::atomic<bool>& cancel)> revoke; // empty: the service has no such call
    bool nameless = false; // an account may have no name to show
    std::string again = "Connect again."; // what the user does when the service ended the connection
};

struct Source
{
    int id = SourceLocal; // SourceId
    std::string name;
    std::function<bool(const std::string& link)> claims; // a link as youtube::PageLink makes it, or a file's path
    // For a link to play or a page's id; an empty one: the source itself. Fast, asks nobody. folder: the add-on's
    std::function<Readiness(const std::filesystem::path& folder, const std::string& id)> ready;
    // Pages: "" is what the source has to show by itself, 's' and words what a search finds, every other id is the source's own
    std::function<Page(const std::filesystem::path& folder, const std::string& id, const Key& key, const std::atomic<bool>& cancel)> open;
    std::function<Resolved(const std::filesystem::path& folder, const std::string& link, const youtube::Decodes& gpu, const std::atomic<bool>& cancel)> resolve;
    SignIn signIn; // begin empty: none
    std::string recents; // the page with what the account watched, instead of what was played here; empty: none
    std::vector<std::string> pictureHosts; // the servers its rows' pictures may come from, over https. Fixed: never from an answer
};

const Source* ById(const std::vector<Source>& sources, int id);
// The last one that does: the first, Local, takes what no other claims.
const Source* ClaimedBy(const std::vector<Source>& sources, const std::string& link);

std::string LengthText(double seconds); // "1:02:03"; empty: not known

// What a source answered, made fit for the window: texts without what cannot be seen, and cut; rows with an odd id, or
// to play something that is not the source's own, left out; no picture from elsewhere; not too much of anything.
constexpr size_t MostSections = 40, MostRows = 1000; // of a page
std::vector<Row> Checked(const Source& source, std::vector<Row> rows);
Page Checked(const Source& source, Page page);
// Throws a sentence if a link's stream is anything but https: it would be a file of this computer.
Resolved Checked(const Source& source, const std::string& link, Resolved resolved);
std::string CleanTitle(const std::string& text, int most = 200);
// Its sentences go on screen and into the log: one that holds an address is not repeated.
std::string WithoutAddress(const std::string& sentence);
std::string CleanSentence(const std::string& sentence); // both
} // namespace player
