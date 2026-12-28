# F5Low Player: UI plan

Drawn by RmlUi into the player's own swap chain as the last pass. The UI holds no player logic: a `UiState` goes in, `UiCommand`s come out (`src/ui/Ui.h`).

## Screens and states

| State | What shows |
|---|---|
| Nothing open | Home: "Open a video" card with link field (YouTube, Twitch, other sites) and "Search videos", buttons that open sites in the computer's browser, recent files or "Files you open appear here." |
| Playing | Video with title bar, footer; all controls and the cursor hide after 3 s without input |
| Paused | Controls stay |
| Loading | "Loading..." above the footer, controls stay |
| Ended | End card over the last picture: Play again, Search videos; for a YouTube video its channel's other videos (asked for once, when the card shows), else the recent files. Nothing plays by itself |
| Search videos | Column at the right, over Home or beside the video: YouTube or Twitch (YouTube at each start), field, up to 20 results. The words are in no log |
| Twitch, not connected | On the search's Twitch side, no field: what connecting does, "Connect Twitch...". Nobody is asked. The two sides are not shown while `twitch::ClientId` is empty |
| Connecting | Card: Twitch's page in the browser, the code, what is shared and what not. Over or refused: the reason and "Get a new code" |
| Twitch, connected | Before a word is typed: the name, Sign out, the followed channels that are live. Asked for when this side shows, at most once a minute, after a failure again in 10 s. The first 20 |
| Twitch, searched | Games whose name begins with the words, then the channels Twitch finds for them by name (two requests; Twitch has no search in video titles, and the window says so). A live row plays. A game opens this week's most watched videos, a channel its newest past ones (one request), with "Back to the results" |
| In a playlist | A link that names a playlist (not YouTube's endless mixes): previous / next beside -10 / +30. At the end of a video "Up next in 5 s" with Play now and Cancel, and the rest of the playlist as the list. Nothing starts by itself outside a playlist |
| Refused video | Card: the reason, Try again, Open in browser, Close. What was open stays open |
| Copied link | Card on Home: "Play the link you copied?" Only after a site was opened from Home (for 30 minutes, until something else is opened), only if something was copied since, and once |
| Error | Card: "This video cannot be played", the player's reason, "Open another file" |
| Generator unavailable | Its button is greyed with the reason as its second line; multipliers above its limit are struck through |
| Generation stopped | Line in the panel: "Frame generation is off: <reason>"; the fps button shows the source rate |
| Upscale | Plain / AI. When AI cannot be used, a line says why |
| OptiSharpen | Off / When enlarged / Always, a strength slider unless off, and a line that says how large the video is shown, whether AI enlarged it, and whether it is sharpened |
| Neural Rendering unavailable | Switch greyed, reason line under it, no strength slider |

## Controls

| Control | What it does | Keys |
|---|---|---|
| Back arrow (title bar) | Home | Backspace |
| Minimise, maximise, close | The window | (Windows' own) |
| Timeline | Click or drag to seek; buffered part lighter; the time under the pointer as a tip | with focus: Left / Right |
| Play / pause | | Space, K |
| -10 / +30 | Seek 10 s back / 30 s forward | Left / Right (on the end card they move) |
| Previous / next | In a playlist | Page Up / Page Down (not in the search), the keyboard's media keys |
| "N fps" | Opens the Smoothness panel: generator, multiplier, Neural Rendering + strength | G |
| Neural Rendering switch | On / off (off by default) | N |
| Subtitles and sound | Menu with both track lists | S |
| Speed "1x" | Menu 0.5 to 2 | [ and ] |
| Speaker | Mute | M |
| Volume | Slider | Up / Down, mouse wheel over the video |
| Full screen | | F, F11, double-click the video |
| Open file (Home) | The player shows the file dialog; files can also be dropped | O |
| Search videos | Opens and closes the search | Y |
| YouTube / Twitch (search) | Which one is searched | Up from the field, then Left / Right and Enter |
| Lists (end card, search) | Pick a video | Up / Down, between the end card's columns Left / Right; on Twitch's side Right opens a row's list, Left goes back |
| Escape | Closes menu, else a list opened in the search, else search, else panel; stops "Up next"; on the end card: Home; else leaves full screen | |

Tab / Shift+Tab reach every enabled control; Enter or Space presses the focused one; the focus is a cyan frame, shown
after keyboard use only. A click on the video plays / pauses. Icon buttons have a tip with their name and key.

All texts are in `src/ui/Text.h` (one place to translate).

## Checked against core.ux-review.sk

1 state: fps button and panel show what the player reports, never what was asked. 3 escape: Escape closes everything.
5 prevention: unusable multipliers cannot be pressed. 11 errors: reason plus next step. 12 colour: every state has a
word or a line-through, not colour alone. 13 blocked by the machine: shown with the reason. 15 keys: listed in tips.
Left out of the mockup on purpose (no function behind them yet): compare, the Home side bar, "New in
your folders".
