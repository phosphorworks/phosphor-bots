<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# phosphor-bots

phosphor-bots holds the bots of [phosphor-works](https://github.com/phosphorworks). They are FreeBSD packages for
jails.

## Features

| Program | What it does |
| --- | --- |
| [Wisp](docs/WISP.md) (`wisp/`) | The Discord bot. It links the issues and pull requests that a message names. It keeps a card for each open pull request and issue. It posts each push to a default branch and each release. |
| [Glim](docs/GLIM.md) (`glim/`) | It files a post of the help forum as a GitHub issue when someone mentions it. It adds the new messages on the next mention. It tells the post when the issue closes. |
| [Nocti](docs/NOCTI.md) (`nocti/`) | A Claude Code or Antigravity session on Discord as a bot of its own, on the owner's machine. It reads and waits through MCP tools and MCP Tasks. It posts only through drafts that the owner approves. It wakes a Claude Code session as a channel or an Antigravity session through `discord_next`. One program runs more bots, each with its own name and persona. The bots share one task list, and `nocti tasks` and `nocti status` show it from a shell. A bot also asks the owner a question there. A task can opt in to a verifier, which checks its goals on another AI account. `nocti fleet` and the `bots` package (`afterglow/bots/`) show the bots in [Agent Fleet of Afterglow](docs/AFTERGLOW.md). A router bot (`--daemon`) reads the owner's messages and needs no AI session. A local model in Ollama helps it give each new request to a bot. |

`common/` is the library that the bots share. It gives HTTP through libcurl, the REST API and gateway of Discord, the
REST API of GitHub with ETags and as a GitHub App, an HTTP server for one proxy, and an MCP server on stdio. It is C++23
and uses no Qt.

## Install

On the FreeBSD release of the jails, install the build tools and make the packages:

```sh
pkg install cmake-core ninja pkgconf curl googletest nlohmann-json sqlite3
sh dist/freebsd/build.sh             # packages/wisp-<VERSION>.pkg, packages/glim-<VERSION>.pkg
```

Then do the steps in [Wisp](docs/WISP.md#install) and [Glim](docs/GLIM.md#install).

## Build

Install these packages:

- A C++23 compiler
- CMake 3.25
- Ninja
- libcurl 7.86 or later, with WebSocket support
- OpenSSL 3
- SQLite 3.24 or later
- GoogleTest

The build uses the nlohmann/json of the system. If the system has none, the build downloads the archive that
`cmake/BotsDependencies.cmake` pins.

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build
```

## Documentation

The [documentation index](docs/README.md) lists the pages about each bot.

## Contributing

[CONTRIBUTING.md](CONTRIBUTING.md) tells how to propose a change, which licenses apply, and how to sign off your
commits. `CLAUDE.md` gives the layout and the rules of this repository. To set up the shared Git hooks, run
`lefthook install`.

## License

phosphor-bots is licensed under GPL-3.0-or-later. nlohmann/json is licensed under MIT. The license texts of this
repository are in `LICENSES/`.
