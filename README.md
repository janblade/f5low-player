<p align="center">
  <img src="docs/images/logo.svg" width="96" alt="The F5Low Player mark: an orange F and a cyan 5">
</p>
<p align="center">
  <img src="docs/images/banner.gif" width="100%" alt="F5Low Player. A black cheetah runs, becomes a hawk, lands, walks as a man and runs again; the pictures in between follow in cyan. Your 24 fps videos, as smooth as your screen.">
</p>

Films, anime and streams come at 24, 25 or 30 pictures a second. Your screen can show 120, 144 or more. **F5Low Player
makes the pictures in between**, on your graphics card, while you watch.

![Sita Sings the Blues playing at 120 fps, with the Smoothness panel open: 24 to 120 fps, three frame generators, multipliers from 2x to 6x](docs/images/smoothness.jpg)

## What it does

- **Up to 6x the frame rate.** 24 becomes 144. Press <kbd>G</kbd>, pick a multiplier, and the player tells you whether
  it fits your screen exactly.
- **Plays your files.** The usual formats, with subtitles and sound tracks. Drop a file on the window.
- **Plays links.** YouTube and Twitch, live too, and many other sites; also plain links to a video file or a stream
  (`.mp4`, `.m3u8`). Paste the link.
- **Searches YouTube and Twitch.** Press <kbd>Y</kbd> and stay in the player. Twitch asks you to connect first, on its own
  page in your browser. It finds channels and games by name: a live channel plays, a channel opens its past videos, a
  game its most watched ones of the week. It cannot search for words in a video's title.
- **Home by source.** Local, YouTube, Twitch and Crunchyroll each have their own Recents and Browse. The player comes
  back to the source and tab you used last.
- **Picks up where you left off.** Recent videos wait in each source's Recents with their place kept, and Local's
  Browse remembers the folders you opened videos from.
- **Looks through Crunchyroll.** Signed in on Crunchyroll's own page in your browser, the player shows what you
  watched, your watchlist, the front page's shelves, all shows by category, and a show's seasons and episodes.
  **Its episodes do not play here yet.** It also needs a registration with Crunchyroll that is not part of the
  download: without the file `crunchyroll.client` in the player's folder, the Crunchyroll tab says so and the rest works
  as ever.
- **Steps back when it is too much.** If your card cannot keep up, the player lowers the multiplier or tries another
  generator, and says so.

![The home screen: open a file or paste a link, and continue watching](docs/images/home.jpg)

## Choose what makes the pictures

| Generator | Up to | Graphics card |
|---|---|---|
| **XeFG Tensor** | 6x | NVIDIA RTX |
| **Intel XeFG** | 6x | any with Direct3D 12 and Shader Model 6.4 |
| **FSR** | 2x | any with Direct3D 12 |

They all work from **Optical F5Low**, our own motion estimation. It reads the movement from the pictures themselves, so it
needs nothing from the video but the video.

## Try it

**[Download the newest version](../../releases/latest)**, unpack the zip and double-click `f5player.exe`. Nothing is
installed. Windows may warn you, because the program is not signed yet: More info, then Run anyway.

The player is young: it runs well on the RTX 50 card it was made on, and other cards are still being tested. A slower card may
not manage 6x: the player then lowers it. FSR needs two files from AMD, which `get-fsr.cmd` in the zip fetches for you.

