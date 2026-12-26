#pragma once
// What the player opens: a file on this computer, or a link: its video and its sound as two network streams, or both in one.
#include <string>

struct MediaSource
{
    std::string video;     // UTF-8 path; for a link the https address of the video stream
    std::string sound;     // a link's sound stream; empty: the sound is in `video`
    std::string userAgent; // sent with both requests; printable ASCII
    bool network = false;  // https streams (always both of them); false: a file, and nothing but that file is opened
    double duration = 0;   // of a link, as its page says; 0: unknown
    bool playlist = false; // of a link: `video` is an HLS playlist, a list of short pieces
    bool live = false;     // of a playlist: it grows while it is played; no length, no seeking
    double fps = 0;        // of a live one, as its page says: its advertisements may have another; 0: unknown
};
// `video` and `sound` of a link are secrets of a few hours: never in a log, a message, the window or the recent list.
