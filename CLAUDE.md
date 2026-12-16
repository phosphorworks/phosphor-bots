<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

<!-- BEGIN shared: tools/sync writes this block from workspace/sync/claude-header.md. Change it there. -->
# phosphor-bots

This file has two parts. The rules that every phosphor-works repository follows come first, from the conventions of
the workspace repository, imported below. The sections after them belong to this repository only: what it is, its
layout, how to build and test it, and its own rules, code, skills and agents, and links to the other repositories.
A section here does not repeat a convention. When a section and the conventions disagree, change one of them so
that they agree.

The Claude Code tooling comes from the plugins that `.claude/settings.json` enables and `workspace/tools/setup`
installs. The `phosphor-works` plugin has the command guard, the shared skills (`phosphor-works:build`, `debug`,
`code-audit`, `record-lesson`, `new-repo`), the shared reviewers, and the lesson index, which adds the lessons that
fit each prompt.

@../workspace/claude/conventions.md
<!-- END shared -->

## Overview

The bots of phosphor-works, in C++20 with no Qt. Wisp is the project's Discord bot, and Glim files help
forum posts as GitHub issues. Both run as FreeBSD packages in jails, and both build and test on Linux too. Nocti
puts a Claude Code or Antigravity session on Discord as a bot. It runs on the owner's machine as an MCP server on
stdio, and one program runs more bots (`--bot ID`), each with its own persona. The `bots` package, in Luau, shows
the bots of Nocti in Agent Fleet of Afterglow.

## Layout

| Folder | What it is |
| --- | --- |
| `common/` | `bots_common`, namespace `Bots`: HTTP through libcurl (plain HTTP only to this computer), the guard of a test run (`TestGuard`, with the sandbox of the test binaries in `tests/TestSandbox.cpp` and `tests/sandbox.sh`), Discord's REST API and gateway, GitHub's REST API with ETags and as a GitHub App, Cloudflare Access JWTs, a small HTTP server, logging, the brand colors (`Brand.h`). Also what more bots need: settings from the environment (`Settings`), the state file (`JsonFile`), the service bot's thread (`EventLoop`) and `main()` (`serviceMain()` in `Service.h`), repository names and aliases (`RepoNames`), the clock (`Time`), `idOf()` and the user agents (`Discord.h`) |
| `wisp/` | `wisp`, namespace `Wisp`: links the issues and pull requests a message names, keeps a card for each open pull request and issue, and posts pushes to a default branch and releases |
| `glim/` | `glim`: files a help forum post as a GitHub issue when someone mentions it, adds what is new on the next mention, says in the post when the issue closes, and serves the staff API |
| `nocti/` | `nocti`: a Claude Code or Antigravity session on Discord as a bot, an MCP server on stdio with MCP Tasks. `Persona` holds a bot's voice and fixed lines, `Config` its settings and folders, and `Bot` the gateway, the tools and the drafts. `Tasks` is the shared task list in SQLite, and `TaskTools` has its MCP tools. `Cli` has the command modes with no bot (`nocti tasks`, `status`, `fleet`, `check`, `ask-hook`, `usage`, `cooldown`). `DirCheck` checks the directory of a task. `Usage` holds the usage file and the cooldown end. `AskRules` holds the rule table of the ask hook. `Status` gathers the facts of `nocti status`. `Needs` lists what waits for the owner as data for a view. `Rows` makes the rows of `nocti fleet` from both, for Agent Fleet of Afterglow and for the `bots` package. `Fleet` makes the calls to Agent Fleet of Afterglow and sets the header fields of the bot's pane. `Route` holds the steps of the route, the choice of a bot and the client of the local model, and `Tavi` is the router bot (`--daemon`). `SlotWatch` is the router's watcher of the build slots. `Verifier` runs the opt-in check of a task's goals: Claude Code in print mode on another account, with three built-in tools that only read files. `nocti` collects the history and the pull requests for it before the run, with fixed `git` and `gh` command lines. `tests/data/route_val.json` holds the synthetic messages of the route with their recorded answers |
| `afterglow/` | `bots/` is the `bots` package for Afterglow, in Luau: the bottom panel, the request line of a pane, the task list, the palette commands and the spawn steps. `init.luau` has the events, the commands and the effects, and `view.luau` what the package shows, as values. `tests/package_test.py` tests the package in an Afterglow of its own |
| `dist/` | `nocti.env.sample`, `tavi.env.sample` and `tavi.service` (a router bot), `nocti-statusline.sh`, `nocti-agy-stop.sh`, `afterglow.config.sample.json` (the options of Agent Fleet and of the `bots` package), and the example personas `nocti.persona.md`, `phee.persona.md`, `aster.persona.md`, `tavi.persona.md` and `cande.persona.md` |
| `dist/freebsd/` | `build.sh`; `bot.rc.in` and `bot.post-install.in`, which `build.sh` fills in for each bot; and for each bot its package description and env sample |
| `docs/` | `WISP.md`, `GLIM.md` and `NOCTI.md`: behavior, settings tables, install and security. `AFTERGLOW.md`: the rows of `nocti fleet`, the `bots` package and the configuration of Afterglow |

