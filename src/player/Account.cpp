#include "Account.h"
#include "core/Clock.h"

#include <condition_variable>
#include <mutex>

namespace player
{
namespace fs = std::filesystem;

struct Account::Shared
{
    enum Order { None, SignIn, List, Out };

    twitch::Service service {};
    fs::path file;
    std::mutex m;
    std::condition_variable cv;
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    Order order = None;
    View view;
    twitch::Key key;
    double checked = -1e9, asked = -1e9; // when the key was looked at, and the list
    bool news = false, stop = false, done = false;

    // Under the lock, for a new order: what runs is stopped
    void Give(Order next)
    {
        *cancel = true;
        cancel = std::make_shared<std::atomic<bool>>(false);
        order = next;
        news = true;
        cv.notify_all();
    }

    void Lose() // under the lock
    {
        std::error_code none;
        fs::remove(file, none);
        key = {};
        view.name.clear();
        view.live.clear();
        view.listed = view.loading = false;
        checked = asked = -1e9;
    }

    void Run()
    {
        std::unique_lock lock(m);
        while (!stop)
        {
            if (order == None)
            {
                cv.wait(lock);
                continue;
            }
            const Order now = std::exchange(order, None);
            const auto stopped = cancel;
            twitch::Key mine = key;
            if (now == Out)
                Lose(); // here first, whatever Twitch says
            lock.unlock();
            std::string problem;
            bool ended = false;
            try
            {
                if (now == SignIn)
                    ended = !Sign(*stopped, stopped);
                else if (now == Out && !mine.access.empty())
                    service.Revoke(mine, *stopped);
                else if (now == List && !mine.access.empty())
                    Following(mine, *stopped, stopped);
            }
            catch (const std::exception& e)
            {
                problem = e.what();
            }
            lock.lock();
            if (*stopped)
                continue;
            if (now == List)
                view.loading = false;
            if (now == Out) // deleted here; Twitch lets it run out by itself
                problem.clear();
            if (now == SignIn && (ended || !problem.empty()))
                view.ended = true, view.code.clear();
            if (!problem.empty())
                view.problem = problem;
            news = true;
        }
        done = true;
        cv.notify_all();
    }

    // False: refused, or the code ran out
    bool Sign(const std::atomic<bool>& cancelled, const std::shared_ptr<std::atomic<bool>>& mine)
    {
        const twitch::Code code = service.Begin(cancelled);
        const double until = Clock::Qpc() + code.seconds;
        {
            std::lock_guard lock(m);
            if (*mine)
                return true;
            view.code = code.user, view.page = code.page, view.until = until;
            news = true;
        }
        twitch::Key fresh;
        int failures = 0;
        while (Clock::Qpc() < until)
        {
            {
                std::unique_lock lock(m);
                cv.wait_for(lock, std::chrono::duration<double>(code.interval), [&] { return stop || *mine; });
                if (*mine)
                    return true;
            }
            twitch::Said said = twitch::Said::Waiting;
            try
            {
                said = service.Ask(code, fresh, cancelled);
                failures = 0;
            }
            catch (const youtube::Cancelled&)
            {
                throw;
            }
            catch (const std::exception&) // the connection may come back while the code is good
            {
                if (++failures == 5)
                    throw;
            }
            if (said == twitch::Said::No)
            {
                std::lock_guard lock(m);
                view.problem = "Twitch says no, or the code was used already. Nothing was connected.";
                return false;
            }
            if (said == twitch::Said::Yes)
            {
                std::lock_guard lock(m);
                if (*mine)
                    return true;
                twitch::Save(file, fresh);
                key = fresh;
                view = { .offered = true, .name = fresh.login, .loading = true };
                checked = Clock::Qpc();
                order = List;
                news = true;
                return true;
            }
        }
        std::lock_guard lock(m);
        view.problem = "The code ran out. Nothing was connected.";
        return false;
    }

    void Following(twitch::Key& mine, const std::atomic<bool>& cancelled, const std::shared_ptr<std::atomic<bool>>& token)
    {
        if (Clock::Qpc() - checked > 55 * 60)
        {
            bool changed = false;
            // a renewed key must not get lost: this part is not cancelled by a new order, only by its time limit
            const std::atomic<bool> never { false };
            const bool good = service.Check(mine, changed, never);
            std::lock_guard lock(m);
            if (key.access.empty()) // signed out meanwhile
                return;
            if (!good)
            {
                Lose();
                throw std::runtime_error("Twitch ended the connection. Connect again.");
            }
            key = mine;
            view.name = mine.login;
            checked = Clock::Qpc();
            if (changed)
                twitch::Save(file, mine);
        }
        std::vector<youtube::Found> live = service.Live(mine, cancelled);
        std::lock_guard lock(m);
        if (*token)
            return;
        view.live = std::move(live);
        view.listed = true;
        view.problem.clear();
        asked = Clock::Qpc();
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
        done = _s->cv.wait_for(lock, std::chrono::seconds(1), [this] { return _s->done; });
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
    _s->view = { .offered = true, .signing = true };
    _s->Give(Shared::SignIn);
}

void Account::Cancel()
{
    std::lock_guard lock(_s->m);
    if (!_s->view.signing)
        return;
    _s->view = { .offered = true };
    _s->Give(Shared::None);
}

void Account::SignOut()
{
    std::lock_guard lock(_s->m);
    if (_s->view.name.empty())
        return;
    _s->view = { .offered = true };
    _s->Give(Shared::Out);
}

void Account::Look()
{
    std::lock_guard lock(_s->m);
    if (_s->view.name.empty() || _s->view.loading || Clock::Qpc() - _s->asked < 60)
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
