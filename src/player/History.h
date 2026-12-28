#pragma once
// What was opened here, on the disk: files and other sites' links in recent.txt, every other source's videos and channels
// (YouTube, Twitch...) in history.txt. A user, a crash or another program can break both.
#include "Source.h"

namespace player
{
std::string WriteLocal(const std::vector<Source>& sources, const std::vector<Recent>& recent);
std::string WriteHistory(const std::vector<Source>& sources, const std::vector<Recent>& recent); // of the others
// Only links as the player makes them that a source claims, with cleaned texts; MaxRecent of each source.
std::vector<Recent> ReadHistory(const std::vector<Source>& sources, std::string_view text);
// Both. Before there was a history.txt, recent.txt held all of them: those come along
std::vector<Recent> ReadRemembered(const std::vector<Source>& sources, std::string_view recentText, std::string_view historyText);
} // namespace player
