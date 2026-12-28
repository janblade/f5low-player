#include "Account.h"
#include "core/Clock.h"

#include <condition_variable>
#include <mutex>

namespace player
{
namespace fs = std::filesystem;
using youtube::Cancelled;

namespace
{
constexpr const char* kOddAnswer = "Twitch sent an answer the player does not understand. Try again later.";
constexpr const char* kNotDeleted = "Windows did not let the player delete its key (twitch.key in the player's data folder). Close other programs and sign out once more.";

// Two players may be open at once with the same key, and it can be renewed once only: one of them at a time.
class OneAtATime
{
  public:
    OneAtATime(const fs::path& file, const std::atomic<bool>& cancel)
        : _mutex(CreateMutexW(nullptr, FALSE, (L"Local\\F5LowPlayer.Twitch." + std::to_wstring(std::hash<std::wstring> {}(file.wstring()))).c_str()))
    {
        for (DWORD got = WAIT_TIMEOUT; _mutex && got == WAIT_TIMEOUT;)
        {
            if (cancel)
            {
                CloseHandle(_mutex);
                throw Cancelled();
            }
            got = WaitForSingleObject(_mutex, 100); // left behind by one that ended: ours too
        }
    }
    ~OneAtATime()
    {
        if (_mutex)
            ReleaseMutex(_mutex), CloseHandle(_mutex);
    }
    OneAtATime(const OneAtATime&) = delete;
    OneAtATime& operator=(const OneAtATime&) = delete;

  private:
    HANDLE _mutex;
};
} // namespace

struct Account::Shared
{
    enum Order { None, SignIn, List };

    twitch::Service service {};
    fs::path file;
    std::mutex m;
    std::condition_variable cv;
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    Order order = None;
    View view;
    twitch::Key key;
    int generation = 0;               // counts what the user decided: what began before does not touch the key any more
    std::vector<twitch::Key> giveBack; // to be told to Twitch, whatever else is asked for
    bool unsaved = false;             // the file has not got the key yet
    double checked = -1e9, asked = -1e9; // when the key was looked at, and the list
    bool news = false, stop = false, done = false, renewing = false;

    // All of these under the lock

    void Give(Order next) // a new order: what runs is stopped
    {
        *cancel = true;
        cancel = std::make_shared<std::atomic<bool>>(false);
        order = next;
        news = true;
        cv.notify_all();
    }
    void Forget() // nobody is connected any more. The file goes now, not when the worker finds the time
    {
        key = {};
        unsaved = false;
        checked = asked = -1e9;
        view = { .offered = true, .problem = twitch::Delete(file) ? "" : kNotDeleted };
        news = true;
    }
    void Keep()
    {
        unsaved = true;
        twitch::Save(file, key);
        unsaved = false;
    }
    void Pause(std::unique_lock<std::mutex>& lock, double seconds, const std::atomic<bool>& mine)
    {
        cv.wait_for(lock, std::chrono::duration<double>(seconds), [&] { return stop || mine; });
        if (stop || mine)
            throw Cancelled();
    }

    void Run()
    {
        std::unique_lock lock(m);
        while (!stop)
        {
            if (order == None && giveBack.empty())
            {
                cv.wait(lock);
                continue;
            }
            const Order now = std::exchange(order, None);
            const auto mine = cancel;
            twitch::Key back;
            if (now == None)
                back = giveBack.back(), giveBack.pop_back();
            lock.unlock();
            std::string problem;
            bool stopped = false;
            try
            {
                if (now == SignIn)
                    Sign(*mine);
                else if (now == List)
                    Following(*mine);
                else
                    service.Revoke(back, *mine);
            }
            catch (const Cancelled&)
            {
                stopped = true;
            }
            catch (const std::exception& e)
            {
                problem = e.what();
            }
            catch (...)
            {
                problem = kOddAnswer;
            }
            lock.lock();
            if (now == None)
            {
                if (stopped) // by an order; else Twitch lets the key run out by itself
                    giveBack.push_back(back);
                continue;
            }
            if (*mine)
                continue;
            news = true;
            if (now == List)
            {
                view.loading = false;
                asked = Clock::Qpc() - (problem.empty() ? 0 : 50); // after a failure again in 10 s
            }
            else if (!problem.empty())
                view.ended = true, view.code.clear();
            if (!problem.empty())
                view.problem = problem;
        }
        done = true;
        cv.notify_all();
    }

