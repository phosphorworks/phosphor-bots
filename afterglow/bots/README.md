<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# bots

bots is a standalone package for [Afterglow](https://github.com/phosphorworks/Afterglow) that shows the bots of
`nocti`. Use it when you do not use [Agent Fleet](https://github.com/phosphorworks/afterglow-agent-fleet)'s unified
bottom bar and Fleet Deck. It draws a bottom panel with build slots, tasks, PR waits and notices, and shows each bot
pane's request line. It adds the task list, spawn steps and build slot commands to the command palette.

## Contents

| File | What it holds |
| --- | --- |
| `package.json` | The manifest: the ID `bots`, the permissions, the options and the commands |
| `init.luau` | The entry module: the events, the commands and every effect |
| `view.luau` | What the package shows, as values with no effect: the lines of the panel, the menu of a task, the commands of the palette, the checks of the options |
| `json.luau` | The JSON reader, from the standalone Agent Fleet package |
| `theme.luau` | The colors of a window from `Window.theme.roles`, from the standalone Agent Fleet package |

## Use

[The bots in Afterglow](../../docs/AFTERGLOW.md) tells how to install the package, its options, its commands and
its limits. The package reads the state of the bots from `nocti fleet panel`, `nocti fleet tasks` and
`nocti fleet spawn`, and the text of one task from `nocti tasks show`. It changes a task only through
`nocti tasks`.

`../tests/package_test.py` tests the package in an Afterglow of its own. It is outside this directory, because
`afterglow pkg add` refuses a package that holds a Python file.

## License

The package is licensed under GPL-3.0-or-later. The license texts are in `LICENSES/` of this repository.
