F5LOW PLAYER @VERSION@
====================

Makes 24, 25 and 30 fps videos as smooth as your screen, by making the pictures in between on your graphics card.

START
   1. Unpack the whole zip to a folder of your own, for example Documents\F5Low Player.
   2. Double-click f5player.exe.
   3. Drop a video on the window, or paste a YouTube or Twitch link.
   Nothing is installed. If Windows shows "Windows protected your PC": More info, then Run anyway. The program is not
   signed yet.

YOU NEED
   Windows 10 or 11 (64-bit) and a graphics card with Direct3D 12.
   NVIDIA RTX           smooth pictures up to 6x, ready to use. Tried on an RTX 50 only so far.
   Any other card       run get-fsr.cmd once (see below) for 2x with AMD FSR. Not tried on AMD or Intel cards yet.
   Without either, the player still plays your videos, at their own frame rate.

KEYS
   G  smoothness      Space  pause      F  full screen      S  subtitles and sound      Left / Right  jump

AMD FSR (OPTIONAL)
   get-fsr.cmd downloads AMD's two FSR files (about 40 MB) from AMD's own GitHub page, after asking you, and checks them.
   Start the player again afterwards.

YOUTUBE AND TWITCH
   The player asks before it downloads the two free programs this needs (yt-dlp and Deno).

TO REMOVE IT
   Delete the folder, and %LOCALAPPDATA%\F5Low Player, where the settings and recent videos are.

HELP
   https://github.com/janblade/f5low-player/issues

SOURCE CODE AND LICENCES
   F5Low Player is free software (GPL-3.0). Its source: https://github.com/janblade/f5low-player/tree/v@VERSION@
@SOURCES@
   libxess_fg.dll in the folder f5low is Intel's, unchanged, under Intel's own licence.
   All licence texts are in the folder licences.
