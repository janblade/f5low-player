#pragma once
// The small pictures of listed videos: fetched on threads of their own, a few at a time, kept in memory only, and never more
// than Budget of them, whatever is wanted.
#include "Links.h"
#include "media/Gpu.h"

#include <condition_variable>
#include <map>
#include <mutex>

namespace player
{
class Pictures
{
  public:
    // A card is 285 x 160 or 112 x 168 in a window of 1280 x 720, and 1.5 times that in one of 1920 x 1080: this is as large as one gets
    static constexpr uint32_t MostWidth = 480, MostHeight = 360;
    static constexpr uint32_t LargeWidth = 1280, LargeHeight = 720; // the one that is drawn over the whole width
    // At that size 129 wide pictures or 194 upright ones. The fullest screen shows some 20 or 60 cards, and as many again are wanted
    // on each side of them: all of it fits, with some of where the user was before. Their textures take the same once more
    static constexpr size_t AtOnce = 6; // each is a connection of its own, and most of its time is waiting
    static constexpr size_t Budget = 64u << 20;

    explicit Pictures(const LinkBackend& backend);
    ~Pictures(); // cancels; at most 1 s, after that the threads are left behind
    Pictures(const Pictures&) = delete;
    Pictures& operator=(const Pictures&) = delete;

    // These and no others, the most wanted first: those that do not fit any more are not fetched. Each is asked for once while it is kept
    // large: the one of them that is
    void Want(const std::vector<std::string>& pageLinks, const std::string& large = {});
    std::shared_ptr<const Image> Get(const std::string& pageLink) const; // none: not here yet, or it has none
    bool News(); // something came since the last call

  private:
    struct Shared;
    std::shared_ptr<Shared> _s;
    std::vector<std::thread> _threads;
};
} // namespace player
