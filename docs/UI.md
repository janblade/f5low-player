# F5Low Player: UI plan

Drawn by RmlUi into the player's own swap chain as the last pass. The UI holds no player logic: a `UiState` goes in, `UiCommand`s come out (`src/ui/Ui.h`).

## Screens and states

| State | What shows |
|---|---|
| Nothing open | Home: "Open a video" card, link field (YouTube, Twitch, other sites), recent files or "Files you open appear here." |
| Playing | Video with title bar, footer; all controls and the cursor hide after 3 s without input |
| Paused | Controls stay |
| Loading | "Loading..." above the footer, controls stay |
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
| -10 / +30 | Seek 10 s back / 30 s forward | Left / Right |
| "N fps" | Opens the Smoothness panel: generator, multiplier, Neural Rendering + strength | G |
| Neural Rendering switch | On / off (off by default) | N |
| Subtitles and sound | Menu with both track lists | S |
| Speed "1x" | Menu 0.5 to 2 | [ and ] |
| Speaker | Mute | M |
| Volume | Slider | Up / Down, mouse wheel over the video |
| Full screen | | F, F11, double-click the video |
| Open file (Home) | The player shows the file dialog; files can also be dropped | O |
| Escape | Closes menu, else panel, else leaves full screen | |

Tab / Shift+Tab reach every enabled control; Enter or Space presses the focused one; the focus is a cyan frame, shown
after keyboard use only. A click on the video plays / pauses. Icon buttons have a tip with their name and key.

All texts are in `src/ui/Text.h` (one place to translate).

## Checked against core.ux-review.sk

1 state: fps button and panel show what the player reports, never what was asked. 3 escape: Escape closes everything.
5 prevention: unusable multipliers cannot be pressed. 11 errors: reason plus next step. 12 colour: every state has a
word or a line-through, not colour alone. 13 blocked by the machine: shown with the reason. 15 keys: listed in tips.
Left out of the mockup on purpose (no function behind them yet): previous / next, compare, the Home side bar, "New in
your folders".
