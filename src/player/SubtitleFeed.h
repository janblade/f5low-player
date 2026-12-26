#pragma once
// The subtitles of the open file, beside the playback pipeline: a thread of its own reads them (a second Demuxer, or a
// file beside the video), draws them a little ahead of the clock with libass and keeps the finished pictures with their
// start times. The presenter takes the one whose time has come and never waits for any of this.
#include "Logic.h"
#include "subs/Subtitles.h"

#include <memory>
#include <string>
#include <thread>
#include <vector>

class SubtitleFeed
{
  public:
    struct View // where they are drawn
    {
        int width = 0, height = 0; // of the output
        player::Rect video;        // the picture inside it
        int videoWidth = 0, videoHeight = 0; // the decoded video's
    };

    explicit SubtitleFeed(const std::string& file); // UTF-8 path; anything else than a file on disk has none
    ~SubtitleFeed(); // bounded

    // All on one thread. media: the time of the picture about to be on the screen. True: there is something new to show
    // (another subtitle picture, or another list).
    bool Update(double media, double rate, bool paused, double screenHz, const View& view);
    const SubtitlePicture* Picture() const; // as of the last Update, until the next one; nullptr: nothing to show
    std::vector<std::string> Names() const; // the file's own tracks, then the files beside it
    int Selected() const;                   // in Names; -1: off
    void Select(int k);
    std::string TakeProblem(); // empty: none since the last call

  private:
    struct Shared;
    struct Worker;
    std::shared_ptr<Shared> _s; // the thread's too: it may be left behind, stuck in a read
    std::thread _thread;
};
