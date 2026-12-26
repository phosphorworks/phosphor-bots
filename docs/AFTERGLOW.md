<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# The bots in Afterglow

This page tells the owner of the bots how to show them in [Afterglow](https://github.com/phosphorworks/Afterglow).
It gives the rows that `nocti fleet` prints for Agent Fleet, the `bots` package, and the configuration of both.

## What shows where

Agent Fleet ([afterglow-agent-fleet](https://github.com/phosphorworks/afterglow-agent-fleet)) is a standalone
Afterglow package that manages coding agents. It names no bot. It shows the rows and panel data of commands that its
options name, and `nocti` is such a command. The `bots` package of this repository draws the other parts.

| Place in the window | What it shows | Where it comes from |
| --- | --- | --- |
| The LEAD section of the sidebar | The card of the router | `nocti fleet lead`, through the `sections` option of Agent Fleet |
| The BOTS section of the sidebar | A card for each bot | `nocti fleet bots`, through `sections` |
| The TASKS section at the bottom of the sidebar | The open tasks, and why each one stays open | `nocti fleet open-tasks`, through `sections` with `"place": "bottom"` |
| The bottom bar and Fleet Deck | The held build slots, bot uptime, task counts, PR waits and settings | `nocti fleet panel`, through `panel_command` (with `dispatch_command` for `nocti fleet dispatch-ready`) |
| The "Needs you" tab | The questions of the bots, the calls that an ask rule stopped, the build slots that one run holds too long, the verifier runs, and the tasks that wait for you | `nocti fleet needs`, through `needs_command` |
| The header of a bot's pane | The account, what decided the route, and the task | The user variables that the bot sets (see [Header fields of a pane](#header-fields-of-a-pane)) |
| The bottom panel | The tabs Slots, Board, PR waits and Notices | The `bots` package |
| The top of a bot's pane | The request block of its task | The `bots` package |
| The command palette | The task list, the spawn steps, the configuration of a bot, the build slots and the settings of the task list | The `bots` package |

Agent Fleet pulls the rows. It runs each command again after its `refresh_seconds`. After each write to the task
list, `nocti` runs `aglow run agent-fleet refresh`, so the rows change at once (see
[The task list](NOCTI.md#the-task-list)).

## Rows of `nocti fleet`

`nocti fleet` prints the state of the bots as JSON on one line. It reads no env file and needs no bot, as
`nocti tasks` does. `--db FILE` names another task list, and `--root DIR` names the folder that holds the
repositories. Without `--root`, the folder is the `work-root` setting of the list.

| Command | What it prints | Tools that it starts |
| --- | --- | --- |
| `nocti fleet lead` | The rows of the LEAD section | None |
| `nocti fleet bots` | The rows of the BOTS section | `run-slot --status --json` |
| `nocti fleet open-tasks` | The rows of the TASKS section | None |
| `nocti fleet topbar` | The rows of the top bar items | `run-slot --status --json`, `afterglow mux ls --json` |
| `nocti fleet needs` | The rows of the "Needs you" tab | `run-slot --status --json`, `pr-wait --status --json` |
| `nocti fleet panel` | Bottom panel tabs, request blocks, slots and waiters (with `bot`), bot and task summaries (`liveness`, `ended`, `pacing`), sanitized `systems` and settings | `run-slot --status --json`, `pr-wait --status --json`, `afterglow mux ls --json` |
| `nocti fleet dispatch-ready [--live-panes LIST] [--live-sessions LIST]` | Expires stale `spawning` leases, reconciles dead workers against live panes and sessions, and leases open tasks for auto-spawn | `run-slot --status --json`, `afterglow ctl ls --json`, `afterglow mux ls --json` |
| `nocti fleet tasks [--all\|--active\|--today\|--id T-N]` | The task list with one title for each task, and the bots, for the `bots` package. `--id` gives one task | None |
| `nocti fleet spawn` | The bots with their usage and their lock, the open tasks and the worktrees, for the `bots` package | None |

The first five commands print rows in the format of
[Agent Fleet](https://github.com/phosphorworks/afterglow-agent-fleet).
A title or a line is a text, or a list of spans, each with an optional tone. The output has a `subtitle` for the head of its
section or tab:

```json
{"subtitle": "3 · no new task at 95%", "tone": "muted", "rows": [
  {"title": [{"text": "Nocti"}, {"text": " claude-1", "tone": "muted"}], "state": "working", "badge": "T-41",
   "meter": 41, "meter_label": "context",
   "lines": ["release · worktree · 2/4 done", "on: build and run the tests", "⎇ obs-check/packaging",
             [{"text": "5h "}, {"text": "34%"}, {"text": " 2m ago"}, {"text": " · 7d "}, {"text": "62%"},
              {"text": " 2m ago"}],
             [{"text": "! ", "tone": "error"}, {"text": "waits for a build slot · 1m"}]],
   "pane_var": {"name": "agent_x_account", "value": "claude-1"}, "pane_details": true}
]}
```

| Row | Title | Lines | Link to a pane |
| --- | --- | --- | --- |
| The router (a bot with the agent `router`), in LEAD | `Name router · local model`, with the icon `◆` | The model, its score (`NOCTI_ROUTE_SCORE`) and its median time for a message. Then the tasks that it opened today and the open tasks. The data is in `router.json` of the router | None |
| A bot, in BOTS | `Name ACCOUNT`, with the ID of its task as the badge | The task line, the step, the directory, the usage, the cooldown and the notes (see the list after this table). The meter is the context of the last session | The pane whose `agent_x_account` is the account. The pane also shows its subagent rows under the card (`pane_details`) |
| An open task, in TASKS | `T-N SIZE · REASON` with the reason in red. `T-N SIZE · waits for Name` for a task given to a bot. `T-N SIZE · REQUEST` for a task with no reason and no bot | None | None |
| A top bar row | `slots N/2 held · M waits`, with `N/2 held` red when every slot is held, then `● bot sessions up TIME` | None | None |
| A question of a bot (`task_ask`), with the icon `?` | `Name asks · T-N · task_ask` | The question. With more than 3 answers, or one that is no clean text, also the command of another answer. The footer `Name asks, it does not guess.` | The pane whose `agent_x_task` is the task. The row is a list of options: each of the first 3 answers runs `nocti tasks answer T-N --question N -- ANSWER`, and **Other…** asks for a text and runs the same command with it |
| A call that an ask rule stopped | `Name wants to run · T-N` | `Ask rule: REASON.`, then the state of each pull request of the task that `pr-wait` watches. The row never has the command | The pane whose `agent_x_task` is the task. The row has `"merge": "request"`, so Agent Fleet adds it to the card of the permission request of that pane. A question of the same pane stays a card of its own. **Show PR** opens a pull request of the task |
| A build slot that one run holds over 15 minutes | The text of the notice of the slot watcher | `build slot N`, and the bot. **Free slot** runs `run-slot --free N` while the same run holds the slot | The pane whose `agent_x_task` is the task of the bot |
| A task after 3 verifier runs in a row with a goal not met | `T-N waits for you` | The request. Then the count of the runs, and each goal that is not met with the note of the verifier | The pane whose `agent_x_task` is the task |
| A verifier run with every goal met, or a check that failed | `T-N: 3/3 goals met · BOT did the work`, or `T-N: check failed: REASON` | The request. Then `verifier`, the bot whose account ran it, and the time | The pane whose `agent_x_task` is the task |
| A task that waits for you for another cause | `T-N waits for you` | The request and the reason | The pane whose `agent_x_task` is the task |

- The "Needs you" tab has only what the owner must do. Its subtitle is `work goes on`. The open tasks are in the
  TASKS section, and the pull requests and the notices are in the tabs of the bottom panel.
- The meter of a bot is the context of its last session, as the status line chain wrote it. A bot with no reading
  has no meter. A card leaves out a usage window with no reading, or with an old reading.
- A task in `review` waits for its checks or for a review. Its mark is `◔`, and not the green `✓` of work that is
  done. The mark is violet in the task lines of a card and in the Board tab. Agent Fleet has no state for a review, so
  the card of a bot with only such tasks has the state `idle`, in the color of that state, with the icon `◔`.
- A bot finds its slot by the holder name of `run-slot`. Set `RUN_SLOT_HOLDER` to the bot ID or `BOT: WORKTREE` in
  the environment of its sessions.
- The lines of a bot card, in this order:
  - The roles, the place (`worktree` or `workspace`) and the goals that are met (`2/4 done`, or `no plan`).
  - The step of the bot (`on: ...`).
  - The directory (`⎇ SET/REPO`).
  - The two usage windows with their age. A window at 80% or more is yellow, and at the usage stop it is red.
  - The cooldown, in red, with the day of its end when that is not today (`cooldown until Sat 11:00`).
  - One line for each note: `holds slot N` (`idle 6m` in red), `! waits for a build slot`,
    `▲ asks before a call`, `? N question`, `▲ waits for you`, `✓ report sent`, and the last verifier run
    (`3/3 goals met` or `✕ check failed`).
- `bot sessions up TIME` is the age of the oldest mux session that is an agent session, or whose name starts with
  the ID of a bot. The mux daemon does not tell when it started.
- A notice is not in the "Needs you" tab. The Notices tab of the bottom panel shows them all. A slot notice of the
  slot watcher, which names the run that holds the slot, is also a row of the tab.
- The questions, the stopped calls and the held slots are the items of `nocti tasks needs`
  ([What waits for the owner](NOCTI.md#what-waits-for-the-owner)). An action of a question names the full path of
  the `nocti` that printed the row.
- A card links its pane by the account. Give each bot another `NOCTI_ACCOUNT`, of 64 bytes at most. Two bots with
  one account link the same pane, and a bot with no account or a longer account links none.
- Bot rows in `nocti fleet bots` and `lead`, and `bots` entries in `nocti fleet panel`, carry `liveness` (`works`,
  `waits`, `quiet` or `gone`) and `ended`. `nocti` derives them from the bot lock, `~/.local/state/ID/session.json`
  (`active`, `awaited`, `next_armed`, `updated_at`, `last_hook_event`, `last_hook_at`), active tasks, waits and
  cooldowns.
- `nocti fleet dispatch-ready` expires stale `spawning` leases after 60 seconds. It marks an active worker `exited`
  when its pane and mux session leave the live set past the 30-second spawn grace window. Give `--live-panes` or
  `--live-sessions` as comma-separated lists to supply the live inventory directly.
- Each bot entry in `nocti fleet panel` includes sanitized `pacing` (`level`, `max_subagents`, `reason`).
- `nocti fleet dispatch-ready` skips bots whose `pacing.level` is `pause` and marks tasks `blocked_quota` when no
  eligible bot remains. When a bot has `pacing.level` set to `slow`, `dispatch-ready` caps it to 1 active worker and
  prefers `normal` bots at equal load. Each item in `spawn` carries the chosen bot's `pacing` object.
- When a tracked worker pane closes in Afterglow, the `bots` package runs `nocti tasks worker --pane ID --state exited`
  to free its worker slot at once.
- The rows hold the request of a task, its reason, its progress line and the questions that have no answer.
  They never hold a report, an answer, a goal, a note of the verifier or the command of a stopped call.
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
`dist/afterglow.config.sample.json` is a sample with three bots. Merge its `Scripts.config` and `Keybinds` entries
into your file, and change each path.

| Entry of the sample | What it does |
| --- | --- |
| `agent-fleet.sections`, `panel_command`, `dispatch_command`, `needs_command` | The commands of `nocti fleet`, each as a list of arguments with the full path of `nocti` and `--root` with the folder that holds the repositories. The sections are LEAD, BOTS and TASKS. TASKS has `"place": "bottom"` |
| `agent-fleet.footer_hints`, `footer_note` | The key hints and the note in the footer of Agent Fleet. Each hint names a key that `Keybinds` binds, or the palette |
| `Keybinds` | The keys of the task list, the spawn steps, `hide-tab` and `focus-need`, after the leader `Ctrl+Space` |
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
| `request_lines` | `true` | | Shows the request block at the top of the pane of a task. Only `false` hides it |
| `forge` | `"https://github.com/phosphorworks"` | An `https` address with one path part and no `/` at its end | Where a pull request `REPO#N` of a task opens. With another value, the menu of a task has no row for a pull request, and `task T-N pr` names the option in its error |
| `bots` | `{}` | A map of bot IDs to entries | What the spawn steps start for each bot |

A value of the wrong type takes the default. An empty `nocti` or `forge` also takes the default.

An entry of `bots` has these fields:

| Field | Value |
| --- | --- |
| `argv` | Required. The command of the session, as a list of 1 to 32 arguments, each of 1 to 4,096 bytes |
| `env` | A map of at most 16 variable names to texts. A name has at most 64 letters, digits and `_`, with no digit first. A text has at most 4,096 bytes |
| `prompt_flag` | The option before a first prompt, or `""` for a prompt as one more argument. Without the field, the session gets no first prompt |
| `open` | `"tab"` (the default), `"split"` or `"detached"`: a mux session that no window shows, with the name of the bot. `afterglow mux attach ID` shows it |
| `ask_rules` | The absolute path of the ask rules of the bot's hook (`nocti ask-hook --rules FILE`), for the configuration of the bot in the palette |

- The key of an entry is the ID of the bot: 1 to 32 lowercase letters, digits and `-`, with no `-` first.
- The package does not read the other fields of a preset of Agent Fleet (`id`, `title`, `cwd`, `check`). It runs
  its own check, and the directory comes from the spawn steps.
- An entry that breaks a rule starts nothing, and the error of the spawn names the field.
- A bot with no entry, or with an entry that breaks a rule, has `no preset` in its row of the spawn steps.

Do not put a secret in `env`. The values are in the configuration file, and they show in the command of a session.

## The bottom panel

The panel is a dock of 8 rows at the bottom of each window: 1 row of tabs, 1 row of column titles and 6 data rows.
The row of tabs shows the count of each tab and the hint of the active tab. The columns fit the width of the window.
The panel and the request blocks take their colors from the
[theme roles](https://github.com/phosphorworks/Afterglow/blob/main/docs/SCRIPTING.md#theme-roles) of their window.
Agent Fleet uses the same roles. In the panel and the request blocks, gray is the `text_muted` role. When the theme
of a window changes, the panel and the request blocks of that window change color at once.

| Tab | Columns | Hint |
| --- | --- | --- |
| Slots | SLOT, HELD BY, COMMAND, DIRECTORY, TIME. A slot that idles 6 minutes or more is red and has **Free slot**. A run that waits is gray | `tools/run-slot · 15G cap each · a held slot names its holder` |
| Board | TASK, BOT, STATE, REQUEST, QUESTION, REPORT, for each task that a bot has. REPORT also has the last verifier run | `each active task: its request, question and report` |
| PR waits | PR, BOT, TASK, CHECKS, STATE, TIME, with **Show PR**. The bot and the task come from the task list | `tools/pr-wait state files · a file with no lock is ignored` |
| Notices | TIME, KIND, NOTICE. The kind is a word with a color (`idle slot`, `slot`, `routing`, `failed check`, `cooldown`). A notice older than 30 minutes is gray | `a new item never takes the focus` |

| Action | What it does |
| --- | --- |
| A left click on a tab | Shows that tab |
| The mouse wheel | Moves through the rows of a tab with more than 6 rows |
| A click on a row of a task | Opens the menu of the task |
| A click on a row of a slot | Opens a menu with **Free slot N**. The row is gray for a free slot and for an exclusive run |
| A click on a row of a pull request | Opens a menu with **Open the pull request** |
| A left click on **Free slot** or **Show PR** | Frees the slot, or opens the pull request, with no menu |
| A left click on `↻` | Reads the state again |
| A left click on `×` | Hides the panel. `aglow run bots panel show` shows it again |

## The request block

A pane whose `agent_x_task` variable names a task that a bot has gets two rows at its top, with a stripe in the
color of the state of the task. The first row shows who gave the task to whom, what decided the route and the task,
such as `tavi → nocti · small request · by model 0.93 · T-41`, with the state at its end. The second row shows the
request. A click on the block opens the menu of the task. The block goes when the task ends.

## The task list

| Command | Palette title | What it does |
| --- | --- | --- |
| `aglow run bots tasks` | Tasks: active | Opens a dialog with one row for each active task. Enter on a task opens its actions in a panel beside the list |
| `aglow run bots tasks-all` | Tasks: all | The same for all tasks |
| `aglow run bots tasks-today` | Tasks: done today | The same for the tasks that ended today |
| `aglow run bots task T-N` | | Opens the menu of one task |
| `aglow run bots task T-N ACTION` | | Runs one action with no dialog |

A row is `T-N STATE · Bot · SIZE · REQUEST · PR · 2/4`, with the goals that are met at its end. A task that needs
you or asks is yellow, an open task gray, and a failed task red. With the argument `print`, each of the three list
commands prints the rows and opens no dialog. The line below the list names the keys: `↑ ↓` move, `enter` opens the
actions, `esc` closes.

The actions panel has the title `T-N · actions`, and a note under it. Up and Down move, Enter runs the action,
and Escape or Left goes back to the list. The panel shows only the actions that can run now. **Cancel the task** is
red. A click on a row of a task in a dock, or `aglow run bots task T-N`, opens the same actions as a menu, where an
action that cannot run is gray.

| Action of the panel or row of the menu | Action | What it does |
| --- | --- | --- |
| Open pane | `pane` | Focuses the pane whose `agent_x_task` is the task |
| Answer the question… | `answer TEXT...` | Asks for the answer to the oldest question of the task that has none, then runs `nocti tasks answer T-N --question N -- TEXT`. An empty answer runs nothing. `nocti` says what the answer did, such as `T-N: answered`, or why it changed nothing. From the menu or the panel, a notice shows that text. From a shell, the command prints it. The row is gray for a task with no such question |
| **Big or small**, then **Big** or **Small** | `big`, `small` | Runs `nocti tasks route T-N big` or `small`. From the panel, a dialog asks for the size |
| Give to bot…, then a bot | `give BOT` | Runs `nocti tasks give T-N BOT`. From the panel, a dialog asks for the bot |
| Open PR REPO#N | `pr [N]` | Opens the pull request in your browser. The panel shows `REPO#N` beside **Open PR** |
| Worktree (in a tab) | `directory` | Opens a tab in the directory of the task |
| Messages (nocti tasks show) | `messages` | Shows `nocti tasks show T-N --color` in `less -R -c -~` in a popup over the pane, with the title `nocti tasks show T-N \| less` and the keys `q close · ↑ ↓ scroll` in its bottom edge. The popup takes the size of the text, up to 90% of the pane. With room, the fields are at the left and the goals at the right (`--width`). From a shell, it prints the text |
| Cancel the task | `cancel` | Runs `nocti tasks cancel T-N`. A dialog asks first |

The package changes a task only through `nocti tasks`. After each action it runs `aglow run agent-fleet refresh`
and reads its own state again. It moves the focus only for **Open pane**. A new task, notice or request never
takes the focus.

## Commands of the palette

The package sets these commands while it runs, 24 at most. Each one is also a command of `aglow run bots`.

| Command | Palette title | What it does |
| --- | --- | --- |
| `slot-holders` | Show who holds the slots · 2/2 held · 1 waits | Shows the Slots tab. From a shell, it prints the tab |
| `free-slot-N`, for each held slot that is not exclusive | Free slot 1 · Aster · idle 6m | The palette title is red when the slot idles 6 minutes or more. Reads the slots again. When the slot still has the holder of the title, it asks, then runs `tools/run-slot --free N`. With another holder, or when it cannot read the slots, it stops nothing and says so. `aglow run bots free-slot-N yes` does not ask |
| `set-KEY`, for each setting of the task list that is `on` or `off` | Ask me before a slot over 15 min: on | Runs `nocti tasks set KEY off`, or `on`. The title says the state now |

The manifest adds `panel`, `refresh`, `bot-config` and `spawn`:

| Command | What it does |
| --- | --- |
| `aglow run bots panel [toggle\|show\|hide]` | Shows or hides the bottom panel. The palette title is "Toggle the bottom panel of the bots" |
| `aglow run bots panel tab TAB` | Shows the tab `slots`, `board`, `pr_waits` or `notices` |
| `aglow run bots panel print [TAB]` | Prints the rows of a tab |
| `aglow run bots refresh` | Reads the state again, and tells Agent Fleet to read its sections again |
| `aglow run bots bot-config [BOT]` | Shows `nocti config BOT --color` in `less -R -c -~` in a popup over the pane. The popup takes the size of the text, up to 90% of the pane. A long value wraps within the popup (`--width`). The popup title is `Name's configuration · env file and ask rules`. The text has the `ask_rules` of the entry of the bot. Without a bot, a dialog asks for one. From a shell, it prints the text. The palette title is "Show the configuration of a bot…" |

## Spawn a bot

`aglow run bots spawn`, or **Spawn a bot…** in the palette, starts a session of a bot in these steps:

1. **1 · Bot preset · usage read now**: choose the bot. Each row shows the name, the account, `lock held` or
   `free`, and the two usage windows with their age. A bot at the usage stop or in a cooldown is red, at 80% yellow,
   and with its lock held gray. A bot whose lock is held does not start, because a second session of a bot is
   passive.
2. **2 · Task for Name**: choose an open task, or `none: wait for a hand-off from NAME`, with the name of the
   router.
3. **3 · Directory for T-N**: choose a new change set, an existing worktree or `workspace/`.
4. **4 · Change set name and repositories**: for a new change set, give its name, then its repositories, with
   spaces between them.

Result: the package runs `tools/change start SET REPO...` for a new change set. It runs
`nocti check DIR AGENT --bot ID` with the environment of the bot (see [`nocti check`](NOCTI.md#the-directory-of-a-task)).
When the check passes, it gives the task to the bot with `nocti tasks give`, and starts the command of the bot in
a tab, a split of the pane or a detached mux session. Before the start, a popup with the title
`5 · Preset check · its exit code decides` shows the command, the lines of the check in color and
`exit 0 · opens Name in PLACE`. Close it with `q`, and the start goes on. A popup that the run or the host
cancels stops the spawn. When the popup cannot open, the start goes on. A notice shows the lines of the check and
the place. The session gets the first prompt `Claim the task T-N of the shared task list with task_claim, and do
it.` when the entry of the bot has a `prompt_flag`. A detached session gets the `env` of the preset through the
environment of `afterglow mux new`, not through its command line.

A check that fails starts nothing. Its popup ends with the exit status and `starts nothing`, and the error says
why. When the start itself fails after the check, the task stays given to the bot, and the error says so.
`aglow run bots spawn BOT T-N|none DIR` gives the three choices as arguments, and opens no dialog.

The Spawn dialog of Agent Fleet starts the same bots from its presets. It has no task step and no change set step.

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
keyboard of that KWin. It also opens the actions of a task from the task list with the keys and routes the task
with **Big or small**. It opens no other dialog, no popup and no menu, and it does not click an item of the panel.
It does not read the notice of an answer from the menu. Check these in your own window.

## Limits

| Limit | Value | At the limit |
| --- | --- | --- |
| Rows of one `nocti fleet` command for Agent Fleet | 32 | The last row counts the rows that are left out (`and 9 more`) |
| Output of such a command | 64 KiB | The last rows go, and one row counts them |
| Run time of a tool that `nocti fleet` starts | 2 seconds | `nocti` stops the tool. The slots, the PR waits or the sessions show as unknown |
| Rows of one tab of the bottom panel | 32 | The tab leaves the other rows out. Its label still counts all of them |
| Request blocks in `nocti fleet panel` | 32 | The other panes show no request block |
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
| A pane shows no request block after a reload of the package | Afterglow gives the values of user variables only with `Control.allowReadText`. Without it, the block shows after the next claim of the bot |
| **Open pane** says that no pane shows the task | The bot did not claim the task in a pane of this window, or the package loaded after the claim |
| A pane shows no request block in an Afterglow with its own configuration file or class | At its load, the package asks `afterglow ctl ls` for the variables of the panes, and that command reaches the main Afterglow of the display. The package does not use a list of another Afterglow. The block shows after the next claim of the bot |
| The spawn steps say that the option "bots" has no entry | Add the bot to `Scripts.config.bots.bots` |
| A bot shows no slot | `RUN_SLOT_HOLDER` of its sessions is not the bot ID (alone or before `:`, `/` or a space) |

## See also

- [Nocti](NOCTI.md): the task list, `nocti tasks`, `nocti status`, the usage file and the accounts.
- [Agent Fleet](https://github.com/phosphorworks/afterglow-agent-fleet): the standalone package, its options
  (`sections`, `panel_command`, `dispatch_command`, `needs_command`, `agents`) and Fleet Deck overlay.
- [Luau packages](https://github.com/phosphorworks/Afterglow/blob/main/docs/PACKAGES.md): how Afterglow installs a
  package and what each permission covers.