Each bot is a static `<bot>_core` library, the executable (installed to `libexec/`, Nocti's to `bin/` because Claude
Code starts it) and a `<bot>_tests` GoogleTest binary in the sandbox of the tests (`bots_test_sandbox()`). A new bot
is one more folder of this shape, added in the root `CMakeLists.txt`, with `bots_version_header(<Namespace>)` for its
`Version.h`. A new service bot also gets one `bot` line in `dist/freebsd/build.sh`, a `.desc` and an `.env.sample`.

Code that more than one bot needs goes in `common/`. A bot keeps only what is its own: its job, its settings keys
and their rules, and its state's form. Before writing a helper in a bot, look in `common/` for it.

## Build and test

```sh
cmake --workflow --preset dev            # configure into build/, build, test
ctest --test-dir build -R <name>         # one test
```

- Needs a C++20 compiler, CMake 3.25, Ninja, libcurl 7.86 or later with WebSocket support, OpenSSL 3, SQLite 3.24 or
  later and GoogleTest.
- nlohmann/json comes from the system. If the system has none, `cmake/BotsDependencies.cmake` downloads the archive
  it pins (version, URL and SHA-256, changed together).
- The root `CMakeLists.txt` sets `-Wall -Wextra -Wpedantic -Wshadow -Wconversion`. A change builds with no warnings
  under GCC and under Clang.
- `sh dist/freebsd/build.sh [OUT]` makes `wisp-<VERSION>.pkg` and `glim-<VERSION>.pkg` and runs the tests first. It
  runs only on FreeBSD. The version comes from `project()` in the root `CMakeLists.txt`.
- `ctest` runs `BotsPackage`, the test of the `bots` package in an Afterglow of its own, in a nested KWin on a
  private session bus. It skips unless the environment names `BOTS_TEST_AFTERGLOW` (an `afterglow` binary) and
  `BOTS_TEST_AFTERGLOW_HARNESS` (the directory `afterglow/tests` of an Afterglow checkout). CI skips it. Run it
  before a pull request that changes `afterglow/` or `nocti/src/Rows.cpp`.

CI is the shared C++ CI of the workspace repository (`cpp-ci.yml`): the `dev` preset on Arch with GCC, with a warning
failing the build, the tests, a staged install and a clang-format lint over every tracked file. There is no flake, so
the Nix jobs are off. The `freebsd` job of `ci.yml` runs `dist/freebsd/build.sh` in a FreeBSD 15.1 VM: the build with
clang and libc++, the tests and the packages. CI does not build with Clang on Linux: check that locally.

## Rules

- **A test and a manual run never reach the user's programs.** The owner's bots, Afterglow and AI accounts run on the
  machine where you build. Every test binary links `common/tests/TestSandbox.cpp` (`bots_test_sandbox()` in the root
  `CMakeLists.txt`). It sets `BOTS_TEST=1`, a `HOME`, XDG folders and a `TMPDIR` of its own, an `AFTERGLOW_SOCKET`, a
  `WAYLAND_DISPLAY` and a session bus address where nothing listens, and stub programs first on `PATH` for `aglow`,
  `afterglow`, `agy`, `claude`, `gh`, `git`, `ollama`, `systemctl` and `systemd-run`. Under that marker, the real
  command runner, the real HTTP transport and the gateway connection stop the process and name the call
  (`common/src/TestGuard.h`). They also stop it when `HOME`, `XDG_STATE_HOME`, `XDG_CONFIG_HOME`, `XDG_RUNTIME_DIR`,
  `AFTERGLOW_SOCKET` or `WAYLAND_DISPLAY` is not set, when one of the last three is outside the sandbox, or when the
  stubs are not first on `PATH`. A test gives its own runner and transport. A new test binary calls
  `bots_test_sandbox()`. Run every built bot by hand through `common/tests/sandbox.sh COMMAND...`, which sets the
  same. It does not change a path that the command line names (`--env`, `--db`, `--state`). Only the measurement of
  the route model needs the real Ollama: run it with `BOTS_SANDBOX_OLLAMA=1 common/tests/sandbox.sh build/nocti/nocti
  route eval FILE`, with `FILE` outside the repository for real messages.
