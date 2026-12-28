#pragma once
// The videos in a folder: file names only, read away from the presenter's thread, as a drive may be slow or gone.
#include "Source.h"

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace player
{
// By the name's end, as in the Open dialog.
bool IsVideo(std::wstring_view name);

// On a drive of this computer that is there: looking into it asks no other one. driveType: GetDriveTypeW, or a test's own
bool OnThisPc(const std::wstring& folder, const std::function<unsigned(const wchar_t* root)>& driveType = {});

// A name from the disk (UTF-8) as the window shows it: without what cannot be seen and could pass it off as another.
std::string PlainName(std::string_view name);

struct FolderVideos
{
    bool read = false;               // not: the folder is gone or may not be read
    std::vector<std::wstring> names; // whatever the disk holds: not to be trusted as text
};
// The plain video files of a folder, in Explorer's order; neither its folders nor links are followed. At most `limit`
// files of any kind are looked at.
FolderVideos VideosIn(const std::wstring& folder, size_t limit = 20000);

// Local's pages for the window. For one thread. Each folder is read by a thread of its own, left behind if the player ends first.
class Folders
{
  public:
    explicit Folders(Source local);
    void Look(const std::wstring& folder); // again; what was found before stays until the answer
    bool Take();                           // true: something new since the last time
    const FolderVideos* Found(const std::wstring& folder) const; // null: not known yet
  private:
    struct Shared;
    std::shared_ptr<Shared> _s;
    std::map<std::wstring, FolderVideos> _found;
};
} // namespace player
