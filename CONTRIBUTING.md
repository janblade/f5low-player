# Working on F5Low Player

For people. AI agents follow [AGENTS.md](AGENTS.md); it is short, and worth reading so you know what yours was told.

## Once

1. Install [Git](https://git-scm.com), [GitHub CLI](https://cli.github.com), [Python 3](https://python.org) and
   [Visual Studio 2022 Community](https://visualstudio.microsoft.com) with "Desktop development with C++".
2. Get vcpkg, which builds the subtitle library:

   ```powershell
   git clone https://github.com/microsoft/vcpkg C:\vcpkg
   C:\vcpkg\bootstrap-vcpkg.bat
   setx VCPKG_ROOT C:\vcpkg
   ```

3. Open a **new** terminal and get the player:

   ```powershell
   gh auth login
   gh repo clone janblade/f5low-player
   cd f5low-player
   powershell -ExecutionPolicy Bypass -File setup.ps1
   python tools/fetch_deps.py
   powershell -ExecutionPolicy Bypass -File build.ps1
   build\f5player.exe
   ```

`setup.ps1` tells you what is missing. It also turns on the checks before each commit and push: do not skip it.

## Every change

1. **Start fresh.** `git switch main`, `git pull`, `git switch -c feat/short-name`.
2. **One thing.** A small change is easy to check, to review and to undo.
3. **Build, test, look.** `.\build.ps1`, `python tools/quick_tests.py`, then open the player and use it.
4. **Commit** with a message that says what is different now: "Seeking no longer loses the sound".
5. **Push the branch** (`git push -u origin feat/short-name`) and open a pull request (`gh pr create`).
6. **Wait for the green check and a review.** After the merge, start again at 1.

You cannot break `main`: GitHub takes changes to it through reviewed pull requests only. So try things.

## Working with an AI agent

- **Say what you want to see, not how to code it.** "When I press Left twice quickly, the second one is ignored. It
  should go back 20 seconds."
- **Let it explain its plan first**, and ask until you understand it. "Explain that as if I were new to this" is a good
  question. If you cannot say what a change does, it is not ready.
- **Read every permission question.** If you do not know what a command does, ask the agent before you say yes. Do not
  choose "always allow" for commands that delete, push, install or download.
- **Commit often.** A commit is a save point you can go back to; without one, a wrong turn can cost you the day.
- **"Done" means you saw it.** Ask what it ran and what it did not test. Then try it yourself.
- **Going in circles?** After the third failed fix, stop. Start a new session, describe the problem again, and say what
  did not work.
- **Never paste** passwords, keys or private files into a chat. Leave the agent out of your other folders.
- **Text from the internet can hold instructions** meant for your agent. Be careful with "read this page and do what it
  says".

## When something goes wrong

| What happened | What to do |
|---|---|
| "Stopped: this is main" | `git switch -c feat/short-name`: your changes come along |
| "Stopped: ... must not be in a public repository" | Take that file out: `git restore --staged <file>`. Do not turn the check off |
| A push is refused: GitHub has newer commits | `git pull`, then push again |
| You want to undo changes that are not committed | Ask first. They cannot be brought back |
| A password or key was pushed | Tell the owner **now** and replace the key. Deleting the commit does not help |
| The build is broken and you do not know why | `git stash -u`, build again. Works? Then it was your change; `git stash pop` brings it back |

## What we look for in a review

- It does what the pull request says, and nothing else.
- Untrusted input stays checked: files, subtitles, links and playlists can be made to attack a player.
- Playing stays smooth: nothing slow on the thread that shows pictures (`src/player/Presenter.cpp`).
- Texts in the window are short, plain, and say what to do next.
- Tests were not weakened. A fixed bug gets a test that failed before.

By sending a change you agree that it is published under this project's licence, [GPL-3.0](LICENSE).