**Build it yourself** on Windows 10 or 11 (64-bit) with Visual Studio 2022 with C++, Python 3 and
[vcpkg](https://github.com/microsoft/vcpkg):

```powershell
git clone https://github.com/janblade/f5low-player
cd f5low-player
python tools/fetch_deps.py      # the libraries, each checked against its known hash
powershell -ExecutionPolicy Bypass -File build.ps1
build\f5player.exe
```

New to this? [CONTRIBUTING.md](CONTRIBUTING.md) goes through it step by step.

<details>
<summary><b>Keys</b></summary>

| Key | |
|---|---|
| <kbd>Space</kbd> or <kbd>K</kbd> | play, pause |
| <kbd>←</kbd> <kbd>→</kbd> | 10 seconds back, 30 forward |
| <kbd>↑</kbd> <kbd>↓</kbd>, <kbd>M</kbd> | volume, mute |
| <kbd>F</kbd> or double-click | full screen |
| <kbd>G</kbd> | smoothness: generator and multiplier |
| <kbd>S</kbd> | subtitles and sound tracks |
| <kbd>[</kbd> <kbd>]</kbd> | speed |
| <kbd>O</kbd> | open a file |

</details>

<details>
<summary><b>Good to know</b></summary>

- **Links** need two free programs, [yt-dlp](https://github.com/yt-dlp/yt-dlp) and [Deno](https://deno.com). The player
  asks before it downloads them, and can remove them again. Videos are streamed, not saved.
- **Other sites** work as far as yt-dlp knows them, and change without notice. Copy-protected services (Netflix, Disney+
  and the like) and videos behind a sign-in do not play. Links must work over https.
- **Live streams** have no seeking. Advertisements are not blocked, and videos that need an account do not play.
- **Generated pictures are a guess.** Fast or tangled movement can smear; <kbd>G</kbd> → Off shows the video as it was
  made.
- **Larger and sharper:** a video smaller than the window is enlarged and sharpened with OptiSharpen. <kbd>G</kbd> shows
  whether it is, sets the strength, turns it off, or sharpens every normal-range video. **Upscale → AI** lets a small neural network
  do the enlarging, up to the size of the screen and at most twice; it also cleans up compression. It works the graphics
  card harder, in a small window too, and turns itself off when a video is too much.
- **Twitch** often begins with its own advertisement card for about half a minute. The stream follows by itself.
- **HDR** videos are shown in normal brightness range.
- **Private by design.** No statistics and no account of ours. Connecting Twitch or Crunchyroll is up to you, no
  password is typed in the player, and Sign out deletes the key from this PC (Twitch is told too; for Crunchyroll,
  remove the player under your devices on crunchyroll.com). Crunchyroll sees what you search for and open there, as on
  its own site. Settings, recent videos, the YouTube and Twitch videos and channels you watched, the folders videos
  were opened from and a log of the last two runs
  stay in `%LOCALAPPDATA%\F5LowPlayer`. When something fails, `log.txt` there says what happened, and `log-before.txt` the
  same for the run before. They hold the names of the videos and links you opened.

</details>

## Take part

Ideas and problems go to [Issues](../../issues). For code, read [CONTRIBUTING.md](CONTRIBUTING.md) first; AI agents
follow [AGENTS.md](AGENTS.md).

## Thanks and licences

F5Low Player is free software under the [GPL-3.0](LICENSE). It is not made or endorsed by Intel, AMD, NVIDIA, Google,
Twitch or Crunchyroll; their names belong to them.

It stands on [FFmpeg](https://ffmpeg.org) (LGPL), [RmlUi](https://github.com/mikke89/RmlUi) (MIT),
[FreeType](https://freetype.org), [libass](https://github.com/libass/libass) (ISC),
[AMD FidelityFX](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) (headers MIT; its DLLs have AMD's own licence),
[Intel XeSS](https://github.com/intel/xess) (Intel Simplified Software License), Neural (BaBa) sharpening by Barbatos
Bachiko (MIT), [ArtCNN](https://github.com/Artoriuz/ArtCNN) by João Chrisóstomo (MIT; AI upscale has
its design, trained further by us), and the fonts [Inter](https://github.com/rsms/inter) and
[Chakra Petch](https://github.com/cadsondemak/Chakra-Petch) (OFL). Optical F5Low comes from
[OptiScaler-F5](https://github.com/janblade/OptiScaler-F5-DLSSNR-Multipass).

AI upscale learned from pictures of *Tears of Steel*, *Sintel* and *Big Buck Bunny*, © Blender Foundation,
[CC BY 3.0](https://creativecommons.org/licenses/by/3.0/), and *Sita Sings the Blues* by Nina Paley (public domain).

Pictures on this page: *Sita Sings the Blues* by Nina Paley (public domain) and *Big Buck Bunny*, © Blender Foundation,
[CC BY 3.0](https://creativecommons.org/licenses/by/3.0/).
