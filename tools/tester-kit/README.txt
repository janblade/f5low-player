F5LOW PLAYER: TESTER KIT
========================

F5Low Player shows a normal 24, 25 or 30 fps video at a high frame rate, by making the pictures in between.
We have only tried it on an NVIDIA RTX 50 card. This kit tells us how it does on yours.

You need: Windows 10 or 11 (64-bit) and a graphics card with Direct3D 12. Nothing is installed.

1. THE TEST (about 3 minutes)
   - Unpack the whole zip to a folder.
   - Close games and videos.
   - Double-click test.cmd and wait until it says "Done".
   - Send us the file result.txt.
   A test that fails is a useful answer too, for example "XeFG Tensor" on a card that is not an NVIDIA RTX.
   If Windows shows "Windows protected your PC": More info, then Run anyway. The programs are not signed.

2. THE PLAYER (please try it)
   - Open player\f5player.exe and drop a video on it.
   - Press G for the Smoothness panel: it shows the generator and the multiplier in use.
   - Tell us: is it smooth? Is the sound in step? Do you see damaged pictures? Did it say something odd or close itself?

3. OPTIONAL: AMD FSR
   get-fsr.cmd downloads AMD's two FSR files from AMD's own GitHub page (about 40 MB) after asking you.
   Then FSR appears in the player and test.cmd tests it too.

WHAT RESULT.TXT HOLDS
   Windows version, graphics card, driver, screen sizes and rates, and the measured times.
   No names, no folders, no files of yours. Nothing is sent by itself: you can read it before you send it.

TO REMOVE IT
   Delete the folder. The player keeps its settings and recent files in %LOCALAPPDATA%\F5Low Player.

LICENCES
   See player\licences. The source code of the GPL and LGPL parts is available from whoever gave you this kit.
