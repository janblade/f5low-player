F5LOW PLAYER @VERSION@
====================

Makes 24, 25 and 30 fps videos as smooth as your screen, by making the pictures in between on your graphics card.

START
   1. Unpack the whole zip to a folder of your own, for example Documents\F5Low Player.
   2. Double-click f5player.exe.
   3. Drop a video on the window, or paste a link (YouTube, Twitch and many other sites).
   Nothing is installed. If Windows shows "Windows protected your PC": More info, then Run anyway. The program is not
   signed yet.

YOU NEED
   Windows 10 or 11 (64-bit) and a graphics card with Direct3D 12.
   NVIDIA RTX           up to 6x with XeFG Tensor.
   Any other card       up to 6x with Intel XeFG, if the card supports Shader Model 6.4 and is fast enough.
   If neither works     run get-fsr.cmd once (see below) for 2x with AMD FSR.
   Tried on an NVIDIA RTX 50 only so far. The player always plays your videos, if need be at their own frame rate.

KEYS
   G  smoothness, AI upscale, sharpness      Space  pause      F  full screen      S  subtitles and sound      Left / Right  jump

AMD FSR (OPTIONAL)
   get-fsr.cmd downloads AMD's two FSR files (about 40 MB) from AMD's own GitHub page, after asking you, and checks them.
   Start the player again afterwards.

LINKS
   The player asks before it downloads the two free programs this needs (yt-dlp and Deno).
   Copy-protected services (Netflix and the like) and videos behind a sign-in do not play.

TO REMOVE IT
   Delete the folder, and %LOCALAPPDATA%\F5LowPlayer, where the settings, recent videos,
   their folders and the log are.

HELP
   When something fails, log.txt in %LOCALAPPDATA%\F5LowPlayer says what happened, log-before.txt
   the same for the run before. They name the videos and links you opened.
   https://github.com/janblade/f5low-player/issues

SOURCE CODE AND LICENCES
   F5Low Player is free software (GPL-3.0). Its source: https://github.com/janblade/f5low-player/tree/v@VERSION@
@SOURCES@
   libxess_fg.dll and libxell.dll in the folder f5low are Intel's, unchanged, under Intel's own licence.
   All licence texts are in the folder licences.
   AI upscale learned from pictures of Tears of Steel, Sintel and Big Buck Bunny, (c) Blender Foundation, CC BY 3.0
   (https://creativecommons.org/licenses/by/3.0/), and Sita Sings the Blues by Nina Paley, public domain.