- `afterglow/tests/package_test.py` is no test binary, so it has a sandbox of its own. It runs on the private
  session bus and in the private environment of Afterglow's `nested_desktop.py`, and stops when its home, its
  runtime directory or its display is not private. It takes the variables of the bots out of its environment, and
  puts its stubs first on `PATH`. `nocti_package_fixture` only writes the task list that the test names, and starts
  no program, so it links no sandbox.
- The owner's real messages are private. Never commit them, or a text made from them, as a fixture, an example or
  a number for one message. Commit synthetic messages only, and give only counts for the real ones.
- A setting is an environment key with a default, read in the bot's `Config.cpp`. A `WISP_`, `GLIM_` or `NOCTI_` key
  that the bot does not know stops it, and the log names the key. A new key goes in `KnownKeys`, the settings table of
  its `docs/` page and the `dist/freebsd/<bot>.env.sample` (Nocti's is `dist/nocti.env.sample`). The service reads
  the env file as shell, so a list separates its items with commas and no spaces.
- A message's look follows the Phosphor brand. The colors are in `common/src/Brand.h`, from `palette/phosphor.toml`
  of phosphorworks/branding.
- `docs/*.md`, the package descriptions and `dist/*.persona.md` are user-facing text.
- Nocti names itself with `m_config.name`, its command with `m_config.command` and its files with `m_config.bot`,
  never with a literal "Nocti". Its fixed lines come from the `Persona`.
- A test of Nocti starts no program of the user (`aglow`, `afterglow`, the tools of the workspace) and reaches no
  file of the user. Code that starts a command takes a `CommandRunner`, and a test gives its own. The verifier takes a
  `ProcessRunner`. No test starts a real `claude`, `git` or `gh`. A test gives its own runner, or it writes a
  fake program into the stub folder of the test run. A test opens its task list in a temporary folder.
- Only `Tasks.cpp` reads and writes the task list. Every change there is one transaction. A change of a task's
  state, bot or route writes its line of the event log in that transaction.
- A change of the task list says what the row must be, so that a repeated call changes nothing.
- The `bots` package changes a task only through `nocti tasks`. It reads the state of the bots through `nocti`
  (`nocti fleet`, and `nocti tasks show` for the text of one task). It returns a `focus` effect only for the action
  that the owner chose for it ("Open pane").
- A row for Agent Fleet stays inside the limits of Agent Fleet (32 rows, 64 KiB, each text cut and with no control
  character): make it through `rowsJson()`. A new kind of row of the "Needs you" tab is one more source in
  `needsSources()` of `Rows.cpp`.
- A row, a header field and the JSON of `nocti fleet` hold no report, no answer, no goal and no secret. Of a task
  they hold the request, the reason, the progress line, and the open questions with their answers to choose from.
- The directory `afterglow/bots/` holds only what `afterglow pkg add` installs: Luau, JSON and Markdown. A test of
  the package goes in `afterglow/tests/`.

### License

REUSE-style: the license texts are in `LICENSES/` (`GPL-3.0-or-later`, `CC0-1.0`). Code and documents are
`GPL-3.0-or-later`. `.gitignore` is `CC0-1.0`. `REUSE.toml` licenses the files that carry no header
(`.claude/settings.json`, `CMakePresets.json`, the package descriptions and post-install scripts, the JSON test
data, the manifest of the `bots` package and the sample of the Afterglow configuration). nlohmann/json is MIT.

## Code

- FreeBSD 15 builds with clang 19 and libc++ 19, which has no float `std::from_chars`. Use `std::strtod` for a
  floating-point parse (the program sets no locale). Integer `std::from_chars` is fine.

## Other repositories

- website: the issues pages on issues.phosphor-works.org are built by the website (`src/pages/issues/`). Glim
  writes the data they show into `GLIM_FILES_DIR/api/` (`posts.json` and `p/<post>.json`). A change to that JSON is a
  change set with the website's `src/scripts/issues.ts`.
- branding: the palette in `Brand.h` is a copy. Change it when the branding palette changes.
