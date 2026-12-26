#pragma once
// The player's controls. State goes in, commands come out; no player logic here (docs/UI.md).
#include "media/Gpu.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct UiRecent
{
    std::string path, title, detail;
    float progress = 0;                     // watched part, 0..1
    std::shared_ptr<const Image> thumbnail; // R8G8B8A8, or none
};

struct UiGenerator
{
    std::string name;
    int maxCount = 6;        // highest multiplier
    std::string unavailable; // why it cannot run here; empty = usable
    std::string note;        // shown instead of its highest multiplier
};

struct UiState // all texts UTF-8
{
    bool open = false; // a video is open (else Home)
    bool animate = false; // Home's figure moves
    bool paused = false, buffering = false, fullscreen = false, maximised = false;
    std::string error; // the open video cannot be played, and why
    std::string title, detail;
    bool live = false; // no length, no seeking, no speed
    double position = 0, duration = 0, buffered = 0; // seconds
    float volume = 0.7f;
    bool muted = false;
    double speed = 1;
    std::vector<std::string> audioTracks, subtitleTracks;
    int audioTrack = 0, subtitleTrack = -1; // -1: off
    std::vector<UiGenerator> generators;
    int generator = 0, multiplier = 1; // multiplier 1: generation off
    double sourceFps = 0, screenHz = 0;
    std::string generationProblem; // why no frames are made right now
    bool noGenerator = false; // none is usable without the user picking one
    int slowedTo = 0; // the multiplier in use because the chosen one is too much; 0: the chosen one
    bool neural = false;
    float neuralStrength = 1;
    std::string neuralUnavailable;
    int upscale = 0;        // 0 plain, 1 by AI
    std::string aiProblem;  // why it is not used although chosen
    bool aiWorking = false; // the picture shown went through it
    int sharpen = 1; // 0 off, 1 enlarged videos, 2 all
    float sharpenStrength = 0.4f;
    bool sharpenFailed = false;
    bool sharpened = false; // the picture shown is
    int videoHeight = 0, shownHeight = 0; // pixels; 0: no picture yet
    int shownSize = 0;                    // against the video's own: -1 smaller, 0 the same, 1 enlarged
    std::string notice; // one short message
    std::vector<UiRecent> recent;
    std::string linkProblem; // under the link box
    std::string addOn;       // the installed link add-on's versions; empty: none
    // a message with buttons over everything; none while cardHead is empty. An empty label: no such button
    std::string cardHead, cardText, cardYes, cardNo;
    float cardShare = -1; // done of a download, 0..1; below 0: no bar
    std::vector<std::string> qualities; // of a link; empty for a file
    int quality = -1;
};

struct UiCommand
{
    enum Type
    {
        Play,
        Pause,
        Seek,      // number: seconds
        SetVolume, // number: 0..1
        SetMuted,  // number: 0 / 1
        SetSpeed,  // number
        SetAudioTrack,     // number: index
        SetSubtitleTrack,  // number: index, -1 off
        SetGenerator,      // number: index
        SetMultiplier,     // number: 1..6
        SetNeural,         // number: 0 / 1
        SetNeuralStrength, // number: 0..1
        SetUpscale,         // number: 0 / 1
        SetSharpen,         // number: 0 / 1 / 2
        SetSharpenStrength, // number: 0..1
        SetFullscreen,     // number: 0 / 1
        OpenFileDialog,
        OpenRecent, // text: path
        GoHome,
        Minimise,
        ToggleMaximise,
        Close,
        OpenLink,  // text: what is in the link box
        PasteLink, // text: the clipboard, pasted outside the box
        CardYes,
        CardNo,
        SetQuality, // number: index
        UpdateAddOn,
        RemoveAddOn,
        LinkEdited // the link box changed while a sentence about it shows
    };
    Type type;
    double number = 0;
    std::string text;
};

class Ui
{
  public:
    // targetFormat: of the render targets given to Render. dir: the "ui" folder (player.rml, fonts). One Ui at a time.
    // paste: what Ctrl+V puts in (the clipboard's text, cleaned); none: nothing
    Ui(ID3D12Device* device, DXGI_FORMAT targetFormat, const std::filesystem::path& dir, std::function<void(const std::string&)> log,
       std::function<std::string()> paste = {});
    ~Ui();
    Ui(const Ui&) = delete;
    Ui& operator=(const Ui&) = delete;

    void Resize(int width, int height, float scale); // pixels, DPI / 96
    void Update(const UiState& state, double seconds); // once per presented picture, before Render
    // Records into list; target must be in RENDER_TARGET state and of the Resize size. Changes the list's root
    // signature, pipeline, descriptor heap, viewport and scissor. submit: the fence value the caller signals after this
    // list; completed: the fence's value now.
    void Render(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target, uint64_t submit, uint64_t completed);

    // For the window procedure. Coordinates in client pixels; key is a Windows virtual key.
    void MouseMove(int x, int y);
    void MouseDown(int button); // 0 left, 1 right
    void MouseUp(int button);
    void MouseWheel(float notches); // positive: away from the user
    void MouseLeave();
    void Key(int key, bool ctrl, bool shift);
    void Text(uint32_t codepoint);
    bool Typing() const; // the link box has the focus (its caret blinks)

    std::vector<UiCommand> TakeCommands();
    bool CursorHidden() const;
    bool Animating() const; // Home's figure shows and moves: wants a new picture without input
    bool DragArea(int x, int y) const; // the title bar outside its buttons (HTCAPTION)

    // For tests: where the element of this name is shown (its middle, client pixels), and the name of the one in focus.
    bool Find(const std::string& id, int& x, int& y) const;
    std::string Focused() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};
