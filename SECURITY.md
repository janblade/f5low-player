# Security

Found a way for a video, a subtitle file or a link to harm somebody's computer, or to leak something private?
Please do not open a public issue. Use **Security → Report a vulnerability** on this page instead.

Only the newest release and the newest `main` are looked after.

`crunchyroll.client` in the player's data folder holds a registration with Crunchyroll that you put there yourself. The player only reads it: do not attach it to a report.

What the player keeps in its data folder says what was watched, in plain text: `recent.txt` (files and links of other sites), `history.txt` (YouTube's and Twitch's videos and channels) and `folders.txt` (the folders videos were opened from). Look through them before you attach one.

Pictures beside a video's name are fetched over https, from the servers written down in the program for each source, never from one that an answer names.

Signing out deletes the key from this PC. Twitch is told too, so the connection ends there. Crunchyroll is not: remove it under your devices on crunchyroll.com.
