#pragma once
// What the decoder fills and the renderer reads.
#include "Subtitles.h"

#include <ass/ass.h>

#include <limits>
#include <mutex>
#include <set>
#include <stdexcept>

constexpr int kEvents = 200000; // of one track

struct SubtitleCore
{
    std::mutex mutex; // libass is not thread safe; also guards every track's content
    ASS_Library* library = nullptr;
    bool fontsChanged = true;
    size_t fontBytes = 0;
    int fonts = 0;

    SubtitleCore();
    ~SubtitleCore() { ass_library_done(library); }
};

struct SubtitleBitmap
{
    SubtitleRect place; // on the cue's canvas
    bool forced;
    std::vector<uint8_t> pixels; // one byte each: a film's worth of pictures has to fit
    std::vector<uint32_t> palette; // premultiplied, the bytes R G B A; 256 entries
};

struct SubtitleCue
{
    double start, end;
    int canvasWidth, canvasHeight;
    uint64_t id;
    std::vector<SubtitleBitmap> images; // none: the screen is cleared
};

struct SubtitleTrackData
{
    std::shared_ptr<SubtitleCore> core;
    uint64_t id; // unique, so the renderer sees a change of track
    ASS_Track* text = nullptr;
    bool plain = false; // converted from a format without styles: the font option applies
    std::set<size_t> seen; // hashes of the events given to libass
    size_t textBytes = 0;
    std::vector<SubtitleCue> cues; // picture subtitles, by start
    size_t cueBytes = 0;
    double offset = 0; // added to the packets' times
    bool whole = false; // a file read to its end: a seek changes nothing

    AVCodecContext* codec = nullptr;
    AVRational timeBase {};

    ~SubtitleTrackData();
};
