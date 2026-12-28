#pragma once
// The small pictures of listed videos: fetched one after the other on a thread of their own, kept in memory only.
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
    explicit Pictures(const LinkBackend& backend);
    ~Pictures(); // cancels; at most 1 s, after that the thread is left behind
    Pictures(const Pictures&) = delete;
    Pictures& operator=(const Pictures&) = delete;

    void Want(const std::vector<std::string>& pageLinks); // these and no others; each is asked for once
    std::shared_ptr<const Image> Get(const std::string& pageLink) const; // none: not here yet, or it has none
    bool News(); // something came since the last call

  private:
    struct Shared;
    std::shared_ptr<Shared> _s;
    std::thread _thread;
};
} // namespace player
