#pragma once
// Links to videos on the internet for the window: what a typed, pasted or dropped text is, and the one worker thread that runs the add-on's
// blocking calls (src/youtube). No GPU, no window.
#include "Source.h"
#include "twitch/Twitch.h"

#include <memory>
#include <thread>

namespace player
{
// What the worker calls, and the clipboard. Backend() is defined once per program at link time (LinkBackend.cpp; the fake
// player and the tests bring their own), so nothing read at run time can swap the real ones.
struct LinkBackend
{
    youtube::AddOn (*state)(const std::filesystem::path& folder);
    void (*install)(const std::filesystem::path& folder, const std::function<void(const char* what, double share)>& progress,
                    const std::atomic<bool>& cancel);
    void (*remove)(const std::filesystem::path& folder);
    youtube::Video (*resolve)(const std::filesystem::path& folder, const std::string& pageLink, const youtube::Decodes& gpu,
                              const std::atomic<bool>& cancel);
    // key: 'c' and a channel's id, 'p' and a playlist's, or 's' and words to search for
    std::vector<youtube::Found> (*list)(const std::filesystem::path& folder, const std::string& key, const std::atomic<bool>& cancel);
    std::string (*picture)(const std::string& pageLink, const std::atomic<bool>& cancel); // a JPEG, or ""
    void (*browser)(const std::string& address); // opens it in the computer's own browser
    unsigned (*copies)(); // changes with every copy, without a look at what it is
    std::string (*clipboard)(); // UTF-8, as it is there: CleanText it
    void (*copy)(void* window, const std::string& text); // plain text, on the window's thread
    twitch::Service twitch;
    std::vector<Source> sources; // the first, Local, takes the links no other claims
};
LinkBackend Backend();

// Pasted and dropped text is untrusted: control characters out, at most 2000 bytes.
std::string CleanText(const std::string& text);

struct Given
{
    enum Kind
    {
        Link,    // to a page with a video, a live stream or a video file
        Refused, // any other "://" text
        Other    // a path, or plain words
    } kind = Other;
    std::string link; // the page, built anew: youtube::PageLink
    std::string list; // the playlist it is in, or is
};
Given Classify(const std::string& text);

// What the add-on says when a live stream that was playing is looked up again and is over
bool StreamOver(const std::string& sentence);

std::string QualityName(const youtube::Quality& quality); // "1080p", "1440p60"
// The user's choice of this run (a height, 0: none) if the link has it or something below it; else by the screen.
int PickQuality(const std::vector<youtube::Quality>& qualities, int screenHeight, int picked);

// A lost stream is resolved again, but not if it is lost again soon after it was reopened.
struct LostSource
{
    static constexpr double Soon = 30;
    std::optional<double> reopened;
    bool Retry(double now)
    {
        if (reopened && now - *reopened < Soon)
            return false;
        reopened = now;
        return true;
    }
    void Reopened(double now) // the resolve between took a while: count from the reopening
    {
        if (reopened)
            reopened = now;
    }
};

class Links
{
  public:
    enum class Job
    {
        Install,
        Resolve,
        Remove,
        List
    };
    struct News // of the newest request only
    {
        Job job = Job::Resolve;
        bool done = false;
        bool needsAddOn = false; // done: asked to resolve, and this link needs the add-on
        std::string error; // done: empty if it worked
        std::string what;  // Install: what is being fetched
        double share = 0;
        youtube::Video video; // Resolve
        std::vector<youtube::Found> found; // List
        std::string refused;               // Resolve: Resolved::refused
        std::vector<Row> rows;             // List; Resolve: Resolved::list
    };

    Links(const LinkBackend& backend, std::filesystem::path folder);
    ~Links(); // cancels; at most 1 s, after that the thread is left behind
    Links(const Links&) = delete;
    Links& operator=(const Links&) = delete;

    // id: the link to resolve, or for List the page of `source` (SourceId) to open
    void Start(Job job, const std::string& id = {}, youtube::Decodes gpu = {}, int source = SourceLocal); // cancels the one before
    void Cancel();
    std::optional<News> Take(); // what changed since the last Take

  private:
    struct Shared;
    std::shared_ptr<Shared> _s; // the thread's too: it may be left behind
    std::thread _thread;
};
} // namespace player
