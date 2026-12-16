<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# The bots in Afterglow

This page tells the owner of the bots how to show them in [Afterglow](https://github.com/phosphorworks/Afterglow).
It gives the rows that `nocti fleet` prints for Agent Fleet, the `bots` package, and the configuration of both.

## What shows where

Agent Fleet is the package of Afterglow that manages coding agents. It names no bot. It shows the rows of commands
that its options name, and `nocti` is such a command. The `bots` package of this repository draws the other parts.

| Place in the window | What it shows | Where it comes from |
| --- | --- | --- |
| The Bots section of the sidebar | A card for the router, a card for each bot, and the count of the tasks | `nocti fleet bots`, through the `sections` option of Agent Fleet |
| The top bar | The held build slots with the count of the waiters, and the age of the oldest session of a bot | `nocti fleet topbar`, through `topbar_items` |
| The "Needs you" tab | The questions of the bots and the calls that an ask rule stopped. The tasks that wait for you and the open tasks that no bot can take. The held build slots, the results of `pr-wait` and the notices | `nocti fleet needs`, through `needs_command` |
| The header of a bot's pane | The account, what decided the route, and the task | The user variables that the bot sets (see [Header fields of a pane](#header-fields-of-a-pane)) |
| The bottom panel | The tabs Slots, Board, PR waits and Notices | The `bots` package |
| The top of a bot's pane | The request line of its task | The `bots` package |
| The command palette | The task list, the spawn steps, the build slots and the settings of the task list | The `bots` package |

Agent Fleet pulls the rows. It runs each command again after its `refresh_seconds`. After each write to the task
list, `nocti` runs `aglow run agent-fleet refresh`, so the rows change at once (see
[The task list](NOCTI.md#the-task-list)).

## Rows of `nocti fleet`

`nocti fleet` prints the state of the bots as JSON on one line. It reads no env file and needs no bot, as
`nocti tasks` does. `--db FILE` names another task list, and `--root DIR` names the folder that holds the
repositories. Without `--root`, the folder is the `work-root` setting of the list.

| Command | What it prints | Tools that it starts |
| --- | --- | --- |
| `nocti fleet bots` | The rows of the Bots section | `run-slot --status --json` |
| `nocti fleet topbar` | The rows of the top bar item | `run-slot --status --json`, `afterglow mux ls --json` |
| `nocti fleet needs` | The rows of the "Needs you" tab | `pr-wait --status --json` |
| `nocti fleet panel` | The tabs of the bottom panel, the request lines, the slots and the settings, for the `bots` package | `run-slot --status --json`, `pr-wait --status --json` |
| `nocti fleet tasks [--all\|--active\|--today\|--id T-N]` | The task list with one title for each task, and the bots, for the `bots` package. `--id` gives one task | None |
| `nocti fleet spawn` | The bots with their usage and their lock, the open tasks and the worktrees, for the `bots` package | None |

The first three commands print rows in the format of Agent Fleet
([Rows of a command](https://github.com/phosphorworks/Afterglow/blob/main/docs/AGENT-FLEET.md#rows-of-a-command)):

```json
{"rows": [
  {"title": "nocti · claude-1", "state": "working", "meter": 62,
   "lines": ["T-41 working · small · check the OBS rebuild of 3.6.2",
             "worker · claude · in obs-check/packaging",
             "5h 62% (4m old) · 7d 40% (2h 0m old)",
             "holds slot 1 for 12m · report sent · reads the build log"],
   "pane_var": {"name": "agent_x_account", "value": "claude-1"}}
]}
```

| Row | Title | Lines | Link to a pane |
| --- | --- | --- | --- |
| The router (a bot with the agent `router`) | `ID · router` | The model and its median time for a message. The counts of hand-offs, open tasks and messages. The time since its start. The data is in `router.json` of the router | None |
| A bot | `ID · ACCOUNT` | The task with its state, size and request. The roles, the agent with its models, and the directory. The two usage windows with their age, and the cooldown. Then the notes: `holds slot N for TIME`, `waits for a build slot TIME`, `waits for you`, `report sent`, the last verifier run (`3/3 goals met` or `check failed`), and the progress line of the bot | The pane whose `agent_x_account` is the account |
| The tasks | `tasks · N open · M done today` | The open tasks, 4 at most | None |
| A top bar row | `slots N/2 held · M waits`, then `bots up TIME` | None | None |
| A question of a bot (`task_ask`) | `T-N · BOT asks` | The question. With no answer to choose from, or with more than 4, also the command of another answer | The pane whose `agent_x_task` is the task. Each of the first 4 answers is an action that runs `nocti tasks answer T-N --question N -- ANSWER` |
| A call that an ask rule stopped | `T-N · BOT asks before a call` | The reason of the rule. The row never has the command | The pane whose `agent_x_task` is the task |
| A build slot that one run holds over 15 minutes | The text of the notice of the slot watcher | `build slot`, and the bot | The pane whose `agent_x_task` is the task of the bot |
| A task after 3 verifier runs in a row with a goal not met | `T-N waits for you` | The request. Then the count of the runs, and each goal that is not met with the note of the verifier | The pane whose `agent_x_task` is the task |
| A verifier run with every goal met, or a check that failed | `T-N: 3/3 goals met · BOT did the work`, or `T-N: check failed: REASON` | The request. Then `verifier`, the bot whose account ran it, and the time | The pane whose `agent_x_task` is the task |
| A task that waits for you for another cause | `T-N waits for you` | The request and the reason | The pane whose `agent_x_task` is the task |
| An open task that no bot can take | `T-N stays open: REASON` | The request | None |
| A pull request of `pr-wait` with a result | `REPO#N: checks passed 7/7`, or `REPO#N: RESULT` for a result such as `failed` or `conflict` | The count of the checks | None. The action **Show PR** opens the pull request with `xdg-open` |
| A notice that belongs to no task | The text of the notice | The kind, the bot and the time | None |

- The meter of a bot is the higher of its two usage windows. A window with no reading, or with an old reading,
  shows `unknown`. A bot with no known window has no meter.
- A bot finds its slot by the holder name of `run-slot`. Set `RUN_SLOT_HOLDER` to the ID of the bot in the
  environment of its sessions.
- `bots up TIME` is the age of the oldest mux session that is an agent session, or whose name starts with the ID
  of a bot. The mux daemon does not tell when it started.
- A cooldown notice is not in the "Needs you" tab, because a cooldown ends by itself. A notice that nothing
  closes leaves the tab after 24 hours. A notice that `nocti` closes itself, such as the notice of a model that
  gives no answer, stays until `nocti` closes it. All of them show in the Notices tab of the bottom panel.
- The questions, the stopped calls and the held slots are the items of `nocti tasks needs`
  ([What waits for the owner](NOCTI.md#what-waits-for-the-owner)). An action of a question names the full path of
  the `nocti` that printed the row.
- A card links its pane by the account. Give each bot another `NOCTI_ACCOUNT`, of 64 bytes at most. Two bots with
  one account link the same pane, and a bot with no account or a longer account links none.
- The rows hold the request of a task, its reason, its progress line and the oldest question that has no answer.
  They never hold a report, an answer, a goal or a note of the verifier.
- A text of a row has no control character, and it is cut to the limit of Agent Fleet for its field.

To add a kind of row to the "Needs you" tab, write a `RowSource` in `nocti/src/Rows.cpp` and add it to
`needsSources()`. That list is the one place. A new kind of item of `nocti tasks needs` becomes a row in
`ownerItems()` there.

## Header fields of a pane

A bot in a pane of Afterglow (`AFTERGLOW_PANE_ID` is set) sets three user variables of its pane, with
`afterglow ctl set-user-var`. Agent Fleet shows each `agent_x_` variable in the header of the pane.

| Variable | Value | When the bot sets it |
| --- | --- | --- |
| `agent_x_account` | `NOCTI_ACCOUNT` | At the start of the session, at each claim and at the end of each task |
| `agent_x_route` | The size and what decided the route, such as `small by model`, or `direct` | The same |
| `agent_x_task` | The ID of the task, such as `T-41` | The same |

The route and the task are those of the task that the bot has at that time. A bot with no task has neither field.
A bot with two tasks shows the older one. A value has 64 bytes at most, and a longer value is cut and ends in `…`.
A bot outside a pane sets nothing.

When you cancel a task with `nocti tasks cancel`, the pane keeps the fields until the bot next sets them. It sets
them at its next claim, at the end of another task, and at the start of its next session.

## Install the package

The package is the directory `afterglow/bots/` of this repository. The ID of the package is `bots`.

1. Make an archive of the directory:

       tar -C ~/Projects/phosphor-works/phosphor-bots/afterglow -czf "$XDG_RUNTIME_DIR/bots.tar.gz" bots

2. Install the archive:

       afterglow pkg add "file://$XDG_RUNTIME_DIR/bots.tar.gz"

3. Read the permissions that the command shows.
4. Approve them.
5. Add the options of the next section to the configuration of Afterglow.
6. Run `afterglow ctl scripts`.

Result: the list shows `bots` with the status `active`, and the bottom panel shows in each window.

To work on the package, link the directory into the scripts directory in place of steps 1 to 4. Afterglow then
loads each change of a file, and asks for no approval:

    ln -s ~/Projects/phosphor-works/phosphor-bots/afterglow/bots ~/.config/phosphor-works/afterglow/scripts/bots

| Permission | Why the package needs it |
| --- | --- |
| `process` | It runs `nocti`, `run-slot`, `change`, `aglow` and `afterglow ctl`. It starts a bot in a tab or a split. It shows a task in a pager over the pane |
| `terminal.read` | It reads the `agent_x_task` variable of each pane to find the pane of a task |
| `open_url` | It opens a pull request in your browser |

## Configure Afterglow

A package cannot write the options of another package. So the options of Agent Fleet and of the `bots` package are
in the configuration of Afterglow, `~/.config/phosphor-works/afterglow/config.json`.
`dist/afterglow.config.sample.json` is a sample with three bots. Merge its `Scripts.config` entries into your file,
and change each path.

| Entry of the sample | What it does |
| --- | --- |
| `agent-fleet.sections`, `topbar_items`, `needs_command` | The three commands of `nocti fleet`, each as a list of arguments with the full path of `nocti` and `--root` with the folder that holds the repositories |
| `agent-fleet.agents` | One preset for each bot, for the Spawn dialog of Agent Fleet. `env` sets `RUN_SLOT_HOLDER` to the ID of the bot, and `CLAUDE_CONFIG_DIR` for a Claude bot. `check` is `nocti check . AGENT`. `open` is the default place |
| `bots.nocti`, `bots.work_root` | The full path of `nocti`, and the folder that holds the repositories |
| `bots.bots` | For each bot, the command and the environment that the spawn steps of the package start. Keep them the same as the preset of the bot |

The check of a preset runs in the directory of the new session. For a new worktree of Agent Fleet, it runs in the
directory of the pane, before Agent Fleet makes the worktree. Such a worktree is no worktree of a change set, so a
bot cannot claim a task there. For a new change set, use the spawn steps of the package
([Spawn a bot](#spawn-a-bot)).

A first prompt of a Claude bot is one more argument after the command (`prompt_flag` is `""`). The options
`--mcp-config` and `--dangerously-load-development-channels` of `claude` each take a list, and would take the prompt
as one more entry. So the command of the sample ends with `--strict-mcp-config`, which takes no value.

The options of the `bots` package (`Scripts.config.bots`):

| Option | Default | Range | What it does |
| --- | --- | --- | --- |
| `nocti` | `"nocti"` | A program name or a path | The `nocti` that the package runs |
| `tasks_db` | `""` | An absolute path | Another task list (`--db`). Empty means the list of `nocti` |
| `work_root` | `""` | An absolute path | The folder that holds the repositories (`--root`). Empty means the `work-root` setting of the list |
| `refresh_seconds` | `15` | 5 to 300 | The seconds between two reads of `nocti fleet panel`. A fraction is cut off, and a number out of the range goes into it |
| `panel` | `true` | | Shows the bottom panel. Only `false` hides it |
| `panel_tab` | `"slots"` | `"slots"`, `"board"`, `"pr_waits"`, `"notices"` | The first tab of the bottom panel. Another value means `"slots"`. A change of the option shows the new tab |
| `request_lines` | `true` | | Shows the request line at the top of the pane of a task. Only `false` hides it |
| `forge` | `"https://github.com/phosphorworks"` | An `https` address with one path part and no `/` at its end | Where a pull request `REPO#N` of a task opens. With another value, the menu of a task has no row for a pull request, and `task T-N pr` names the option in its error |
| `bots` | `{}` | A map of bot IDs to entries | What the spawn steps start for each bot |

A value of the wrong type takes the default. An empty `nocti` or `forge` also takes the default.

An entry of `bots` has these fields:

| Field | Value |
| --- | --- |
| `argv` | Required. The command of the session, as a list of 1 to 32 arguments, each of 1 to 4,096 bytes |
| `env` | A map of at most 16 variable names to texts. A name has at most 64 letters, digits and `_`, with no digit first. A text has at most 4,096 bytes |
| `prompt_flag` | The option before a first prompt, or `""` for a prompt as one more argument. Without the field, the session gets no first prompt |
| `open` | `"tab"` (the default) or `"split"` |

- The key of an entry is the ID of the bot: 1 to 32 lowercase letters, digits and `-`, with no `-` first.
- The package does not read the other fields of a preset of Agent Fleet (`id`, `title`, `cwd`, `check`). It runs
  its own check, and the directory comes from the spawn steps.
- An entry that breaks a rule starts nothing, and the error of the spawn names the field. `"open": "detached"`
  breaks a rule too. For a detached session, use the Spawn dialog of Agent Fleet.
- A bot with no entry, or with an entry that breaks a rule, has `no preset` in its row of the spawn steps.

Do not put a secret in `env`. The values are in the configuration file, and they show in the command of a session.

## The bottom panel

The panel is a dock of 8 rows at the bottom of each window: 1 row of tabs, 1 header row and 6 data rows.

| Tab | Rows |
| --- | --- |
| Slots | Each build slot with its holder, its time, its state (`runs`, `idle 6m`, `exclusive`) and its command. Then each run that waits for a slot |
| Board | Each active task with its state, its bot and its request. Under it, the reason why it stays open, the question that waits for an answer, `report sent`, and the last verifier run |
| PR waits | Each pull request of a run of `pr-wait`, with its result, its checks and `merges when green` |
| Notices | The open notices of the task list |

| Action | What it does |
| --- | --- |
| A left click on a tab | Shows that tab |
| The mouse wheel | Moves through the rows of a tab with more than 6 rows |
| A click on a row of a task | Opens the menu of the task |
| A click on a row of a slot | Opens a menu with **Free slot N**. The row is gray for a free slot and for an exclusive run |
| A click on a row of a pull request | Opens a menu with **Open the pull request** |
| A left click on `↻` | Reads the state again |
| A left click on `×` | Hides the panel. `aglow run bots panel show` shows it again |

## The request line

A pane whose `agent_x_task` variable names a task that a bot has gets one row at its top. The row shows the task,
who gave it to whom, what decided the route, and the request, such as
`T-41 tavi → nocti · small request · by model 0.93 │ check the OBS rebuild of 3.6.2`. A click on the row opens the
menu of the task. The row goes when the task ends.

## The task list

| Command | Palette title | What it does |
| --- | --- | --- |
| `aglow run bots tasks` | Active tasks… | Opens a dialog with one row for each active task, then the menu of the chosen task |
| `aglow run bots tasks-all` | All tasks… | The same for all tasks |
| `aglow run bots tasks-today` | Tasks done today… | The same for the tasks that ended today |
| `aglow run bots task T-N` | | Opens the menu of one task |
| `aglow run bots task T-N ACTION` | | Runs one action with no dialog |

With the argument `print`, each of the three list commands prints the rows and opens no dialog.

| Row of the menu | Action | What it does |
| --- | --- | --- |
| Open pane | `pane` | Focuses the pane whose `agent_x_task` is the task |
| Messages | `messages` | Shows `nocti tasks show T-N` in a pager over the pane. From a shell, it prints the text |
| Answer the question… | `answer TEXT...` | Asks for the answer to the oldest question of the task that has none, then runs `nocti tasks answer T-N --question N -- TEXT`. An empty answer runs nothing. `nocti` says what the answer did, such as `T-N: answered`, or why it changed nothing. From the menu, a notice shows that text. From a shell, the command prints it. The row is gray for a task with no such question |
| Route, then Big or Small | `big`, `small` | Runs `nocti tasks route T-N big` or `small` |
| Give to bot, then a bot | `give BOT` | Runs `nocti tasks give T-N BOT` |
| Open the pull request REPO#N | `pr [N]` | Opens the pull request in your browser |
| Open the directory in a tab | `directory` | Opens a tab in the directory of the task |
| Cancel the task | `cancel` | Runs `nocti tasks cancel T-N`. The menu asks first |

The package changes a task only through `nocti tasks`. After each action it runs `aglow run agent-fleet refresh`
and reads its own state again. It moves the focus only for **Open pane**. A new task, notice or request never
takes the focus.

## Commands of the palette

The package sets these commands while it runs, 24 at most. Each one is also a command of `aglow run bots`.

| Command | Palette title | What it does |
| --- | --- | --- |
| `slot-holders` | Show who holds the build slots (2/2 held) | Shows the Slots tab. From a shell, it prints the tab |
| `free-slot-N`, for each held slot that is not exclusive | Free slot 1 (nocti) | Reads the slots again. When the slot still has the holder of the title, it asks, then runs `tools/run-slot --free N`. With another holder, or when it cannot read the slots, it stops nothing and says so. `aglow run bots free-slot-N yes` does not ask |
| `set-KEY`, for each setting of the task list that is `on` or `off` | Ask me before a build slot is held over 15 minutes: on (turn off) | Runs `nocti tasks set KEY off`, or `on`. The title says the state now |

The manifest adds `panel`, `refresh` and `spawn`:

| Command | What it does |
| --- | --- |
| `aglow run bots panel [toggle\|show\|hide]` | Shows or hides the bottom panel. The palette title is "Toggle the bottom panel of the bots" |
| `aglow run bots panel tab TAB` | Shows the tab `slots`, `board`, `pr_waits` or `notices` |
| `aglow run bots panel print [TAB]` | Prints the rows of a tab |
| `aglow run bots refresh` | Reads the state again, and tells Agent Fleet to read its sections again |

## Spawn a bot

`aglow run bots spawn`, or **Spawn a bot…** in the palette, starts a session of a bot in these steps:

1. Choose the bot. Each row shows the agent, the account, the two usage windows with their age, a cooldown, and
   `lock held: a session runs` or `free`. A bot whose lock is held does not start, because a second session of a
   bot is passive.
2. Choose an open task, or **No task**.
3. Choose the directory: a new change set, an existing worktree or `workspace/`.
4. For a new change set, give its name, then its repositories with spaces between them.

Result: the package runs `tools/change start SET REPO...` for a new change set. It runs `nocti check DIR AGENT`
with the environment of the bot. When the check passes, it gives the task to the bot with `nocti tasks give`, and
starts the command of the bot in a tab or a split of the pane. The session gets the first prompt
`Claim the task T-N of the shared task list with task_claim, and do it.` when the entry of the bot has a
`prompt_flag`.

A check that fails starts nothing, and the error says why. When the start itself fails after the check, the task
stays given to the bot, and the error says so. `aglow run bots spawn BOT T-N|none DIR` gives the three
choices as arguments, and opens no dialog.

The Spawn dialog of Agent Fleet starts the same bots from its presets, also in a detached mux session. It has no
task step and no change set step.

## Test the package

`afterglow/tests/package_test.py` loads the package into an Afterglow of its own, in a KWin with no window on your
desktop and on a private session bus. It runs the commands of the package against a task list of the test, with
stubs for `run-slot`, `pr-wait`, `change`, `aglow` and `afterglow`. `ctest` runs it as `BotsPackage`. The test
skips when one of these variables is not set. With both set, a program that is missing fails the test:

| Variable | Value |
| --- | --- |
| `BOTS_TEST_AFTERGLOW` | The `afterglow` binary to test with. Its `aglow` is beside it |
| `BOTS_TEST_AFTERGLOW_HARNESS` | The directory `afterglow/tests` of an Afterglow checkout, for `nested_desktop.py` |

The test needs `kwin_wayland` and `dbus-run-session`. It types into the prompt of an answer with the emulated
keyboard of that KWin. It opens no other dialog and no menu, and it does not click an item of the panel. It does
not read the notice of an answer from the menu. Check these in your own window.

## Limits

| Limit | Value | At the limit |
| --- | --- | --- |
| Rows of one `nocti fleet` command for Agent Fleet | 32 | The last row counts the rows that are left out (`and 9 more`) |
| Output of such a command | 64 KiB | The last rows go, and one row counts them |
| Run time of a tool that `nocti fleet` starts | 2 seconds | `nocti` stops the tool. The slots, the PR waits or the sessions show as unknown |
| Rows of one tab of the bottom panel | 32 | The tab leaves the other rows out. Its label still counts all of them |
| Request lines in `nocti fleet panel` | 32 | The other panes show no request line |
| Commands that the package sets at runtime | 24 | The package leaves the other slots out |
| Run time of one `nocti` command of the package | 8 seconds, and 10 seconds for `nocti check` of the spawn steps | The panel shows `no state of the bots`, or the command fails with its reason |
| Repositories of a new change set in the spawn steps | 1 to 16 | The spawn stops with an error |
| Bots in the spawn steps | 32 | The dialog leaves the other bots out |
| Tasks that `nocti fleet tasks` prints | 500 | The newest 500 stay |
| A header field of a pane | 64 bytes | `nocti` cuts the value, and it ends in `…` |
| Tasks in a dialog of the task list | 500 | The dialog leaves the other tasks out |
| Effects of the package in one second | 20, a limit of Afterglow | A run of the package waits for the next second and goes again, 3 times at most |
| New panes of the package in 10 seconds | 3, a limit of Afterglow | The start of a bot waits 2.5 seconds and goes again, 4 times at most. Then the spawn fails, and the task stays given to the bot |

## Troubleshooting

| Problem | Cause and solution |
| --- | --- |
| The Bots section shows "The command failed" | `nocti` is not at the path of the option, or it ended with an error. Run the command of the option in a shell |
| The top bar shows `slots unknown`, and the panel shows `Slots ?` | `nocti` does not know the folder that holds the repositories. Set `work_root`, or run `nocti tasks set work-root DIR` |
| The panel shows `no state of the bots` in red | The package could not run `nocti fleet panel`. Set the `nocti` option to the full path of the program |
| A card links no pane | The bot has no `NOCTI_ACCOUNT`, or its session does not run in a pane of Afterglow |
| A pane shows no request line after a reload of the package | Afterglow gives the values of user variables only with `Control.allowReadText`. Without it, the line shows after the next claim of the bot |
| **Open pane** says that no pane shows the task | The bot did not claim the task in a pane of this window, or the package loaded after the claim |
| A pane shows no request line in an Afterglow with its own configuration file or class | At its load, the package asks `afterglow ctl ls` for the variables of the panes, and that command reaches the main Afterglow of the display. The package does not use a list of another Afterglow. The line shows after the next claim of the bot |
| The spawn steps say that the option "bots" has no entry | Add the bot to `Scripts.config.bots.bots` |
| A bot shows no slot | `RUN_SLOT_HOLDER` of its sessions is not the ID of the bot |

## See also

- [Nocti](NOCTI.md): the task list, `nocti tasks`, `nocti status`, the usage file and the accounts.
- [Agent Fleet](https://github.com/phosphorworks/Afterglow/blob/main/docs/AGENT-FLEET.md): the options `sections`,
  `topbar_items`, `needs_command` and `agents`, and the format of the rows.
- [Luau packages](https://github.com/phosphorworks/Afterglow/blob/main/docs/PACKAGES.md): how Afterglow installs a
  package and what each permission covers.
