#include "Account.h"
#include "core/Clock.h"

#include <windows.h>

#include <wincrypt.h>

#include <algorithm>
#include <condition_variable>
#include <fstream>
#include <mutex>

namespace player
{
namespace fs = std::filesystem;
using youtube::Cancelled;

namespace
{
// Two players may be open at once with the same key, and it can be renewed once only: one of them at a time.
class OneAtATime
{
  public:
    OneAtATime(const fs::path& file, const std::string& service, const std::atomic<bool>& cancel)
        : _mutex(CreateMutexW(nullptr, FALSE, (L"Local\\F5LowPlayer." + std::wstring(service.begin(), service.end()) + L"." + std::to_wstring(std::hash<std::wstring> {}(file.wstring()))).c_str()))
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

// Two keys of 4096 letters, which is the most a source takes, and what Windows adds; one of Twitch's has 30
constexpr size_t KeyFile = 16384;

bool Printable(const std::string& s)
{
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return c > 32 && c < 127; });
}
} // namespace

void Save(const fs::path& file, const Key& key, const std::string& service)
{
    std::string plain = key.access + "\n" + key.refresh + "\n" + key.login + "\n" + key.id + (key.pc.empty() ? "" : "\n" + key.pc);
    DATA_BLOB in { static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(plain.data()) }, out {};
    const BOOL ok = CryptProtectData(&in, (L"F5Low Player: " + std::wstring(service.begin(), service.end())).c_str(), nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out);
    SecureZeroMemory(plain.data(), plain.size());
    if (!ok)
        throw std::runtime_error("Windows could not keep the connection to " + service + ".");
    const fs::path fresh = file.wstring() + L".new";
    bool written = false;
    {
        std::ofstream f(fresh, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(out.pbData), out.cbData);
        f.flush();
        written = f.good();
    }
    LocalFree(out.pbData);
    if (!written || !MoveFileExW(fresh.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileW(fresh.c_str());
        throw std::runtime_error("Windows could not keep the connection to " + service + ".");
    }
}

bool Delete(const fs::path& file)
{
    bool gone = true;
    for (const fs::path& f : { file, fs::path(file.wstring() + L".new") })
    {
        std::error_code none;
        for (int tries = 0; fs::exists(f, none) && !DeleteFileW(f.c_str()) && tries < 5; ++tries)
            Sleep(20); // somebody reads it: a virus scanner
        if (fs::exists(f, none))
        {
            std::ofstream(f, std::ios::binary | std::ios::trunc); // at least nothing in it
            gone = gone && fs::file_size(f, none) == 0;
        }
    }
    return gone;
}

Key Load(const fs::path& file)
{
    std::ifstream f(file, std::ios::binary);
    std::string data(KeyFile, 0);
    f.read(data.data(), data.size());
    data.resize(static_cast<size_t>((std::max)(f.gcount(), std::streamsize(0))));
    if (data.empty())
        return {};
    DATA_BLOB in { static_cast<DWORD>(data.size()), reinterpret_cast<BYTE*>(data.data()) }, out {};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return {};
    std::string plain(reinterpret_cast<const char*>(out.pbData), out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    Key key;
    std::string* const parts[] = { &key.access, &key.refresh, &key.login, &key.id, &key.pc };
    size_t at = 0;
    for (const char c : plain)
        if (c == '\n')
            ++at;
        else if (at < 5)
            *parts[at] += c;
    SecureZeroMemory(plain.data(), plain.size());
    if (at != (key.pc.empty() ? 3 : 4) || !Printable(key.access) || !Printable(key.refresh) || CleanTitle(key.login) != key.login || !Printable(key.id) || !(key.pc.empty() || Printable(key.pc)))
        return {};
    return key;
}

struct Account::Shared
{
    enum Order { None, SignIn, List, Search, Videos };

    Source source;
    fs::path file;
    std::mutex m;
    std::condition_variable cv;
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    Order order = None;
    bool listNext = false; // the followed channels wait until the search is done
    std::string words;
    View view;
    Key key;
    int generation = 0;               // counts what the user decided: what began before does not touch the key any more
    std::vector<Key> giveBack; // to be told to the service, whatever else is asked for
    bool unsaved = false;             // the file has not got the key yet
    double checked = -1e9, asked = -1e9; // when the key was looked at, and the list
    bool news = false, stop = false, done = false, renewing = false;
    std::chrono::steady_clock::time_point left; // when it was told to end: several that end together share the wait

    // All of these under the lock

    void Give(Order next) // a new order: what runs is stopped
    {
        *cancel = true;
        cancel = std::make_shared<std::atomic<bool>>(false);
        if (next == Search || next == Videos)
            listNext = view.loading;
        else
            listNext = false;
        order = next == None && view.loading ? List : next;
        news = true;
        cv.notify_all();
    }
    void Forget() // nobody is connected any more. The file goes now, not when the worker finds the time
    {
        key = {};
        unsaved = false;
        checked = asked = -1e9;
        view = { .offered = true, .problem = Delete(file) ? "" : "Windows did not let the player delete its key (" + file.filename().string() + " in the player's data folder). Close other programs and sign out once more." };
        news = true;
    }
    void Keep()
    {
        unsaved = true;
        Save(file, key, source.name);
        unsaved = false;
    }
    std::string OddAnswer() const { return source.name + " sent an answer the player does not understand. Try again later."; }
    bool Valid(Key& own, const std::atomic<bool>& mine) const
    {
        if (!source.signIn.validate(own, mine))
            return false;
        own.login = CleanTitle(own.login);
        if (own.login.empty() && !source.signIn.nameless)
            throw std::runtime_error(OddAnswer());
        return true;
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
            Key back;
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
                else if (now == Search || now == Videos)
                    Looking(now == Videos, *mine);
                else if (source.signIn.revoke)
                    source.signIn.revoke(back, *mine);
            }
            catch (const Cancelled&)
            {
                stopped = true;
            }
            catch (const std::exception& e)
            {
                problem = CleanSentence(e.what());
            }
            catch (...)
            {
                problem = OddAnswer();
            }
            lock.lock();
            if (now == None)
            {
                if (stopped) // by an order; else the service lets the key run out by itself
                    giveBack.push_back(back);
                continue;
            }
            if (*mine)
                continue;
            news = true;
            if (now == List)
            {
                view.loading = view.recents.loading = false;
                asked = Clock::Qpc() - (problem.empty() ? 0 : 50); // after a failure again in 10 s
            }
            else if (now == Search || now == Videos)
            {
                if (std::exchange(listNext, false) && view.connected)
                    order = List;
                if (view.connected)
                {
                    Results& r = now == Videos ? view.videos : view.found;
                    r.loading = false, r.done = true;
                    r.problem = std::exchange(problem, {});
                }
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
        const Code code = source.signIn.begin(mine);
        if (!Printable(code.user) || code.user.size() > 32 || !Printable(code.page) || !code.page.starts_with("https://"))
            throw std::runtime_error(OddAnswer());
        const double until = Clock::Qpc() + code.seconds;
        std::unique_lock lock(m);
        if (mine)
            throw Cancelled();
        const int began = generation;
        view.code = code.user, view.page = code.page, view.until = until;
        news = true;
        Key fresh;
        double interval = (std::max)(code.interval, 1.0);
        for (int failures = 0; fresh.access.empty();)
        {
            Pause(lock, interval, mine);
            if (Clock::Qpc() >= until)
                throw std::runtime_error("The code ran out. Nothing was connected.");
            lock.unlock();
            Said said = Said::Waiting;
            try
            {
                said = source.signIn.ask(code, fresh, mine);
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
            if (said == Said::No)
                throw std::runtime_error(source.name + " says no, or the code was used already. Nothing was connected.");
            if (said == Said::Slower)
                interval += 5;
        }
        // A key was given out: from here on it is kept or given back
        try
        {
            for (int tries = 1;; ++tries)
            {
                lock.unlock();
                std::string why = OddAnswer();
                bool good = false;
                try
                {
                    good = Valid(fresh, mine);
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
        view = { .offered = true, .connected = true, .name = fresh.login, .loading = true, .recents = { .loading = !source.recents.empty() } };
        checked = Clock::Qpc();
        order = List;
        news = true;
    }

    bool Kept() const // no file: signed out, maybe in another player
    {
        std::error_code ec;
        return fs::exists(file, ec) || ec;
    }

    // Renews the key where it is not taken any more. False: nobody is connected any more.
    bool Check(Key& own, int began, const std::atomic<bool>& mine)
    {
        const OneAtATime one(file, source.name, mine);
        const Key kept = Load(file); // another player may have renewed it, or signed out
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
                throw std::runtime_error("The connection to " + source.name + " could not be read from this PC just now.");
            if (!unsaved)
                key = own = kept;
        }
        if (!Valid(own, mine))
        {
            {
                std::lock_guard lock(m);
                if (stop || mine)
                    throw Cancelled();
                renewing = true; // from here to the file it is not stopped: the old key is used up
            }
            Key fresh = own;
            bool good = false;
            try
            {
                const std::atomic<bool> never { false };
                good = source.signIn.renew(fresh, never);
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
                throw std::runtime_error(source.name + " ended the connection. " + source.signIn.again);
            }
            key = own = fresh;
            checked = -1e9; // until it is looked at, below or before the next use
            Keep();
            lock.unlock();
            if (!Valid(own, mine)) // the new one too, before its first use
                throw std::runtime_error(OddAnswer());
        }
        std::lock_guard lock(m);
        if (began != generation)
            throw Cancelled();
        checked = Clock::Qpc();
        view.connected = true, view.name = own.login;
        if (unsaved)
            Keep();
        return true;
    }

    // Opens a page with the key, which is looked at or renewed where it has to be.
    // False: nobody is connected any more. began: what `generation` was
    bool Asked(const std::string& page, Page& got, int& began, const std::atomic<bool>& mine)
    {
        Key own;
        bool old = false;
        {
            std::lock_guard lock(m);
            own = key, began = generation;
            old = Clock::Qpc() - checked > 55 * 60 || unsaved;
        }
        if (own.access.empty() || (old && !Check(own, began, mine)))
            return false;
        const auto open = [&] {
            try
            {
                got = Checked(source, source.open({}, page, own, mine));
                return true;
            }
            catch (const NeedsSignIn&)
            {
                return false;
            }
        };
        if (!open()) // it ran out, or was taken back, since it was looked at
            if (!Check(own, began, mine) || !open())
                throw std::runtime_error(source.name + " did not hand out the list.");
        return true;
    }

    void Looking(bool videos, const std::atomic<bool>& mine)
    {
        std::string page;
        {
            std::lock_guard lock(m);
            page = videos ? view.of.id : "s" + words;
        }
        Page got;
        int began = 0;
        if (!Asked(page, got, began, mine))
            return;
        std::lock_guard lock(m);
        if (mine || began != generation)
            throw Cancelled();
        (videos ? view.videos : view.found).page = std::move(got);
    }

    // What the account watched. A failure is said there and keeps nothing else back. False: nobody is connected any more
    bool Watched(const std::atomic<bool>& mine)
    {
        Results got { .done = true };
        int began = 0;
        {
            std::lock_guard lock(m);
            if (mine)
                throw Cancelled();
            view.recents.loading = true;
            began = generation;
        }
        try
        {
            if (!Asked(source.recents, got.page, began, mine))
                return false;
        }
        catch (const Cancelled&)
        {
            std::lock_guard lock(m);
            view.recents.loading = false;
            throw;
        }
        catch (const std::exception& e)
        {
            got.problem = CleanSentence(e.what());
        }
        std::lock_guard lock(m);
        if (mine || began != generation)
            throw Cancelled();
        if (!view.connected) // the service ended the connection
            throw std::runtime_error(got.problem);
        view.recents = std::move(got);
        news = true;
        return true;
    }

    // The account's whole watchlist, for the tab that shows all of it. A failure is said there and keeps the rest back
    bool WatchedAll(const std::atomic<bool>& mine)
    {
        Results got { .done = true };
        int began = 0;
        {
            std::lock_guard lock(m);
            if (mine)
                throw Cancelled();
            view.watchlist.loading = true;
            began = generation;
        }
        try
        {
            if (!Asked(source.watchlist, got.page, began, mine))
                return false;
        }
        catch (const Cancelled&)
        {
            std::lock_guard lock(m);
            view.watchlist.loading = false;
            throw;
        }
        catch (const std::exception& e)
        {
            got.problem = CleanSentence(e.what());
        }
        std::lock_guard lock(m);
        if (mine || began != generation)
            throw Cancelled();
        view.watchlist = std::move(got);
        news = true;
        return true;
    }

    void Following(const std::atomic<bool>& mine)
    {
        Page live;
        int began = 0;
        if (!source.recents.empty() && !Watched(mine))
            return;
        if (!source.watchlist.empty() && !WatchedAll(mine))
            return;
        if (!Asked("", live, began, mine))
            return;
        std::lock_guard lock(m);
        if (mine || began != generation)
            throw Cancelled();
        view.live = std::move(live);
        view.listed = true;
        view.problem.clear();
    }
};

Account::Account(Source source, fs::path file) : _s(std::make_shared<Shared>())
{
    _s->source = std::move(source);
    _s->file = std::move(file);
    const Readiness ready = _s->source.ready({}, {});
    _s->view.offered = ready.state != Readiness::CannotWork && _s->file.is_absolute();
    _s->view.why = CleanSentence(ready.why);
    if (_s->view.offered)
        _s->key = Load(_s->file);
    if (_s->key.login.empty() && !_s->source.signIn.nameless)
        _s->key = {};
    _s->view.connected = !_s->key.access.empty();
    _s->view.name = _s->key.login;
    _thread = std::thread([s = _s] {
        SetThreadDescription(GetCurrentThread(), L"account");
        s->Run();
    });
}

void Account::Leave()
{
    std::lock_guard lock(_s->m);
    *_s->cancel = true;
    if (!std::exchange(_s->stop, true))
        _s->left = std::chrono::steady_clock::now();
    _s->cv.notify_all();
}

Account::~Account()
{
    Leave();
    bool done = false;
    {
        std::unique_lock lock(_s->m);
        _s->cv.wait_until(lock, _s->left + std::chrono::seconds(8), [this] { return !_s->renewing; });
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
    if (!_s->view.offered || _s->view.connected)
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
    if (!_s->view.connected)
        return;
    ++_s->generation;
    if (!_s->key.access.empty())
        _s->giveBack.push_back(_s->key);
    const std::string name = _s->view.name;
    _s->Forget();
    if (!_s->view.problem.empty()) // so that Sign out is still there
        _s->view.connected = true, _s->view.name = name;
    _s->Give(Shared::None);
}

void Account::Look(bool again)
{
    std::lock_guard lock(_s->m);
    if (_s->key.access.empty() || _s->view.loading || (!again && Clock::Qpc() - _s->asked < 60))
        return;
    _s->view.loading = true;
    _s->view.recents.loading = !_s->source.recents.empty();
    _s->view.watchlist.loading = !_s->source.watchlist.empty();
    _s->view.problem.clear();
    _s->news = true;
    if (_s->view.found.loading || _s->view.videos.loading)
        _s->listNext = true;
    else
        _s->Give(Shared::List);
}

void Account::Find(const std::string& words)
{
    std::lock_guard lock(_s->m);
    if (_s->key.access.empty() || words.empty())
        return;
    _s->words = words;
    _s->view.found = { .loading = true };
    _s->view.opened = false, _s->view.of = {}, _s->view.videos = {};
    _s->Give(Shared::Search);
}

void Account::Stop()
{
    std::lock_guard lock(_s->m);
    const bool runs = _s->view.found.loading;
    _s->view.found = {};
    if (runs)
        _s->Give(Shared::None);
    _s->news = true;
}

void Account::Open(const Row& of)
{
    std::lock_guard lock(_s->m);
    if (_s->key.access.empty() || _s->view.found.loading || !of.opens)
        return;
    _s->view.opened = true, _s->view.of = of, _s->view.videos = { .loading = true };
    _s->Give(Shared::Videos);
}

void Account::Back()
{
    std::lock_guard lock(_s->m);
    const bool runs = _s->view.videos.loading;
    _s->view.opened = false, _s->view.of = {}, _s->view.videos = {};
    if (runs)
        _s->Give(Shared::None);
    _s->news = true;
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
