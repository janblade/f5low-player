#pragma once
// Every text the player's controls show (English), in one place to translate later.

#include <string_view>

namespace text
{
inline constexpr const char* AppName = "F5Low Player";
inline constexpr const char* AfterMark = "Low Player"; // the title bar: the mark before it is the F5
inline constexpr const char* Back = "Back to Home (Backspace)";
inline constexpr const char* Minimise = "Minimise";
inline constexpr const char* Maximise = "Maximise";
inline constexpr const char* Restore = "Restore";
inline constexpr const char* Close = "Close";

inline constexpr const char* Play = "Play (Space)";
inline constexpr const char* Pause = "Pause (Space)";
inline constexpr const char* Back10 = "Back 10 seconds (Left)";
inline constexpr const char* Forward30 = "Forward 30 seconds (Right)";
inline constexpr const char* Position = "Position";
inline constexpr const char* Volume = "Volume";
inline constexpr const char* Mute = "Mute (M)";
inline constexpr const char* Unmute = "Unmute (M)";
inline constexpr const char* Tracks = "Subtitles and sound (S)";
inline constexpr const char* Speed = "Speed ([ and ])";
inline constexpr const char* Fullscreen = "Full screen (F)";
inline constexpr const char* LeaveFullscreen = "Leave full screen (F)";
inline constexpr const char* Smoothness = "Smoothness (G)";
inline constexpr const char* Loading = "Loading...";

inline constexpr const char* SubtitlesHead = "Subtitles";
inline constexpr const char* SoundHead = "Sound";
inline constexpr const char* SpeedHead = "Speed";
inline constexpr const char* Off = "Off";
inline constexpr const char* NoSound = "No sound in this video";

inline constexpr const char* PanelHead = "Smoothness";
inline constexpr const char* Fps = "fps";
inline constexpr const char* GeneratorHead = "Frame generator";
inline constexpr const char* MultiplierHead = "Multiplier";
inline constexpr const char* AsMade = "Off: the video as it was made";
inline constexpr const char* ExactFit = "An exact fit for your {hz} Hz screen";
inline constexpr const char* NoExactFit = "Not an exact fit for your {hz} Hz screen";
inline constexpr const char* GenerationOff = "Frame generation is off: ";
inline constexpr const char* SubtitleProblem = "These subtitles cannot be shown.";
// Frame generators by the player's internal names
inline const char* Generator(std::string_view name)
{
    return name == "tensor" ? "XeFG Tensor" : name == "fsr" ? "FSR" : name == "intel" ? "Intel XeFG" : "DLSS-G";
}
inline constexpr const char* NoGenerator = "none of the generators works here with this video";
inline constexpr const char* TooSlow = "too much for this computer right now";
inline constexpr const char* Slowed = "{m}x is too much for this computer: using {n}x";
inline constexpr const char* NowUsing = "Now using {name}.";
inline constexpr const char* NoneLeft = "Frame generation is off.";
inline constexpr const char* CrashedBefore = "Closed the player last time. Click to try again";
inline constexpr const char* ClickAgain = ". Click to try again";
inline constexpr const char* OrWord = " or ";
inline constexpr const char* CrashNotice = "The player closed last time while starting {name}: not used now unless you pick it.";
inline constexpr const char* TwoOnly = "2x only";
inline constexpr const char* UpTo = "Up to {n}x";
inline constexpr const char* Neural = "Neural Rendering";
inline constexpr const char* AiUpscale = "AI upscale";
inline constexpr const char* Strength = "Strength";

inline constexpr const char* UpscaleHead = "Upscale";
inline constexpr const char* UpscalePlain = "Plain";
inline constexpr const char* UpscaleAi = "AI";
inline constexpr const char* AiProblem = "AI upscale is off: ";
inline constexpr const char* WithAi = " with AI";
inline constexpr const char* SharpenHead = "OptiSharpen";
inline constexpr const char* SharpenEnlarged = "When enlarged";
inline constexpr const char* SharpenAlways = "Always";
inline constexpr const char* Enlarged = "Enlarged from {a}p to {b}p";
inline constexpr const char* FullSize = "Shown at its own size, {a}p";
inline constexpr const char* Smaller = "Shown smaller than it is, {a}p to {b}p";
inline constexpr const char* Sharpened = ": sharpened";
inline constexpr const char* NotSharpened = ": not sharpened";
inline constexpr const char* SharpenFailed = "OptiSharpen could not start. The next start of the player tries again.";

// Home: the sources by player::SourceId, and what they show
inline constexpr const char* SourceNames[] = { "Local", "YouTube", "Twitch", "Crunchyroll" };
inline constexpr const char* SourceTip = "{name} (Ctrl+{n})";
inline constexpr const char* TabNames[] = { "Recents", "Browse" };
inline constexpr const char* TabTip = "{name} (Ctrl+Tab)";
inline constexpr const char* RemoveRecent = "Remove";
inline constexpr const char* RemoveTip = "Remove from this list (Delete)";
inline constexpr const char* ClearList = "Clear this list";
inline constexpr const char* ClearHead = "Clear the {source} list?";
inline constexpr const char* ClearText = "The videos themselves are not deleted.";
inline constexpr const char* Clear = "Clear";
inline constexpr const char* NoRecentOf[] = { "Files you open appear here. Open one in Browse.",
                                              "YouTube videos you play appear here. Find one in Browse.",
                                              "Twitch videos and channels you play appear here. Find one in Browse.",
                                              "Crunchyroll has nothing for you to continue. Pick a show in Browse." };
inline constexpr const char* OpenFile = "Open a file...";
inline constexpr const char* OpenFileTip = "Open a file (O)";
inline constexpr const char* DropHint = "or drop a video anywhere on this window";
inline constexpr const char* FoldersHead = "Folders you opened videos from";
inline constexpr const char* FoldersNone = "Folders you open videos from appear here.";
inline constexpr const char* FolderTip = "Show its videos";
inline constexpr const char* BackToFolders = "Back to the folders";
inline constexpr const char* BackTip = "{name} (Escape)";
inline constexpr const char* FolderEmpty = "This folder has no videos the player knows.";
inline constexpr const char* FolderGone = "This folder cannot be read. It may have been moved or its drive is not connected.";
inline constexpr const char* FolderFirst = "The first {n} of {all} videos";
inline constexpr const char* LinkHead = "Play a link";
inline constexpr const char* LinkNote = "A link to a video on any site. YouTube and Twitch links work here too.";
inline constexpr const char* ChooseFile = "Choose file";
inline constexpr const char* LinkHint = "Paste a link to a video";
inline constexpr const char* PlayLink = "Play";
inline constexpr const char* NotALink = "That is not a link to a video. Copy the whole address of its page, from https:// on.";
inline constexpr const char* Quality = "Quality";
inline constexpr const char* OnlyQuality = "Original"; // a link that does not say its height
inline constexpr const char* AddOnLine = "Link add-on: yt-dlp {y}, Deno {d}";
inline constexpr const char* AddOnNone = "Link add-on: not on this PC yet";
inline constexpr const char* AddOnNeedHead = "{source} needs the link add-on";
inline constexpr const char* AddOnGet = "Download the add-on";
inline constexpr const char* AddOnUpdate = "Update";
inline constexpr const char* AddOnRemove = "Remove";
inline constexpr const char* AskHead = "Play videos from links?";
inline constexpr const char* AskText = "Playing a link needs two free programs: yt-dlp (finds the video on its page) and Deno (runs "
                                       "YouTube's page code for it). They are downloaded from their official GitHub pages, "
                                       "about {n} MB, into the player's own folder.";
inline constexpr const char* DownloadAndPlay = "Download and play";
inline constexpr const char* NotNow = "Not now";
inline constexpr const char* InstallHead = "Downloading the add-on";
inline constexpr const char* UpdateHead = "Updating the add-on";
inline constexpr const char* Looking = "Looking for the newest versions...";
inline constexpr const char* Downloading = "Downloading {what}... {n}%";
inline constexpr const char* Resolving = "Getting the video from {service}...";
inline constexpr const char* LinkFailed = "That did not work";
inline constexpr const char* LinkLost = "The connection to {service} was lost again.";
inline constexpr const char* NoStreams = "This video has no streams the player can play.";
inline constexpr const char* ListNeedsAddOn = "The link add-on is needed for this list.";
inline constexpr const char* NoFolder = "Windows gave the player no folder of its own, so links cannot be used.";
inline constexpr const char* Cancel = "Cancel";
inline constexpr const char* TryAgain = "Try again";
inline constexpr const char* Live = "LIVE";
inline constexpr const char* LiveRecent = "Live";
inline constexpr const char* LiveOver = "The live stream has ended";
inline constexpr const char* EndRecents = "{source} recents";
inline constexpr const char* NoRecent = "Files you open appear here."; // on the end card

inline constexpr const char* FindTip = "Search YouTube or Twitch in the player (Y)";
inline constexpr const char* SearchVideos = "Search videos";
inline constexpr const char* TabYouTube = "YouTube";
inline constexpr const char* TabTwitch = "Twitch";
inline constexpr const char* FindHint = "Words to search for";
inline constexpr const char* YouTubeHint = "Words to search for, or a link";
inline constexpr const char* YouTubeStart = "Type words and press Enter, or paste a link to play it. Nothing is asked of YouTube until you do. Your searches are not kept.";
inline constexpr const char* ChannelsHead = "Channels you watched";
inline constexpr const char* ChannelsNote = "A channel shows its newest videos here.";
inline constexpr const char* BackToChannels = "Back to the channels";
inline constexpr const char* OpenYouTube = "Open youtube.com in your browser";
inline constexpr const char* FindGo = "Search";
inline constexpr const char* FindStart = "Type words and press Enter. The results open here, in the player.";
inline constexpr const char* FindWait = "Searching YouTube...";
inline constexpr const char* FindCount = "{n} videos";
inline constexpr const char* FindFailed = "The search did not work.";
inline constexpr const char* FindNone = "No videos found. Try other words.";
inline constexpr const char* Finished = "Finished";
inline constexpr const char* PlayAgain = "Play again";
inline constexpr const char* PlayAgainTip = "Play again (Space)";
inline constexpr const char* MoreFrom = "More from {channel}";
inline constexpr const char* NextInList = "Next in the playlist";
inline constexpr const char* UpNext = "Up next in {n} s";
inline constexpr const char* PlayNow = "Play now";
inline constexpr const char* Previous = "Previous in the playlist (Page Up)";
inline constexpr const char* Next = "Next in the playlist (Page Down)";
inline constexpr const char* ThisChannel = "this channel";
inline constexpr const char* ListFailed = "The list did not load.";
inline constexpr const char* ListNone = "This channel shows no other videos.";
inline constexpr const char* ChannelNone = "This channel shows no videos.";
inline constexpr const char* RefusedHead = "{service} did not play this video";
inline constexpr const char* OpenInBrowser = "Open in browser";
// Sites opened in the computer's own browser. Only ones whose videos were seen to play here
struct Site
{
    const char *name, *shown, *address;
};
inline constexpr Site Sites[] = { { "YouTube", "youtube.com", "https://www.youtube.com/" },
                                  { "Dailymotion", "dailymotion.com", "https://www.dailymotion.com/" },
                                  { "TED", "ted.com", "https://www.ted.com/talks" } };
inline constexpr const char* OtherSites = "Other sites";
inline constexpr const char* OtherSitesHint = "They open in your browser. Copy a video's link there and come back. The player asks before it plays.";
inline constexpr const char* SiteTip = "Opens {address} in your browser";
inline constexpr const char* SiteOpened = "Opened {address} in your browser. Copy a video's link and come back.";
inline constexpr const char* OfferHead = "Play the link you copied?";
inline constexpr const char* OfferWhy = "You opened {site} from here, so the player looked at the clipboard once. Nothing plays unless you say so.";

// The connection to Twitch. Every sentence must be true of src/twitch and src/player/Account.cpp
inline constexpr const char* AcctHead = "Channels you follow";
inline constexpr const char* AcctOffer = "Connect Twitch to search it here and to see which channels you follow are live. Optional. No password is typed in the player.";
inline constexpr const char* ConnectTwitch = "Connect Twitch...";
inline constexpr const char* ConnectedAs = "Connected to Twitch as {name}";
inline constexpr const char* SignOut = "Sign out";
inline constexpr const char* TwitchPane = "Connect Twitch to search it here and to see which channels you follow are live. Optional. No password is typed in the player. It does not unlock subscriber-only videos.";
inline constexpr const char* TwitchBlocked = "Twitch cannot be searched in this build of the player. Twitch links still play: paste one under Local.";
inline constexpr const char* CrunchyBlockedHead = "Crunchyroll cannot be used on this PC";
inline constexpr const char* CrunchyBlockedBuild = "This build of the player is not registered with Crunchyroll. Local files, YouTube and Twitch still work.";
inline constexpr const char* CrunchyBlockedFolder = "Windows gave the player no folder of its own, so it cannot keep a Crunchyroll sign-in. Local files, YouTube and Twitch still work.";
inline constexpr const char* LiveWait = "Asking Twitch...";
inline constexpr const char* LiveFirst = "The first {n} that are live.";
inline constexpr const char* LiveHead = "Live now";
inline constexpr const char* LiveHint = "Channels you follow. The first {n} that are live.";
inline constexpr const char* LiveNone = "None of them is live right now.";
// Its search. Twitch has none in the titles of videos: nothing here may promise one
inline constexpr const char* TwitchHint = "A channel or a game";
inline constexpr const char* TwitchStart = "Type the name of a channel or a game and press Enter. Twitch cannot search by a video's title.";
inline constexpr const char* TwitchPick = "What Twitch found for your words: games and channels.";
inline constexpr const char* TwitchNone = "Twitch found no channel or game for these words. Try the start of a channel's name.";
inline constexpr const char* TwitchPast = "Past videos";
inline constexpr const char* TwitchGame = "Game: most watched videos this week";
inline constexpr const char* BackToResults = "Back to the results";
inline constexpr const char* PastOf = "Past videos of {name}";
inline constexpr const char* GameTop = "{name}: most watched this week";
inline constexpr const char* PastNone = "This channel keeps no past videos.";
inline constexpr const char* GameNone = "No videos of this game this week.";
inline constexpr const char* SignHead = "Connect Twitch";
inline constexpr const char* SignWhat = "Lets you search Twitch and shows which channels you follow are live, here in the player. It does not unlock subscriber-only videos.";
inline constexpr const char* SignCodeWait = "Asking Twitch for a code...";
inline constexpr const char* SignStep1 = "Open Twitch's page in your browser.";
inline constexpr const char* SignOpen = "Open twitch.tv/activate";
inline constexpr const char* SignStep2 = "The code there must be this one.";
inline constexpr const char* CopyCode = "Copy code";
inline constexpr const char* Copied = "Copied";
inline constexpr const char* SignStep3 = "Twitch shows what the player asks for. Say yes there.";
inline constexpr const char* SignFact1 = "No password here. You type it only on twitch.tv. The player never sees it.";
inline constexpr const char* SignFact2 = "Twitch tells the player your account's name and the channels you follow, and sees what you search for and open here. The player cannot chat, post, buy or change anything.";
inline constexpr const char* SignFact3 = "Sign out any time on Home, under Twitch. That deletes the player's key from this PC.";
inline constexpr const char* SignWaiting = "Waiting for Twitch... The code works for {n} more min.";
inline constexpr const char* SignNewCode = "Get a new code";

// The connection to Crunchyroll, and what it shows. Every sentence must be true of src/crunchyroll and src/player/Account.cpp
inline constexpr const char* NotYetHead = "Not set up yet"; // over the sentence of a source that plays nothing
inline constexpr const char* CrunchyNoPlay = "Playing Crunchyroll episodes is not set up yet.";
inline constexpr const char* CrunchyRecentNote = "This list comes from your Crunchyroll account.";
inline constexpr const char* CrunchyWatchlist = "Watchlist";
inline constexpr const char* CrunchyWatchlistNone = "Your watchlist is empty.";
inline constexpr const char* CrunchyAll = "All shows";
inline constexpr const char* CrunchyOrders[] = { "Most popular", "Newly added", "A to Z" }; // crunchyroll::Sort
inline constexpr const char* CrunchyEvery = "Every category";
inline constexpr const char* CrunchyBefore = "Previous page";
inline constexpr const char* CrunchyMore = "Next page";
inline constexpr const char* CrunchyNoShows = "Crunchyroll has no shows here.";
inline constexpr const char* CrunchyNone = "Crunchyroll found nothing for these words. Try the start of a show's name.";
inline constexpr const char* CrunchyNoSeason = "Crunchyroll did not say which seasons this show has. Open it from a row with one of its episodes to see that season.";
inline constexpr const char* CrunchyNoEpisodes = "Crunchyroll shows no episodes of this season.";
inline constexpr const char* CrunchyNoShow = "Crunchyroll did not say which show this is.";
inline constexpr const char* Seasons = "Seasons";
inline constexpr const char* SeasonCurrent = "The season you are looking at";
inline constexpr const char* BackToRows = "Back to the rows";
inline constexpr const char* BackOne = "Back";
inline constexpr const char* Episodes = "{n} episodes";
inline constexpr const char* OneEpisode = "1 episode";
inline constexpr const char* MinutesLong = "{n} min";

// What the search and the sign-in say, by the service they are for
struct Service
{
    const char *hint, *start, *wait, *pick, *offer, *pane, *connect, *head, *named, *nameless;
    const char *what, *codeWait, *step1, *open, *step3, *fact1, *fact2, *fact3, *waiting; // the message with the code
};
inline constexpr Service TwitchWords = { TwitchHint, TwitchStart, LiveWait, TwitchPick, AcctOffer, TwitchPane, ConnectTwitch, SignHead, ConnectedAs, "",
                                         SignWhat, SignCodeWait, SignStep1, SignOpen, SignStep3, SignFact1, SignFact2, SignFact3, SignWaiting };
inline constexpr Service CrunchyWords = {
    "Search Crunchyroll", "", "Asking Crunchyroll...", "", "",
    "Sign in to see what you watched on Crunchyroll and to look through its shows here. Optional. No password is typed in the player. Its episodes do not play here yet.",
    "Sign in...", "Sign in to Crunchyroll", "Connected to Crunchyroll as {name}", "Connected to Crunchyroll",
    "Shows what you watched on Crunchyroll and lets you look through its shows, here in the player. Its episodes do not play here yet.",
    "Asking Crunchyroll for a code...", "Open Crunchyroll's page in your browser.", "Open crunchyroll.com/activate",
    "Sign in on that page if it asks, and say yes there.",
    "No password here. You type it only on crunchyroll.com. The player never sees it.",
    "Crunchyroll tells the player your profile's name, what you watched and your watchlist, and sees what you search for and open here. Its answer also holds your e-mail address, which the player neither shows nor keeps. The player changes nothing in your account.",
    "Sign out any time on Home, under Crunchyroll. That deletes the player's key from this PC. To end the connection too, remove it under your devices on crunchyroll.com.",
    "Waiting for Crunchyroll... The code works for {n} more min." };

inline constexpr const Service& WordsOf(int source) { return source == 3 ? CrunchyWords : TwitchWords; } // player::SourceId

inline constexpr const char* ErrorHead = "This video cannot be played";
inline constexpr const char* OpenAnother = "Open another file";
inline constexpr const char* ChannelWord = "Channel"; // in Recents: not known to be live
inline constexpr const char* Watched = "Watched";
inline constexpr const char* MinutesLeft = "{n} min left";
inline constexpr const char* HoursLeft = "{h} h {m} min left";
inline constexpr const char* VideoFiles = "Video files";
inline constexpr const char* AllFiles = "All files";
inline constexpr const char* GpuLost = "The graphics card stopped answering, so playback has stopped. Close the player and open it again.";
inline constexpr const char* NoGpu = "The player needs a graphics card with Direct3D 12, and found none. If yours is from 2015 or newer, install its "
                                     "newest driver and try again.";
inline constexpr const char* Failed = "The player cannot go on: ";
} // namespace text
