#pragma once
// What the player opens: a file on this computer, or a link: its video and its sound as two network streams, or both in one.
#include <algorithm>
#include <cctype>
#include <string>

// The name of a server on the internet, as opposed to this computer, a device at home or a number address. What a name
// leads to is not looked up: every address is opened as https with its certificate checked, which stops nearly everything
// at home. Not all of it: some devices there do have a certificate for a public name.
inline bool PublicHost(const std::string& host) // lower case, without a port
{
    const size_t dot = host.rfind('.');
    if (dot == std::string::npos || host.size() > 250 || host.front() == '.' || host.find("..") != std::string::npos ||
        dot + 2 >= host.size() || !isalpha(static_cast<unsigned char>(host[dot + 1])) || // 10.0.0.1, 0x7f.1, a dot at the end
        !std::all_of(host.begin(), host.end(), [](unsigned char c) { return isalnum(c) || c == '.' || c == '-' || c == '_'; }))
        return false;
    const std::string last = host.substr(dot);
    for (const char* home : { ".local", ".localhost", ".localdomain", ".lan", ".home", ".internal", ".intranet", ".corp", ".private", ".arpa", ".box", ".test" })
        if (last == home)
            return false;
    return true;
}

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
    bool anySite = false;  // of a link to a site that is neither YouTube nor Twitch: any public server may serve it
    std::string referer, cookies; // such a site's own, for its streams; printable ASCII. cookies: one a line, as Set-Cookie has them
};
// `video`, `sound` and `cookies` of a link are secrets of a few hours: never in a log, a message, the window or the recent list.