    void Sign(const std::atomic<bool>& mine)
    {
        const twitch::Code code = service.Begin(mine);
        const double until = Clock::Qpc() + code.seconds;
        std::unique_lock lock(m);
        if (mine)
            throw Cancelled();
        const int began = generation;
        view.code = code.user, view.page = code.page, view.until = until;
        news = true;
        twitch::Key fresh;
        double interval = code.interval;
        for (int failures = 0; fresh.access.empty();)
        {
            Pause(lock, interval, mine);
            if (Clock::Qpc() >= until)
                throw std::runtime_error("The code ran out. Nothing was connected.");
            lock.unlock();
            twitch::Said said = twitch::Said::Waiting;
            try
            {
                said = service.Ask(code, fresh, mine);
                failures = 0;
            }
            catch (const Cancelled&)
            {
                throw;
            }
            catch (const std::exception&) // the connection may come back while the code is good
            {
                if (++failures == 5)
                    throw;
            }
            lock.lock();
            if (said == twitch::Said::No)
                throw std::runtime_error("Twitch says no, or the code was used already. Nothing was connected.");
            if (said == twitch::Said::Slower)
                interval += 5;
        }
        // Twitch has given out a key: from here on it is kept or given back
        try
        {
            for (int tries = 1;; ++tries)
            {
                lock.unlock();
                std::string why = kOddAnswer;
                bool good = false;
                try
                {
                    good = service.Validate(fresh, mine);
                }
                catch (const Cancelled&)
                {
                    lock.lock();
                    throw;
                }
                catch (const std::exception& e)
                {
                    why = e.what();
                }
                lock.lock();
                if (good)
                    break;
                if (tries == 4)
                    throw std::runtime_error(why);
                Pause(lock, 2, mine);
            }
            if (mine || began != generation)
                throw Cancelled();
            key = fresh;
            Keep();
        }
        catch (...)
        {
            if (!lock.owns_lock())
                lock.lock();
            key = {};
            unsaved = false;
            giveBack.push_back(fresh);
            throw;
        }
        view = { .offered = true, .name = fresh.login, .loading = true };
        checked = Clock::Qpc();
        order = List;
        news = true;
    }

    bool Kept() const // no file: signed out, maybe in another player
    {
        std::error_code ec;
        return fs::exists(file, ec) || ec;
    }

    // Renews the key where Twitch does not take it any more. False: nobody is connected any more.
    bool Check(twitch::Key& own, int began, const std::atomic<bool>& mine)
    {
        const OneAtATime one(file, mine);
        const twitch::Key kept = twitch::Load(file); // another player may have renewed it, or signed out
        {
            std::lock_guard lock(m);
            if (began != generation)
                throw Cancelled();
            if (!Kept())
            {
                Forget();
                return false;
            }
            if (kept.access.empty() && !unsaved)
                throw std::runtime_error("The connection to Twitch could not be read from this PC just now.");
            if (!unsaved)
                key = own = kept;
        }
        if (!service.Validate(own, mine))
        {
            {
                std::lock_guard lock(m);
                if (stop || mine)
                    throw Cancelled();
                renewing = true; // from here to the file it is not stopped: the old key is used up
            }
            twitch::Key fresh = own;
            bool good = false;
            try
            {
                const std::atomic<bool> never { false };
                good = service.Renew(fresh, never);
            }
            catch (...)
            {
                std::lock_guard lock(m);
                renewing = false;
                cv.notify_all();
                throw;
            }
            std::unique_lock lock(m);
            renewing = false;
            cv.notify_all();
            if (began != generation || (good && !Kept())) // signed out here, or in another player
            {
                if (good)
                    giveBack.push_back(fresh);
                if (began == generation)
                    Forget();
                throw Cancelled();
            }
            if (!good)
            {
                Forget();
                throw std::runtime_error("Twitch ended the connection. Connect again.");
            }
            key = own = fresh;
            Keep();
            lock.unlock();
            if (!service.Validate(own, mine)) // the new one too, before its first use
                throw std::runtime_error(kOddAnswer);
        }
        std::lock_guard lock(m);
        if (began != generation)
            throw Cancelled();
        checked = Clock::Qpc();
        view.name = own.login;
        if (unsaved)
            Keep();
        return true;
    }

