# F5Low Player: UI plan

Drawn by RmlUi into the player's own swap chain as the last pass. The UI holds no player logic: a `UiState` goes in, `UiCommand`s come out (`src/ui/Ui.h`).
Crunchyroll's screens and the protocol behind them: `apk-screens-and-api.md` (the TV app's screens and transitions), `crunchyroll-protocol.md` (the calls and their shapes) and `crunchyroll-ui-paths.md` (every path, with the live answers).

## Screens and states

`ui_test shots` draws every one of these at seven window sizes; the third column is the picture's name.

| State | What shows | Shot |
|---|---|---|
| Nothing open: Home | The bar with the sources (Local, YouTube, Twitch, Crunchyroll), under it Recents and Browse, under that what the picked tab shows; only this part scrolls. Source and tab, one per source, come back at the next start; a source whose Recents is empty opens on Browse. In the title bar a cheetah runs across (only while the player's window is in front; a still picture when Windows' animation effects are off; the bar moves the window as ever) | local-recents, focus-source, focus-tab, focus-field, cheetah-* |
| Recents | Cards, newest first: picture, how far it was watched, title, one line. The card under the pointer or in focus has Remove. "Clear this list" asks once, names the source, and takes that source's entries only. The last 12 of each source: Local's (files, and links of other sites) in `recent.txt`, YouTube's and Twitch's in `history.txt`, Crunchyroll's is the account's own list. Empty: one sentence | local-recents, focus-card, clear, local-recents-empty, youtube-recents |
| Local, Browse | "Open a file...", the last 8 folders of files that showed a picture; one that is not on a drive of this PC stands there by name and is read only when it is opened, a field for a link to any site, the add-on's line, the sites that open in the computer's browser | local-browse, local-first, local-refused |
| A folder opened | Its videos by name, read each time Browse comes up (on a share: when it is opened); no folders in it, no links to elsewhere are followed; the first 500. Empty or gone: a sentence | local-folder, local-folder-empty, local-folder-gone |
| YouTube, Browse | Field for words or a link, up to 20 results as cards; before a search the channels that were watched here, and youtube.com in the browser. A channel opens its newest videos in the same place, with "Back to the channels". Without the add-on: what it is, and a button to get it, instead of the field. Nobody is asked before Enter or a click | youtube-browse, youtube-results, youtube-failed |
| Twitch, Browse | Not connected: what connecting does. Connected: field, the followed channels that are live, or the results; the account and Sign out beside the tabs. "Asking Twitch..." only while it is asked; an answer that did not come: the reason and "Try again" | twitch-connect, twitch-browse, twitch-noanswer, twitch-results, twitch-opened |
| Crunchyroll, not connected | Under Recents and Browse: what signing in does, "Sign in...". Nobody is asked. The card is Twitch's, with Crunchyroll's page and code | crunchyroll-signin, crunchyroll-sign |
| Crunchyroll, Recents | What the account watched, from Crunchyroll; no Remove, no Clear, nothing of it in the player's own list. It did not come: the reason and "Try again" | crunchyroll-recents, crunchyroll-recents-empty, crunchyroll-recents-noanswer |
| Crunchyroll, Browse | As the TV app lays it out. Field, the buttons Watchlist and All shows, the first show large with its words beside its picture, then the front page's shelves in Crunchyroll's order: upright cards for shows, wide cards with how far one is for Continue Watching, and now and then one show over the whole width. A shelf that did not come, or has no name, is left out. Or the shows the search found. The front page did not come: the reason and "Try again" | crunchyroll-browse, crunchyroll-noanswer, crunchyroll-results |
| Crunchyroll, Watchlist and All shows | Opened inside Browse, with a button back. All shows: the order (Most popular, Newly added, A to Z) and the categories as buttons, the picked ones light; upright cards, a hundred to a page, "Previous page" and "Next page". A show opened from there goes back to there | crunchyroll-all |
| Crunchyroll, one show | Its picture, name, up to three lines of text (cut behind a word, with "..."), the show's seasons as a list of rows (the one being looked at named) and that season's episodes, each with how far the account is into it, with "Back to the rows". Opened without a season in its address: the show's first season. Crunchyroll says nothing of the seasons: a sentence stands for the episodes | crunchyroll-show, crunchyroll-show-noseason |
| Crunchyroll, an episode picked | Card "Not set up yet", with Close. Nobody is asked | crunchyroll-notyet |
| A source that cannot work here | No tabs, one sentence with the reason: Crunchyroll without `crunchyroll.client` in the player's data folder or without that folder, Twitch while `twitch::ClientId` is empty | crunchyroll-blocked, crunchyroll-blocked-folder, twitch-blocked |
| Playing | Video with title bar, footer; all controls and the cursor hide after 3 s without input | playing, hidden |
| Paused | Controls stay | panel |
| Loading | "Loading..." above the footer, controls stay | loading |
| Ended | End card over the last picture: Play again, Search videos; for a YouTube video its channel's other videos (asked for once, when the card shows), else the recent files. Nothing plays by itself | end, end-local, end-nolist |
| Search videos | Column at the right beside the video or its end card: YouTube or Twitch (the one Home showed last), field, up to 20 results. The words are in no log | find-start, find, find-failed |
| Twitch, not connected | In the search column and on Home, no field: what connecting does, "Connect Twitch...". Nobody is asked. The two sides are not shown while `twitch::ClientId` is empty | acct, find-tabs |
| Connecting | Card: Twitch's page in the browser, the code, what is shared and what not. Over or refused: the reason and "Get a new code" | sign, sign-over |
| Twitch, connected | Before a word is typed the followed channels that are live. Asked for when they show (not at the player's start before a key or the mouse is used), at most once a minute, after a failure again in 10 s. The first 20 | acct-in |
| Twitch, searched | Games whose name begins with the words, then the channels Twitch finds for them by name (two requests; Twitch has no search in video titles, and the window says so). A live row plays. A game opens this week's most watched videos, a channel its newest past ones (one request), with "Back to the results" | twitch, twitch-inside, twitch-failed |
| In a playlist | A link that names a playlist (not YouTube's endless mixes): previous / next beside -10 / +30. At the end of a video "Up next in 5 s" with Play now and Cancel, and the rest of the playlist as the list. Nothing starts by itself outside a playlist | in-list, upnext |
| Refused video | Card: the reason, Try again, Open in browser, Close. What was open stays open | refused |
| Copied link | Card on Home: "Play the link you copied?" Only after a site was opened from Home (for 30 minutes, until something else is opened), only if something was copied since, and once | offer |
| Error | Card: "This video cannot be played", the player's reason, "Open another file" | error |
| Generator unavailable | Its button is greyed with the reason as its second line; multipliers above its limit are struck through | limited, none |
| Generation stopped | Line in the panel: "Frame generation is off: <reason>"; the fps button shows the source rate | limited, slowed |
| Upscale | Plain / AI. When AI cannot be used, a line says why | panel, limited |
| OptiSharpen | Off / When enlarged / Always, a strength slider unless off, and a line that says how large the video is shown, whether AI enlarged it, and whether it is sharpened | panel, slowed, limited |
| Neural Rendering unavailable | Switch greyed, reason line under it, no strength slider | limited |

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
| Volume | Slider | Up / Down, mouse wheel over the video; on Home the wheel scrolls the page, over rows that go sideways too |
| Full screen | | F, F11, double-click the video |
| Sources (Home) | Pick one | Ctrl+1 to Ctrl+4; in the bar Left / Right and Enter |
| Recents, Browse (Home) | Pick one | Ctrl+Tab; on them Left / Right and Enter |
| Cards, rows, buttons (Home) | | Arrows go to the nearest one that way; Up from the first row to the tabs, then to the sources, Down the other way |
| Remove (card) | Takes it off the list; the next card gets the focus | Delete |
| Clear this list | Asks, then empties this source's Recents | |
| Folder, "Back to the folders" | Opens its list, leaves it | Enter; Escape, Backspace (Left and Right only go along the cards) |
| Open a file (Home) | The player shows the file dialog; files can also be dropped | O |
| Link field (Home) | Enter plays | Ctrl+V on Home: Local, Browse, a copied link in the field, not yet played; not behind a message |
| Search videos | Beside a video: opens and closes the column. On Home: YouTube's Browse, or Twitch's if that is the source, the field in focus | Y |
| Sign out (Home, Twitch and Crunchyroll) | Beside the tabs | Right from Browse |
| YouTube / Twitch (search) | Which one is searched | Up from the field, then Left / Right and Enter |
| Lists (end card, search) | Pick a video | Up / Down, between the end card's columns Left / Right; on Twitch's side Right opens a row's list, Left goes back. On Home Right opens a row's list too, but only Escape, Backspace and the button go back |
| Escape | Closes menu, else a list opened in the search, else search, else panel; stops "Up next"; on the end card: Home; else leaves full screen. On Home: from a field to the tabs, else out of an opened list or folder, else leaves full screen | |

Tab / Shift+Tab reach every enabled control; Enter or Space presses the focused one; the focus is a cyan frame, shown
after keyboard use only. A click on the video plays / pauses. Icon buttons have a tip with their name and key.

All texts are in `src/ui/Text.h` (one place to translate).

Pictures of rows: the window reports which rows of its list are on screen (`UiCommand::InView`); the player fetches theirs and a
screenful around them, no larger than a card needs, and holds at most 64 MB of them.

## Checked against core.ux-review.sk

1 state: fps button and panel show what the player reports, never what was asked. 3 escape: Escape closes everything.
5 prevention: unusable multipliers cannot be pressed. 11 errors: reason plus next step. 12 colour: every state has a
word or a line-through, not colour alone. 13 blocked by the machine: shown with the reason. 15 keys: listed in tips.
Left out of the mockup on purpose (no function behind it yet): compare.