    void Following(const std::atomic<bool>& mine)
    {
        twitch::Key own;
        int began = 0;
        bool old = false;
        {
            std::lock_guard lock(m);
            own = key, began = generation;
            old = Clock::Qpc() - checked > 55 * 60 || unsaved;
        }
        if (own.access.empty() || (old && !Check(own, began, mine)))
            return;
        std::vector<youtube::Found> live;
        if (!service.Live(own, live, mine)) // it ran out, or was taken back, since it was looked at
            if (!Check(own, began, mine) || !service.Live(own, live, mine))
                throw std::runtime_error("Twitch did not hand out the list.");
        std::lock_guard lock(m);
        if (mine || began != generation)
            throw Cancelled();
        view.live = std::move(live);
        view.listed = true;
        view.problem.clear();
    }
};

Account::Account(twitch::Service service, fs::path file) : _s(std::make_shared<Shared>())
{
    _s->service = service;
    _s->file = std::move(file);
    _s->view.offered = service.clientId && *service.clientId && _s->file.is_absolute();
    if (_s->view.offered)
        _s->key = twitch::Load(_s->file);
    _s->view.name = _s->key.login;
    _thread = std::thread([s = _s] {
        SetThreadDescription(GetCurrentThread(), L"twitch");
        s->Run();
    });
}

Account::~Account()
{
    bool done = false;
    {
        std::unique_lock lock(_s->m);
        *_s->cancel = true;
        _s->stop = true;
        _s->cv.notify_all();
        _s->cv.wait_for(lock, std::chrono::seconds(8), [this] { return !_s->renewing; });
        done = _s->cv.wait_for(lock, std::chrono::seconds(1), [this] { return _s->done; });
        if (_s->unsaved && _s->Kept()) // not after a sign-out in another player
            try
            {
                _s->Keep();
            }
            catch (const std::exception&) // it connects again next time
            {
            }
    }
    if (done)
        _thread.join();
    else
        _thread.detach(); // as in ~Links
}

void Account::Connect()
{
    std::lock_guard lock(_s->m);
    if (!_s->view.offered || !_s->view.name.empty())
        return;
    ++_s->generation;
    _s->view = { .offered = true, .signing = true };
    _s->Give(Shared::SignIn);
}

void Account::Cancel()
{
    std::lock_guard lock(_s->m);
    if (!_s->view.signing)
        return;
    ++_s->generation;
    _s->view = { .offered = true };
    _s->Give(Shared::None);
}

void Account::SignOut()
{
    std::lock_guard lock(_s->m);
    if (_s->view.name.empty())
        return;
    ++_s->generation;
    if (!_s->key.access.empty())
        _s->giveBack.push_back(_s->key);
    const std::string name = _s->view.name;
    _s->Forget();
    if (!_s->view.problem.empty()) // so that Sign out is still there
        _s->view.name = name;
    _s->Give(Shared::None);
}

void Account::Look()
{
    std::lock_guard lock(_s->m);
    if (_s->key.access.empty() || _s->view.loading || Clock::Qpc() - _s->asked < 60)
        return;
    _s->view.loading = true;
    _s->view.problem.clear();
    _s->Give(Shared::List);
}

Account::View Account::Now() const
{
    std::lock_guard lock(_s->m);
    return _s->view;
}

bool Account::News()
{
    std::lock_guard lock(_s->m);
    return std::exchange(_s->news, false);
}
} // namespace player
