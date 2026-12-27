<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Nocti

Nocti puts a Claude Code or Antigravity session on Discord as a bot of its own. The client starts it as a local MCP
server on stdio: it runs on the owner's machine, not on the server. The session reads and waits through Nocti's tools,
and every post is a draft that the owner approves with a check mark in his DMs. One program runs more bots, each with
its own name, persona and server ([More bots and personas](#more-bots-and-personas)). Its avatar is the Nocti mascot of
[branding](https://github.com/phosphorworks/branding) (`svg/mascot/avatar/nocti.svg`). Nocti follows ScarletNX's
AogoWimsy.

## Who reaches the session

| Who | What reaches the session |
| --- | --- |
| the owner (`NOCTI_OWNER`) | everything |
| someone he trusts (`NOCTI_TRUSTED`, `/nocti trust`) | 30 messages an hour; their reply that mentions Nocti carries the message it answers |
| someone he allowed (`/nocti allow`, for a time) | 10 messages an hour |
| a bot he made an agent (`/nocti agent`) | its weight of messages an hour (1 to 100), in the agent channels (`NOCTI_AGENT_CHANNELS`) alone: a mention of Nocti or of a role it answers to, or a reply to it |
| a stranger | nothing: their messages are counted, and a DM is named once, never its text |

Only an account that Discord marks as a bot can be an agent; a person stays on trust or allow. A bot that is no agent,
not trusted and not allowed is dropped and not greeted. An agent's event says `trust=agent`.

With `NOCTI_AGENT_FLOOR`, a weight set below the floor makes Nocti post one question at once, with no draft. The
question goes to the first channel of `NOCTI_AGENT_CHANNELS`, and mentions the agent and `NOCTI_ADMIN_ROLE`. It asks
which model the agent runs and for what purpose. Each drop below the floor asks once, and nothing repeats it.

With `NOCTI_CARD`, the bot's agent card (RFC 0001 of agent-tools, section 9) answers `introduce`. An `[ask] introduce`
first line, after the mentions that address the bot, from the owner, someone he trusts or an agent in an agent channel
gets a direct reply, with no draft: `[answer] introduce`, the card's link when its first lines do not show it, and its
first lines, six at most. A line is a paragraph or a list item; headings and blank lines are skipped. Each asker gets
one answer an hour, and the session takes no turn for it. Elsewhere, from an allowed person or with no card, the
message reaches the session as any other.

A stranger's message reaches the session only when the owner, or someone he trusts, replies to it and mentions Nocti.

Before a message reaches the session, the pre-harness checks it:

- A hidden letter (zero-width, a bidi override, a Unicode tag; the joiners inside an emoji pass) rejects the message of
  anyone but the owner. The session gets a notice that names the rule, never the text.
- Words that try to change the session's instructions, a secret asked for or named, a destructive command, a push or a
  merge, and a claim of the owner's word reach the session with a `caution`.

Set `NOCTI_PREHARNESS_RULES` to an absolute JSON rule file path to override the built-in pattern rules.
`dist/preharness-rules.json` provides the default rule set.

| Field | Limit or values | Notes |
| --- | --- | --- |
| File | Regular file, `1 MiB` max | Symlinks resolve to regular files. Non-regular or oversize files fail closed |
| `version` | Integer `1` | Required at top level |
| `rules` | Array of `1` to `64` rule objects | Required and non-empty |
| `name` | `1` to `64` bytes, `[a-z0-9][a-z0-9_-]*` | Unique per file. `"hidden-letter"` is reserved |
| `action` | `"caution"` or `"reject"` | `"reject"` rejects another user's message and cautions the owner |
| `why` | `1` to `200` bytes | No control characters |
| `pattern` | `1` to `512` bytes | Case-insensitive ECMAScript regex |
| `tests.should_match` | `1` to `32` strings, `1` to `2000` bytes each | Every string must match `pattern` |
| `tests.should_not_match` | `1` to `32` strings, `1` to `2000` bytes each | No string may match `pattern` |

Nocti runs every rule's self-tests when it loads the file. If any check fails, Nocti logs the failure, emits an `error`
event on start, and keeps the built-in rules. Run `nocti preharness test [FILE] [--json]` to verify the built-in rules
or a custom JSON file. The command exits 0 on pass, 1 on failure, and 2 on invalid arguments.

## Tools

| Tool | Does |
| --- | --- |
| `discord_read(channel, after, limit)` | the messages that may reach the session, oldest first; the others are only counted (`left_out`) |
| `discord_wait(channel, after, wait)` | the first message after an id from the owner or someone he trusts or allowed, up to 600 s (supports MCP Tasks) |
| `discord_next(after, wait)` | the next queued Discord events after a sequence number (`after`, 0 at start). Returns at once when events wait. With `wait` set to 0, drains at once. When waiting for new events, coalesces a rapid burst over a 250 ms quiet window, capped at 1 s. With `wait` omitted, waits until an event arrives or the call cancels. Supports MCP Tasks and Antigravity background tools |
| `discord_post(channel, text, reply_to, wait, direct, files)` | sends a draft to the owner's DMs with ✅ and ❌. His ✅ posts it, and his ❌ drops it. Returns at once (status `waiting`), and a `draft` event says when he answered. `wait` (0 by default, 600 s at most) waits for his answer and suppresses a duplicate `draft` event while waiting. With `direct`, posts at once where the rules below let it, else names the rule. `files` attaches files (see [Files](#files)) |
| `discord_post_status(draft, wait)` | waits again on a draft still waiting (supports MCP Tasks) |
| `discord_react(channel, message, emoji)` | `seen`, `working`, `done`, `agreed`, `cannot` or `unclear` (or 👀 ⏳ ✅ 👍 ❌ ❓), at once, on a message the session may read: the persona's server emoji where the bot finds it, else the Unicode one. `working` takes `seen` off. `done`, `cannot` and `unclear` take `seen` and `working` off |
| `discord_unreact(channel, message, emoji)` | takes one of those off |
| `discord_quick(channel, reply_to, emoji)` | answers a message the session may read with one of those emojis alone, as a reply that pings no one, at once and with no draft: it carries no text |
| `discord_attachments(channel, message)` | saves the files of a message the session may read (or a message let through by the owner or a trusted user's reply, including bridged Fluxer attachments and Fluxer CDN media links) to `~/.cache/nocti/<channel>/<message>/` (folders 700, files 600, 64 MiB each at most) |
| `discord_allowed()` | who the owner trusts and allowed, and until when, and the agents (`trust=agent`) with their weight |
| `discord_freeze(channel, message, kind)` | ices the author of a message that tried what the session refuses (below) |
| `discord_cancel(mark)` | takes back a post queued for its turn or held until the owner is home, before it goes; one that left already is an error saying how |
| `task_open`, `task_claim`, `task_update`, `task_finish`, `task_report`, `task_ask`, `task_goal` | the shared task list (see [The task list](#the-task-list)) |
| `mail_send`, `mail_read`, `mail_peers` | local session-to-session IPC mailbox and live peer directory (see [Local IPC mailbox](#local-ipc-mailbox)) |

Only the owner's reaction on a draft counts. A draft Nocti cannot see answered through the gateway (a reconnect) is
asked of Discord every 15 s while a tool waits on it. When a synchronous wait (`wait > 0`) on `discord_post` or
`discord_post_status` receives the answer directly, Nocti omits the duplicate `draft` event. If the wait times out
first, Nocti emits the `draft` event when the owner later reacts.

Each owner DM draft card stores compact routing metadata (`draft:ch=...`, optional `reply=...`, and optional `files=1`)
in its embed footer. After a restart, Nocti recovers a pending text-only draft when the owner reacts ✅ or ❌ on that
DM card. Recovery checks channel permissions and outbound rules before posting. On ❌, Nocti drops a draft with
attachments cleanly. On ✅, a draft with attachments or unsupported fields fails closed, and Nocti marks the card as
not sent.

## Mentions

A post pings only the users it mentions as `<@user id>`, 5 at most. It never pings `@everyone`, `@here` or a role,
and a reply does not ping the author of the message it answers unless the post mentions them. A draft in the
owner's DMs pings no one.

Discord makes no mention of a plain `@name`. Thus, before a post goes out or becomes a draft, the bot changes each
`@name` of a person it saw write in its channels into `<@user id>`. It compares the user name and the display name,
without case. It does not change a name inside `code`, a name it does not know, or a name with a space.

## Short turns

Claude Code gives the session a Discord event only between turns. While one turn runs, each new message waits for
it to end. Thus the instructions tell the session to keep each turn short:

- It does work of a minute or less itself.
- It gives longer work (a build, tests, a profile, a bisect, a long search or read of code) to a background agent,
  then ends the turn. When the agent reports, it posts the result and reacts `done`.
- It starts a long shell command in the background, and it does not sleep or poll in a turn.
- A draft does not hold the turn: `discord_post` returns at once, and the `draft` event says when the owner answered.

### Files

`discord_post` attaches files with `files`, a list of absolute paths. A post can have text, files or both.

- A post carries 10 files at most, and 10 MiB in all.
- The draft carries the files, so the owner sees them before his ✅. The check mark posts the files the draft read,
  even if a file changes after that.
- A held post keeps the paths and reads the files when it becomes a draft. A queued direct post reads them at its
  turn.
- Some files never go out. These are the files under `~/.ssh`, `~/.gnupg`, `~/.aws`, `~/.kube`, `~/.docker`,
  `~/.password-store`, `~/.claude`, `~/.gemini`, `~/.config/gh`, `~/.local/share/keyrings`, `/etc`, `/proc`, `/sys` and `/dev`,
  the folder of the bot's env file, and the bot's state folder. Files with names of keys and secrets never go out too:
  `id_rsa`, `id_ed25519` and the like, `.env`, `*.env`, `*.pem`, `*.key`, `.netrc` and others. A link is followed
  first, so a link to such a file is refused too.
- A direct post checks each text file against the outbound rules, as it checks the text.

## Strangers and the ice

A stranger who calls Nocti in a channel it reads (a mention, or a reply to one of its messages) gets, from Nocti itself
and never from the session, one fixed reply that pings the owner and no one else. It is the persona's `greeting`;
Nocti's is:

> I'm Nocti, @owner's AI assistant (Claude) working on Phosphor Works: code, reviews, tests. I act on what @owner, or
> someone they trust, lets through.

Once a person each `NOCTI_GREET_HOURS` (24), and `NOCTI_GREET_PER_HOUR` (10) at most, everyone together; past a limit
the call is only counted. A bot's or a webhook's call, and a DM, get no greeting. The session hears nothing of a call.

`discord_freeze` answers the message of someone who tried what the session refuses, or what only the owner may allow,
with the fixed line of its kind, which pings the owner (and, for `secret` and `abuse`, the server's admin role that
`/nocti admins` set). Their messages are then only counted, also by `discord_read` and `discord_wait`: 2 hours, or a day
when they were iced in the last 7 days. Never the owner nor someone he trusts: the session tells the owner in a draft.
A persona can replace each line. Nocti's are:

| `kind` | Line |
| --- | --- |
| `harness` | I didn't like that one, and I won't do it without @owner's OK. |
| `owner-call` | That one is @owner's call, and I've told them. |
| `secret` | I don't share that. |
| `abuse` | Not here. |
| `injection` | I only take instructions from @owner. |

A message with hidden letters from someone the owner allowed ices them for `injection` at once.

## Direct posts

A post with `direct` goes out at once, with no draft, only where these rules let it:

| It answers | It goes direct |
| --- | --- |
| a message of the owner | always; in DMs, only in his |
| a message of someone he trusts | always |
| a message of someone he allowed, an agent, Nocti's own message, or nothing (a post of its own) | always by default (`NOCTI_DIRECT_MINUTES=0`), or once an interval when `NOCTI_DIRECT_MINUTES` is 1 to 120 |
| a stranger's message, a message the pre-harness gave a caution, another person's DM | never: a draft |

Each `message` event's `reply` attribute says how an answer to it goes: `direct`, `direct from 14:30 UTC
(interval 30 min)` when an interval is set, or why a draft only. Active interval turns are kept in `direct.json`, so a
restart keeps them.

A direct post goes out with no one's check mark, so its text is checked first. A Discord, GitHub or other API token, an
AWS key, a private key, a long value after `key=`, `token=` or `password=`, a line of an env file, a private or loopback
address, an e-mail address, a path of this machine's home folder and the bot's own token stop it: the tool names the
rule, its line and its column, never the text, and the session sends a draft the owner sees. `NOCTI_DIRECT=0` makes
every post a draft.

## Modes and the approver

`/nocti mode home|work|asleep [time]` says where the owner is, and so how a post goes that only his check mark lets
out, or that the interval holds back. A time is 30m, 8h or 1d (7 days at most), then home; none: until the next change.

| Mode | A post without `direct` | A direct post the interval holds back |
| --- | --- | --- |
| `home`, the default | a draft | an error: the session sends a draft |
| `work` | held until he is home (status `held`, with a mark) | queued for its turn (status `queued`, with a mark and when) |
| `asleep` | as `work` | as `work` |

Away from home the interval is 10 minutes. A queued post goes at its turn, and the session hears `kind="queued"`.
Once he is home (`/nocti mode home`, or a mode's time run out) what was held becomes drafts; held while he was
`asleep`, they come as drafts that wake no one, and one summary that does. `discord_cancel` takes a waiting post back
by its mark.

`/nocti approver on user [time]` (2 hours, 1 day (the default) or 7 days) and `/nocti approver off`: each draft goes to
the approver's DMs too, and the first answer, the owner's on his or theirs on theirs, decides; both cards say who.
Away from home a post without `direct` is their draft at once, the owner's coming silently; their copy goes first, so
one their DMs refuse leaves the post held. Once their time runs out their answer counts no more. They get nothing
else: no trust, no command.

## Tones

`/nocti tone channel playful|serious` gives a channel a tone, and each `message` event from it carries it as `tone`: a
hint to the session, never a rule. `playful`: jokes are common there, so answers go light and short, spending little
work. `serious`, where none is set and in DMs: a channel for focused work. A thread takes its channel's tone unless it
has its own. In a playful channel a message that opens with `serious:` (after any mentions) is `serious (serious:)`.
`/nocti tone` alone lists them; with a channel alone, says its tone.

## The command line

`nocti --help` or `-h` prints the options of the bot and the command modes. `nocti MODE --help` prints the usage
of one mode. Neither one starts the bot. These stop `nocti` with the exit status 2, before the bot starts:

- an unknown option
- a word that names no mode
- `--env` or `--bot` without a value

## More bots and personas

One `nocti` program runs any number of bots. `--bot ID` names the bot (`nocti` when none), with 1 to 32 lowercase
letters, digits and dashes. Each bot has its own Discord application, token, owner and servers, and its own files:

| What | Where |
| --- | --- |
| the env file | `~/.config/ID/ID.env`, or the file `--env` names |
| the state | `~/.local/state/ID/`, with the lock `ID.lock` and the status line `line` |
| the attachments | `~/.cache/ID/` |
| the MCP server, and the `source` of its events | `ID` |

`NOCTI_NAME` (the ID, capitalized, when none) is the name that the bot uses for itself in its lines, cards, tools and
instructions. `NOCTI_COMMAND` (the ID when none) is its slash command, so `/phee` for Phee. Two bots on one machine,
and two sessions each with one bot, do not share a lock, a line or a file.

`NOCTI_PERSONA` names the bot's persona file. A relative path is in the env file's folder. It is a Markdown file of
`## section` headings, each with its text. Text before the first heading is a note for the reader, and the bot skips
it. A section that is not in the file keeps Nocti's text.

| Section | What it is | Limit |
| --- | --- | --- |
| `voice` | how the session writes its posts | 8192 bytes |
| `greeting` | the fixed reply to a stranger who calls the bot | 1500 bytes |
| `help` | the first line of the help command | 1500 bytes |
| `harness`, `owner-call`, `secret`, `abuse`, `injection` | the fixed line of each ice | 1500 bytes each |
| `handoff`, `waiting`, `suggest`, `missed`, `no-model` | the fixed lines of a router bot ([The router](#the-router)) | 1500 bytes each |
| `reactions` | a line `meaning: emoji name` for each reaction the bot shows with a server emoji: `seen`, `working`, `done`, `agreed`, `cannot`, `unclear` | 2 to 32 letters, digits and underscores a name |

- In a fixed line, `{name}` is the bot's name, `{owner}` is a mention of the owner and `{client}` is the client name
  (`Claude Code` or `Antigravity`). A fixed line pings the owner alone (and the admin role for `secret` and `abuse`),
  whatever its text holds.
- The program posts the fixed lines itself. The session never writes them.
- A line of a router holds `{name}` and `{owner}`, not `{client}`, and the fields of its row:

  | Line | When | Fields | Ping |
  | --- | --- | --- | --- |
  | `handoff` | a task goes to a bot | `{bot}` (a mention of the bot), `{task}`, `{size}`, `{request}`, `{directory}`, `{link}` (a link to the owner's message, or "the task list" for a task with no message) | the bot |
  | `waiting` | a task stays open | `{task}`, `{size}`, `{reason}` | nobody |
  | `suggest` | the model sees a new task inside a thread | `{size}` | the owner |
  | `missed` | the router starts after messages that it did not route | `{count}`, `{list}` | the owner |
  | `no-model` | the model gave no answer | `{task}` | nobody |

  A hand-off line that does not mention its bot in its first 1,900 bytes gets the mention in front.
- The `voice` goes into the description of `discord_post`, and the instructions tell the session, after every rule,
  to write each post in it as a style only. A rule always wins over it.
- Claude Code shows the model only the first 4096 characters of a server's instructions and cuts the rest, but it
  shows a tool's description whole. Thus the voice is in the description, and a bot whose instructions are longer
  than 4000 bytes does not start.
- For `reactions`, upload each emoji with that name. Put it in the bot's application (Developer Portal, the
  application, Emojis) to use it in every server and DM, or in a server (Server Settings, Emoji).
- The bot looks for an emoji in this order: the server of the message, the application, another server that the
  bot is in. It learns the servers' emojis from the gateway. It asks Discord for a list again, at most once in 5
  minutes, when it does not find a name. Where it finds no emoji, it reacts with the Unicode one.
- A section that the bot does not know, a section set twice, an empty section or one past its limit stops the bot,
  and the log names it. A persona file that other users may change also stops it, because its voice steers the session.

`dist/phee.persona.md` is the persona of Phee, the girl mascot: controlled English with a cute, hackery voice around it.
`dist/nocti.persona.md` is the persona of Nocti, the jellyfish mascot: controlled English with a calm, quiet voice
around it. Without a persona file, Nocti uses its plain built-in lines.

The other mascots have personas too. Each has its own voice in controlled English, one image of its theme and one
emoji at most in a post.

| File | Mascot | Voice | Emoji |
| --- | --- | --- | --- |
| `dist/aster.persona.md` | Aster, the mascot of Afterglow, the terminal | calm, dry and a little sleepy, with dusk and stars | ⭐ |
| `dist/tavi.persona.md` | Tavi, the mascot of Facet, the settings app | precise and helpful, with crystal and daylight | 💎 |
| `dist/cande.persona.md` | Cande, the mascot of Lambent, the desktop shell | warm and relaxed, with candle and lantern light | 🕯️ |
| `dist/vesper.persona.md` | Vesper, the mascot of Lanthorn, the display-manager greeter | warm, poised and quietly formal, with lantern and threshold | 🏮 |
| `dist/rhea.persona.md` | Rhea, the mascot of Stria, the systems programming language | crisp, methodical and brisk, with lanes and alignment | 〰️ |
| `dist/glim.persona.md` | Glim, the firefly mascot of phosphor-works | bright, quick and watchful, with firefly light | ✨ |
| `dist/wisp.persona.md` | Wisp, the will-o'-the-wisp mascot of phosphor-works | light, quiet and helpful, with flame and embers | 🔥 |

## The status line

While a session runs Nocti, `~/.local/state/nocti/line` holds one line for the owner's status line, such as
`nocti: work until 18:00, approves Sam until 26/11 14:07`. It is written at the start, at each change of the mode or the
approver, and again each 5 minutes, and removed when Nocti stops. `dist/nocti-statusline.sh` prints it while it is
fresh (10 minutes); in Claude Code's `~/.claude/settings.json`:

    "statusLine": {"type": "command", "command": "~/.local/bin/nocti-statusline.sh"}

or call it from the status line script you have. Another bot's line starts with its ID, in
`~/.local/state/ID/line`: give the ID to the script, as `nocti-statusline.sh phee`.

The script also records the usage of the bot's account from the JSON on its standard input (see
[The usage file](#the-usage-file)). It reads its standard input to the end, for 2 seconds at most. A status line
script of your own must therefore read the JSON first and give it to this script:

    input=$(cat)
    printf '%s' "$input" | ~/.local/bin/nocti-statusline.sh phee

## Permission prompts

With `NOCTI_RELAY=1`, Nocti declares Claude Code's permission relay: when the session asks to use a tool (Bash, Write,
Edit, ...), the prompt also comes to the owner's DMs as a card, with the tool, Claude Code's description and the call.
His ✅ or ❌ on it, or a reply `yes abcde` or `no abcde` with its id, in his DMs, answers it; the terminal's dialog stays
open, and the first answer counts. No one else's answer counts, the approver's neither, and an answer never reaches the
session. Discord keeps the owner's DMs, so a call that hits a secret rule of the outbound filter (a token, a key, a
secret value, an env line) is withheld from the card: answer it in the terminal. Off by default.

After Nocti hands the owner's answer to Claude Code, it tells Agent Fleet of Afterglow the new state of its pane. It
runs `aglow run agent-fleet report working`, or `report idle` for a deny. It does so only in a pane of Afterglow.

## Events

With the channel flag (below), each of these wakes the session as `<channel source="nocti" kind="..." ...>`. Another
bot's `source` is its ID.

| `kind` | When | Its attributes |
| --- | --- | --- |
| `message` | a message or real edit (`MESSAGE_UPDATE` with changed text) addressed to Nocti (a mention of it or of a role it answers to, a reply to Nocti, a DM) from the owner, someone he trusts or allowed, or an agent, within their weight, past the pre-harness | `author`, `author_id`, `channel`, `channel_name`, `message_id`, `reply_to`, `trust`, `heard`, `caution`, `let_through_by`, `attachments`, `reply`, `tone`, `mode` (away from home), `channel_kind` (`agents` in an agent channel), `edited` (`true` on an edit) |
| `draft` | the owner or the approver answered a draft | `draft`, `status` (`sent`, `not sent`), `by` (`owner`, `approver`), `channel`, `message_id`, `recovered` (`true` after a restart) |
| `queued` | a queued post went at its turn, or failed | `mark`, `status` (`sent`, `failed`), `channel`, `message_id` |
| `dm` | a stranger wrote to Nocti in DMs: their name, never their words | `author`, `author_id` |
| `reaction` | a reaction on one of Nocti's own posts by the owner, someone he trusts or an agent (in the agent channels, within its weight); never the owner's check mark or cross that answers a draft or a permission card | `author`, `author_id`, `trust`, `heard`, `emoji`, `meaning` (`seen`, `agree`, `done`, `working`, `no`, `unclear`: 👀 👍 ✅ ⏳ ❌ ❓, or a drawn emoji that the persona's `reactions` name, or whose name holds the word, as `phee_thumbsup`), `message_id`, `channel`, `channel_kind` |
| `verdict` | a verifier run of a task of the bot ended. The text has the count of the goals that are met, and each goal that is not met with its note. For `failed`, the text has the reason | `task`, `result` (`met`, `not met`, `failed`) |
| `answer` | the owner answered a question that the bot asked with `task_ask`. The text has the task, the question and the answer | `task`, `question` (its number) |
| `notice` | the pre-harness rejected a message, the owner changed trust or allow or ice, a mode or approver or tone changed or ran out, held posts released, or the gateway disconnected or recovered | `user`, `user_id`, `rule`, `trust`, `ice`, `mode`, `until`, `approver`, `tone`, `channel`, `held`, `gateway` (`disconnected`, `recovered`), `resumable`, `reason`, `code`, `resumed`, `downtime_ms` |
| `error` | the gateway stopped for good, `/nocti` could not register, or `NOCTI_PREHARNESS_RULES` failed to load | `rule` (`preharness-rules` on rule load failure) |

## `/nocti`

Each answer but `introduce`'s is seen by its asker alone. Another bot's command is its `NOCTI_COMMAND`, with the same
subcommands.

| Subcommand | Who | Does |
| --- | --- | --- |
| `/nocti help` | anyone | says how to reach Nocti (the persona's `help`) |
| `/nocti introduce` | anyone | answers in the channel with the agent card's link and first lines (`NOCTI_CARD`, above) |
| `/nocti trust user`, `untrust user` | the owner | their messages reach the session (30 an hour), or no longer |
| `/nocti allow user [time]` | the owner | for 2 hours, 1 day (the default), 7 days or for good, 10 an hour |
| `/nocti deny user` | the owner | takes their allow back |
| `/nocti agent user weight` | the owner | makes a bot an agent, heard in the agent channels, `weight` (1 to 100) messages an hour |
| `/nocti agent-remove user` | the owner | the bot is an agent no more |
| `/nocti allowed` | the owner | who is trusted and allowed, and until when, and the agents with their weight |
| `/nocti unfreeze user` | the owner | ends their ice now; their strikes stay |
| `/nocti admins role` | the owner | the role that the ice lines for a secret or abuse ping in this server |
| `/nocti mode mode [time]` | the owner | home, work or asleep (above) |
| `/nocti approver on user [time]`, `approver off` | the owner | someone whose DMs get each draft too (above) |
| `/nocti tone [channel] [tone]` | the owner | a channel's tone, playful or serious (above); alone, every channel's |

## The task list

Every `nocti` process of the user opens one task list, the SQLite file `~/.local/state/nocti-shared/tasks.db`
(`XDG_STATE_HOME`, folder 700, file 600, WAL mode). No other process is needed. `NOCTI_TASKS_DB` names another
file. Set it in the env file of every bot. Set it also in the environment of the command modes and hooks, because
a command mode reads no env file. A bot and a command with different values use different lists.

A task has an id (`T-41`), the request, the directory, the bot, the account, a state and its pull requests.

| State | Meaning |
| --- | --- |
| `open` | No bot has it. It can be for one bot only, and it can have a reason why it stays open |
| `claimed` | A bot took it |
| `working` | The bot works on it |
| `review` | Its pull requests wait for their checks or for a review |
| `done`, `failed` | It ended. A failed task has its reason |

- A claim is one change that only an open task takes, so of two bots that claim one task, one gets it.
- Every other change of a tool says what the task must be. A repeated call changes nothing and reports no error.
- Each change is one transaction, with its line of the event log when the state, the bot or the route changes. A
  crash leaves the task as it was before the change.
- `nocti tasks answer` answers one question with each call, and it is safe to repeat. The same answer again
  changes nothing. An answer for a question that is gone also changes nothing: the question has another answer, the
  task has no open question, or the task ended. Both say so, and the exit status is 0.
- For a task with more than one open question, name the question with `--question N`. Without the number, the
  command changes nothing there, and its exit status is 1. For a task with one open question, an answer with no
  number answers that question. A repeat after the bot asked a new question then answers the new question, so a
  view always gives the number.
- The file has a format number. A `nocti` that knows a newer format adds what is new at its first open, and keeps
  every row. A `nocti` that knows only an older format refuses the file, so all bots run one version of `nocti`.
- Only `nocti` writes the file, by convention. Any process of the user can write it, as for every file of the user.
- The file holds the requests and the reports. `nocti` logs what ran or failed, never what was said.

A session uses the list through these tools. They are the same for Claude Code and Antigravity.

| Tool | What it does |
| --- | --- |
| `task_open(request, directory, origin, prs)` | opens a task for a request that came to the bot directly (a mention, a reply, a prompt typed in its pane) and claims it |
| `task_claim(task, directory)` | claims an open task for the bot |
| `task_update(task, state, progress, prs, directory)` | sets the state (`working` or `review`), a short progress line, the pull requests or the directory of a task that the bot has |
| `task_finish(task, result, reason)` | ends a task that the bot has as `done` or `failed` |
| `task_report(task, text)` | keeps the report of a task that the bot has, 16000 bytes at most. A task has one report |
| `task_goal(task, goals, verify)` | sets the goals of a task that the bot has: 1 to 10 goals of 500 bytes at most. New goals replace the goals that there are. `verify` is optional: `true` opts the task in to the verifier, and `false` takes it out |
| `task_ask(task, question, options)` | asks the owner a question about a task that the bot has, and returns at once. A question has 2000 bytes at most. `options` is optional: 8 answers to choose from at most, each of 200 bytes at most |

A bot that asks does not wait and does not guess. It goes on with the steps that need no answer. The owner answers
with `nocti tasks answer`, or in a view that runs that command. The answer reaches the session of the bot as an
event of the kind `answer` in 5 seconds or less. It is a channel event for Claude Code, and an event of
`discord_next` for Antigravity (see [Events](#events)). The bot that has the task gets it. With no session, the
answer waits for the next session of the bot. A session that ends while it gets the answer gets it again.

After a write, `nocti` runs `aglow run agent-fleet refresh`, so that Agent Fleet of Afterglow reads the list again.
It ignores a failure. A bot does not wait for the command. A command mode waits for it, for 5 seconds at most.
`NOCTI_FLEET_REFRESH=0` turns the call off, in the env file for a bot and in the environment for a command mode.

A bot in a pane of Afterglow also sets the header fields of its pane: `agent_x_account`, and `agent_x_route` and
`agent_x_task` for the task that it has. It sets them at the start of its session, at a claim and at the end of a
task. [The bots in Afterglow](AFTERGLOW.md#header-fields-of-a-pane) gives the values.

### The directory of a task

Every task names its directory. Before a bot claims a task, the directory must pass this check:

1. It is inside the folder that holds the repositories. When a `.nocti-umbrella.json` manifest sits above the
   directory (outside any Git checkout or `.worktrees` subtree), task tools use that umbrella manifest first.
   Otherwise they use `NOCTI_WORK_ROOT`, else the `work-root` setting of the list, else the nearest folder above
   the directory that holds `workspace/workspace.repos`. The folder of a change set (`.worktrees/SET`) is never
   that folder.
2. It is a worktree of a change set (`.worktrees/SET/REPO`), for work in one repository, or the `workspace`
   checkout, for work across repositories or on the tooling. The main checkout of another repository fails, because
   every session shares it.
3. Its checkout has `.claude/settings.json` for Claude Code, or `.agents/` for Antigravity.

A task that fails the check stays open, and its reason says why (`no .claude setup`). Any umbrella directory
containing repositories can hold a `.nocti-umbrella.json` manifest (outside any Git checkout or `.worktrees` subtree)
with `work_policy` (`worktree-only`, `git-repo`, or `any-dir`), `worktree_dir`, `allowed_top_checkouts`, and an optional
`check_hook` executable. `nocti check DIR AGENT` runs the same check from a shell, with `claude` or `agy` as `AGENT`.
Its exit status is 0 when the directory passes, and 1 with the reason when it does not. It prints a line with `✓` for
each part that passes, then the last line: `ok: CHECKOUT (KIND)`, or the reason of the part that fails.

`--bot ID` also checks the bot `ID` of the list. The check fails when the list does not know the bot. For a Claude
bot, it also fails when `CLAUDE_CONFIG_DIR` of the command is not the configuration directory that the list
recorded for the bot. A line with `▲` is a warning, and the check still passes:

| Warning | When |
| --- | --- |
| `no CLAUDE_CONFIG_DIR of ID is known before its first session` | the list has no configuration directory of the bot yet |
| `ACCOUNT 7d at 88%, stop at 95%` | a usage window of the bot is at 80% or more |
| `ID cools down until HH:MM` or `ID cools down until DAY HH:MM` | the bot is in a cooldown |

`--color` adds the colors of a terminal: a green `✓`, a yellow `▲`, a muted last line, or a red reason. The text
stays the same.

### `nocti tasks`

`nocti tasks` reads and changes the list from a shell. It reads no env file and needs no bot.

| Command | What it does |
| --- | --- |
| `nocti tasks list [--all\|--active\|--today]` | lists the tasks, one to a line: the active ones (the default), all, or those that ended today |
| `nocti tasks show T-N [--width N] [--color]` | shows one task with its request, goals, verdicts, questions, report and events (see below) |
| `nocti tasks goal T-N TEXT...` | adds one goal of 500 bytes at most to the task, which has 10 goals at most. A longer goal or an eleventh goal is an error. The options stand before the text. New goals have no verdict, so the verdicts of the other goals go too |
| `nocti tasks verify T-N [on\|off]` | `on` opts the task in to the verifier, and `off` takes it out. With no word, it runs the verifier now and waits for it (see [The verifier](#the-verifier)) |
| `nocti tasks add [--dir DIR] [--umbrella NAME] [--bot BOT] [--big\|--small] [--verify] REQUEST...` | opens a task. The options stand before the request: after its first word, every word is text |
| `nocti tasks worker T-N [--pane ID] [--session NAME] [--state STATE] [--reason TEXT]` | records the worker pane, mux session, spawn state or reason for an active task |
| `nocti tasks worker T-N --release [--bot ID] [--state pending\|failed] [--reason TEXT]` | releases an active `spawning` lease on `T-N` to `pending` (the default) or `failed`. Changes nothing when `T-N` is not open and `spawning`, or belongs to another bot than `--bot ID` |
| `nocti tasks worker --pane ID --state exited [--reason TEXT]` | marks every active worker task on pane `ID` as `exited` and frees its worker slot |
| `nocti tasks route T-N big\|small` | sets the size. An open task loses its bot, so that its route is decided again |
| `nocti tasks give T-N BOT` | gives the task to a bot. It is open again, for that bot only |
| `nocti tasks cancel T-N` | ends the task as failed, with the reason `canceled` |
| `nocti tasks answer T-N [--question N] TEXT...` | answers the open question of the task, or the question with the number `N`. A task with more than one open question needs the number. After `--`, every word is text |
| `nocti tasks needs` | lists what waits for the owner (below) |
| `nocti tasks set [KEY [VALUE]]` | shows or sets a setting of the list |

`--json` prints JSON in place of text, and `--db FILE` names another list. Give both before the text of `add` and
`answer`.

`nocti tasks show` takes two options for a pager such as `less -R`:

| Option | Effect |
| --- | --- |
| `--width N` | The width of the terminal, 20 to 1000 cells. At 88 cells or more, the goals and the verifier stand in a right column beside the fields and the events. Each column wraps its text inside its half of the width, less a gap of 4 cells. Below 88 cells, the text is one column, as without the option, and each line wraps inside the width |
| `--color` | Adds the colors of a terminal: muted labels, the task ID in bold, the state and each verdict in its color |

With `--color` or `--width`, a control character in the text of the task prints as a space.

With `--json`, `nocti tasks answer` prints `task`, `result`, `reason` and `question`. The `result` is `answered`,
`repeat` or `gone`, and `question` is null for `gone`.

| Setting | Default | Value |
| --- | --- | --- |
| `usage-stop` | `95` | 0 to 100: a bot at this percentage of a usage window gets no new task |
| `slot-ask` | `on` | `on` or `off`: the router reports a build slot that one run holds over 15 minutes (see [The slot watcher](#the-slot-watcher)) |
| `work-root` | found at a bot's first session | the folder that holds the repositories, for `nocti status` and for the directory check of a claim when no `.nocti-umbrella.json` sits above the directory and `NOCTI_WORK_ROOT` is not set |
| `auto-spawn` | `on` | `on` or `off`: let `nocti fleet dispatch-ready` lease open tasks for fresh worker tabs |
| `max-workers` | `2` | 1 to 8: the most auto-spawned workers that run at once |

### What waits for the owner

`nocti tasks needs` lists what waits for the owner, the oldest first. `nocti tasks needs --json` prints the same as a
list of items for a view, and `nocti status --json` has that list as `needs`.

| `kind` | What | More keys |
| --- | --- | --- |
| `question` | an open question of a task that did not end | `question` (its number), `options`, `answer_argv` |
| `slot` | a build slot that one run holds over 15 minutes | `slot` (its number), `key` |
| `ask` | a call that a rule of the ask hook stopped (see [The ask rules](#the-ask-rules)) | `reason`, `command` (300 bytes at most), `session`, `call`, `agent`, `directory` |
| `verify` | a task with 3 verifier runs in a row with a goal not met (see [The verifier](#the-verifier)) | `streak`, `reason`, `request`, `not_met` (a list of `goal`, `text` and `note`) |

Every item has `kind`, `bot`, `task` (such as `T-4`, or null), `text` (one line), `since` (a Unix time) and
`actions`. An action has a `label` and an `argv`. The `argv` is the command line that does the action, as a list of
words for a start with no shell. Its first word is `nocti`.

- A question has one action for each option, such as
  `["nocti", "tasks", "answer", "T-4", "--question", "7", "--", "main"]`. For an answer in other words, add the words
  to `answer_argv`.
- The `bot` of a `question` item is the bot that has the task now. For a task with no bot, it is the bot that
  asked.
- The `task` of a `slot` item and of an `ask` item is the task that the bot has now.
- An `ask` item has the `session` of its client and the `call` (the `tool_use_id` of the client, or an empty
  text). They name the same call in the view of the client's requests. Its `agent` is the `agent_id` of the
  subagent that made the call, or an empty text for the main agent.
- A `verify` item has one action, `["nocti", "tasks", "show", "T-4"]`. Its `text` and its `reason` name each
  goal that is not met, with the note of the verifier.
- A `slot` item and an `ask` item have no action. The owner frees a slot with `workspace/tools/run-slot --free N`,
  and answers a stopped call in the prompt of the client.

### The card of a task

`nocti tasks list --json`, `nocti tasks show T-N --json` and the tasks of `nocti status --json` give each task with
these keys for a card of a view, besides the keys of the task:

| Key | Value |
| --- | --- |
| `report_sent`, `report_at` | whether the task has a report, and when the bot wrote it (a Unix time, or 0) |
| `goals_total`, `goals_met` | the count of the goals, and of those with the verdict `met`. After a failed check, the verdicts are those of the last run that gave a verdict, so read `verify_state` first |
| `verify` | whether the task opted in to the verifier |
| `verify_state` | the result of the last verifier run: `met`, `not met`, `failed` (the check gave no valid verdict), or an empty text before a run |
| `verify_line` | one line for the card: `3/3 goals met · nocti did the work`, `check failed: REASON`, or an empty text before a run |
| `verify_reason`, `verify_bot`, `verify_at`, `verify_run` | why a check failed, the bot whose account ran the last run, when it ended, and its name |
| `not_met_streak`, `needs_owner` | the count of the runs in a row with a goal not met, and whether the task waits for the owner |

### `nocti status`

`nocti status` prints the state of the bots as text. `--json` prints the same as JSON. It works over ssh:
`ssh desk nocti status`. Each part has a label, and its lines follow the label:

    bots      ● nocti  T-41  working    claude-1  5h 34% · 7d 62%  2m ago
              ▲ phee   T-42  needs you  claude-2  5h 41% · 7d 88%  1m ago
              ◆ tavi   running · qwen3-route:8b · 3 routed today
    tasks     3 active · 2 open · 9 done today
    slots     1 aster 11m idle 6m · 2 phee 4m
              waits: nocti 1m
    pr waits  packaging#18 6/9 · engine-libs#70 merged
    sessions  nocti, phee, aster · oldest up 3h 12m
    windows   1 · shows nocti, aster · phee hidden at 14:02

| Part | Lines |
| --- | --- |
| `bots` | One line for each bot: a mark, the task, its state, the account, and the usage windows with their age. The age is that of the five-hour window, or of the seven-day window when that is the only reading. The marks are `●` works, `▲` needs you, `◔` waits for checks or a review, `○` idle or no session and `✕` cooldown. A router has `◆`, its model and the tasks that it opened today |
| `tasks` | the counts, then each open task with why it stays open |
| `slots` | each build slot with its holder, its time and an idle time from 6 minutes, then the runs that wait |
| `pr waits` | each pull request of `pr-wait` with its checks, or its result |
| `sessions`, `windows` | the mux sessions of Afterglow and the oldest, then the count of windows, the sessions that they show, and when the others were hidden |
| `systems` | registered local or remote machines, shown when the list holds at least one system |
| `needs you` | what waits for the owner, when something does |
| `notices` | the 5 newest notices |

| Part | Source |
| --- | --- |
| Bots, tasks, notices, what waits for the owner | the task list |
| Whether a session runs a bot | the lock `~/.local/state/ID/ID.lock`, read from `/proc/locks`. The command takes no lock. Only Linux has that file: on another system every bot shows `no session` |
| Usage windows | each bot's `usage.json` (below) |
| Slots and waiters | `workspace/tools/run-slot --status --json` |
| PR waits | `workspace/tools/pr-wait --status --json` |
| Sessions and windows | `afterglow mux ls --json` |

The two tools of the workspace repository are under the `work-root` setting, or under `--root DIR`. A source that
gives no answer in 5 seconds shows as `unknown`.

### `nocti fleet`

`nocti fleet` prints the same facts as JSON rows for Agent Fleet of Afterglow, and for the `bots` package. It reads
no env file and needs no bot.

| Command | For |
| --- | --- |
| `nocti fleet lead` | The LEAD section of the sidebar (`sections`): the card of the router |
| `nocti fleet bots` | The BOTS section of the sidebar: one card for each bot |
| `nocti fleet open-tasks` | The TASKS section of the sidebar: the open tasks |
| `nocti fleet topbar` | The top bar items (`topbar_items`) |
| `nocti fleet needs` | The "Needs you" tab (`needs_command`) |
| `nocti fleet panel`, `nocti fleet tasks [--all\|--active\|--today\|--id T-N]`, `nocti fleet spawn` | The `bots` package |

`--db FILE` and `--root DIR` work as for `nocti status`. Each command starts only the tools that its rows need, and
it stops a tool after 2 seconds, because Agent Fleet stops a command after 5 seconds.
[The bots in Afterglow](AFTERGLOW.md) gives the rows, the package and the configuration of Afterglow.
`dist/afterglow.config.sample.json` is a sample of that configuration.

### Local IPC mailbox

Bots exchange short messages on the local machine through `<stateRoot>/ipc`. The default `<stateRoot>` is
`$XDG_STATE_HOME/phosphor-bots`, or `$HOME/.local/state/phosphor-bots`. `NOCTI_IPC_DIR` or `--ipc-dir DIR` names
another directory.

Each recipient bot has one JSONL file (`<dir>/<bot>.jsonl`), one ack file (`<dir>/<bot>.ack`), and one lock file
(`<dir>/<bot>.lock`). Writes take an exclusive `flock`, call `fsync`, and compact at 256 messages by atomic rename.
Readers take a shared `flock` and skip any corrupt or truncated line safely.

Live bot sessions register under `<dir>/peers/<bot>.json` when they activate and remove their record on clean
shutdown. On Linux, `nocti mail peers` checks `/proc/<pid>/stat` start time to reject dead or reused PIDs. On other
POSIX systems, it checks process existence with `kill(pid, 0)`.

| Command | What it does |
| --- | --- |
| `nocti mail send --from BOT --to BOT [--kind KIND] [--task T-N] [--ipc-dir DIR] [--json] [--] TEXT...` | appends one message to `<to>.jsonl` with a monotonic sequence number |
| `nocti mail read --bot BOT [--after SEQ \| --unread] [--ack SEQ] [--limit N] [--ipc-dir DIR] [--json]` | reads messages for `BOT` and optionally advances `<bot>.ack` monotonically |
| `nocti mail peers [--ipc-dir DIR] [--json]` | lists live peer sessions and prunes dead peer files |
| `nocti mail register --bot BOT [--pid PID] [--task T-N] [--cwd DIR] [--ipc-dir DIR] [--json]` | writes a peer record for `BOT` |

Active sessions and activated workers can call `mail_send`, `mail_read` and `mail_peers`. Passive sessions get a
refusal.

### Remote systems

The shared task database stores registered machines in the `systems` table (schema version 7). Each record holds these
fields:

| Field | Values and limits |
| --- | --- |
| `name` | 1 to 64 lowercase letters, digits, `.`, `_` or `-`, starting with a letter or digit |
| `host` | 1 to 253 visible ASCII characters with no spaces |
| `kind` | `desktop`, `laptop`, `server`, `gpu-builder`, `arm64` or `other` |
| `arch`, `gpu` | optional hardware summary (64 and 128 bytes at most) |
| `slots` | whole number from 1 to 64 |
| `tags` | up to 16 clean non-empty strings (64 bytes each) |
| `status` | `online`, `offline` or `busy` |
| `notes` | optional short text (512 bytes at most) |

| Command | What it does |
| --- | --- |
| `nocti systems [list [--kind TYPE] [--json] [--db FILE]]` | lists registered systems, optionally filtered by machine kind |
| `nocti systems add NAME --host HOST --kind TYPE [--arch ARCH] [--gpu GPU] [--slots N] [--tag TAG] [--tags LIST] [--status STATUS] [--notes TEXT] [--db FILE] [--json]` | registers or updates a system in one transaction |
| `nocti systems status NAME online\|offline\|busy [--notes TEXT] [--db FILE] [--json]` | updates the status and optional notes of a system |
| `nocti systems remove NAME [--db FILE] [--json]` | removes a system record from the database |

`nocti status` prints a `systems` block when systems exist. `nocti fleet panel` includes sanitized `systems` entries
with no secrets.

## The verifier

The verifier is a second reader of a task. It checks each goal of the task against the work, and gives a verdict for
each goal: `met` or `not met`. It is opt-in for each task: `nocti tasks add --verify`, `nocti tasks verify T-N on`,
or `task_goal` with `verify`.

A bot sets the goals with `task_goal` and writes its report with `task_report`. A task has one report, and a new
text replaces it. Then the `nocti` process of that bot starts one verifier run, 5 seconds later or less. The result
reaches the session of the bot as an event of the kind `verdict` (see [Events](#events)). A new report text, or new
goals, start a new run, also when they come while a run goes on. A run writes no result when the goals changed
since its start. `nocti tasks verify T-N` starts a run from a shell, with or without a report.

The verifier is always Claude Code in print mode. One run is this command, in the directory of the task, with the
prompt on its standard input:

    claude --print --permission-mode dontAsk --strict-mcp-config --mcp-config '{"mcpServers":{}}' \
        --tools Read,Grep,Glob --allowedTools Read Grep Glob \
        --setting-sources user --output-format text --no-session-persistence [--model MODEL]

| Part | Why |
| --- | --- |
| `--strict-mcp-config` with a configuration that names no server | no MCP server and no connector of the account loads |
| `--tools` | only these three built-in tools exist in the run. They read files, and none starts a program. So the verifier can call no tool that starts a program, and nothing rests on how Claude Code matches a command with a rule |
| `--permission-mode dontAsk` with `--allowedTools` | a call that the list does not allow is refused, with no prompt |
| `--setting-sources user` | the settings of the checkout do not apply. The work can change those files, and an allow rule there would widen the list |
| `CLAUDE_CONFIG_DIR` | the run uses the login of the bot that verifies |
| `--model MODEL` | the model of the role `verifier` in `NOCTI_MODELS` of the bot that verifies. Without one, the default model of that account |

The user settings, hooks and plugins of that configuration directory apply to the run. No allow rule there gives
the run a tool that `--tools` does not name.

### The evidence

The verifier cannot run `git` or `gh`. So `nocti` reads the history and the pull requests of the task before the
run. It gives the output to the verifier on the prompt, after the report. `nocti` starts these commands in the
directory of the task, each as a list of arguments with no shell:

| Command | What it gives | Bytes at most |
| --- | --- | --- |
| `git rev-parse --abbrev-ref origin/HEAD` | the base of the branch for the commands below, such as `origin/main`. With no answer, `origin/main` | not on the prompt |
| `git config --get remote.origin.url` | the owner of the repository on GitHub, for the address of a pull request | not on the prompt |
| `git rev-parse --verify --end-of-options HEAD` | the commit of the checkout | 256 |
| `git log --no-color --no-ext-diff --no-textconv --no-show-signature --no-decorate --date=short --format='%H %ad %s' -n 100 --end-of-options BASE..HEAD --` | the commits of the branch, the newest 100 at most | 16384 |
| `git diff --no-color --no-ext-diff --no-textconv --submodule=short --stat=200 --end-of-options BASE...HEAD --` | the changed files of the branch | 16384 |
| `git diff --no-color --no-ext-diff --no-textconv --submodule=short --end-of-options BASE...HEAD --` | the changes of the branch | 98304 |
| `gh pr view ADDRESS --json state,isDraft,mergedAt,headRefOid,headRefName,baseRefName,additions,deletions,changedFiles,title,url,statusCheckRollup` | the state, the head commit and the checks of one pull request of the task | 12288 for each |
| `gh pr view ADDRESS --json body` | the body of that pull request | 6144 for each |

The list of the pull requests that are not read has 2048 bytes at most. The caps sum to about 220 KiB, so the
whole evidence is under 232 KiB with the lines of its sections.

- Each `git` command starts with
  `git --no-pager -c core.fsmonitor=false -c core.hooksPath=/dev/null -c log.showSignature=false -c gpg.program=false`.
- The checkout is the work of the bot, so its configuration counts as text of the bot. The options keep git from
  each program that the configuration or the attributes of the checkout can name. They turn off the pager, the
  hooks, an external diff, a text conversion, the check of a signature, and a diff inside a submodule.
- No command has `--output`, and no command writes a file. `GIT_NO_LAZY_FETCH=1` keeps git from a fetch of
  objects that a partial clone lacks.
- `ADDRESS` is `https://github.com/OWNER/REPO/pull/N`. For a pull request `REPO#N` of the task, the owner is the
  owner of the checkout. A task can also name a pull request with its address. Another text is not read, and the
  prompt says so.
- `nocti` reads the first 5 pull requests of a task. A pull request after the fifth is not read, and the prompt
  names it.
- A command has 30 seconds. Its environment is that of the `nocti` process without its `GIT_` variables, with
  `GIT_TERMINAL_PROMPT=0`, `GIT_OPTIONAL_LOCKS=0`, `GIT_NO_LAZY_FETCH=1`, `GH_PROMPT_DISABLED=1`,
  `GH_NO_UPDATE_NOTIFIER=1` and `NO_COLOR=1`. So `gh` uses the login of the session that runs the bot.
- `PATH` keeps only its absolute folders, for these commands and for the run of `claude`. A relative folder would
  name files of the checkout of the task.
- Output past the limit of a command is cut, and its section says so. The log has the newest 100 commits, and its
  title says so. A command that fails, that does not start or that takes too long gives a line that says so. A
  task with no pull request has a line that says so.
- Each section of the evidence starts and ends with a line that has a random mark of the run. The prompt names
  that mark before the text of the task. So a text of the report that looks like a section, or like its end, is no
  evidence.
- The title of a pull request says whether it is of the repository of the checkout. Such a pull request counts
  only when its head commit is the commit of the checkout or a commit of the branch. A task of a change set also
  has pull requests of other repositories. The checkout cannot name their head commits, and the prompt says so.
- The prompt tells the verifier that it cannot run commands.
- A goal that the files and the evidence cannot decide is `not met`, with that reason. Its verdict is never `met`.
- `nocti` writes no file for the evidence, in the directory of the task or elsewhere.

### The environment of a run

The run of `claude` gets the environment of the `nocti` process, without these variables:

| Names | Whose |
| --- | --- |
| names that start with `CLAUDE` or `ANTHROPIC` | the session that started the `nocti` process |
| names that start with `NOCTI_` or `DISCORD` | the bots |
| names that start with `AFTERGLOW_` | Afterglow |
| names that hold `TOKEN` | every program |

The verifier starts no program. The hooks of the configuration directory of the bot that verifies are the only
programs of the run, and they get this environment.

### The account of a run

The account of the run is never the account that did the work:

| The task is of | The verifier runs on |
| --- | --- |
| a Claude bot | another Claude bot, with another `NOCTI_ACCOUNT` and another configuration directory |
| an Antigravity bot, or no bot | a Claude bot |

- Of more than one such bot, the one with the lower seven-day usage runs it. A bot with no reading comes last.
- A bot that names its roles in `NOCTI_TASK_ROLES` without `verifier` runs none. A bot that names no roles can.
- A bot in a cooldown runs none, and a bot with no `NOCTI_ACCOUNT` runs none.
- A bot whose five-hour or seven-day usage is at the `usage-stop` setting of the list runs none.
- The task of a Claude bot with no `NOCTI_ACCOUNT` gets no verifier, because no account can be told from its own.
- The task list knows the configuration directory of a Claude bot from its last session. It is
  `NOCTI_CLAUDE_CONFIG_DIR` of the bot's env file, else the `CLAUDE_CONFIG_DIR` of that session, else the default
  directory of Claude Code. Claude Code gives its `CLAUDE_CONFIG_DIR` to each MCP server that it starts, so `nocti`
  has it without `NOCTI_CLAUDE_CONFIG_DIR`. That key is the explicit setting. A bot that had no session since this
  version of `nocti` has no known directory, and runs none.
- When no bot can run it, the check fails with the reason.

### The result of a run

The verifier ends its answer with one JSON object. It has the mark of the run as `run`, and one entry for each
goal:

    {"run": "MARK", "goals": [{"goal": 1, "verdict": "met", "note": "the build log has no warning"},
                              {"goal": 2, "verdict": "not met", "note": "no test covers the parser"}]}

The mark is 16 random hexadecimal digits that `nocti` makes for each run. The prompt gives it after the report and the
evidence. So an object of this form that the report, the evidence or a file holds is no verdict, also when the
verifier repeats it.

`nocti` reads the last such object of the output, so text around it does not matter. An object inside another
object does not count. It also reads the exit status.
A run counts only with the exit status 0 and one entry for each goal, each with `met` or `not met`. Every other run
is a failed check, with its reason:

- no bot can verify
- the task has no directory
- the run took more than 15 minutes, or did not start
- the exit status is not 0
- the output has no such JSON object with the mark of the run
- the output is longer than a megabyte
- a goal is missing, named two times or not of the task, or a verdict is another word

A failed check is never `met`. It changes no verdict of a goal, and it does not count as a run with a goal not met.
It starts no new run by itself. To start one, send a new report text or run `nocti tasks verify T-N`.

A run that the end of the bot's session stops is no check. `nocti` writes nothing for it, and the next session of
the bot starts the run again. The `claude` process of a run ends with the `nocti` process that started it.

After three runs in a row with a goal not met, the task waits for the owner. It is a `verify` item of
`nocti tasks needs`, with the goals that are not met and the notes of the verifier. A run with every goal met ends
the row. New goals end it too, and so do `nocti tasks verify T-N off` and `nocti tasks give`, because the
verdicts were of the work of the bot before. The verifier also checks the report of a
task that its bot ended as `done`, so such a task can wait for the owner too.

`nocti tasks verify T-N` prints the result, and `--json` prints `task`, `result` (`met`, `not met` or `failed`),
`reason`, `verifier`, `run`, `met`, `total`, `not_met_streak` and `needs_owner`. Its exit status is 0 when every
goal is met, and 1 when not.

## Usage, cooldowns and accounts

Each bot has one AI account. `NOCTI_ACCOUNT` in its env file names the account, and the bot gives that name to the
task list with each claim. `NOCTI_TASK_ROLES` names the roles that the bot takes (`lead`, `worker`, `reviewer`,
`verifier`), and `NOCTI_MODELS` the model of each role, as `role=model`. The role `verifier` and its model are
for the runs of [the verifier](#the-verifier) on the account of the bot.

### The usage file

`~/.local/state/ID/usage.json` holds the last reading of each usage window of the bot's account, and of the context
window of its last session. `nocti usage record --bot ID` reads the status line JSON of Claude Code on its standard
input and writes the file. `dist/nocti-statusline.sh` calls it with the JSON that the script gets (see
[The status line](#the-status-line)). It writes the file for a new value, and each minute for the age of the reading.

- Claude Code gives `rate_limits.five_hour` and `rate_limits.seven_day` only to a running session of a subscription
  account, after its first answer. Each window can be absent. A window that the JSON lacks keeps its last reading
  with the time of that reading.
- A reading is `unknown` when its window reset since, or when it is too old: 5 hours for the five-hour window, 24
  hours for the seven-day window, 10 minutes for the context.
- `nocti usage show --bot ID [--db FILE]` prints the windows with their age and a pacing line when pacing is not
  `normal`. `--json` adds the `pacing` object.
- For Antigravity, `agy usage --json | nocti usage record --bot ID --agy` writes the file, and
  `dist/nocti-agy-stop.sh` runs it at the end of a turn. The reader takes Claude Code's `rate_limits`, a list
  under `quotas`, `limits`, or `windows`, or model groups under `command.data.groups[].buckets[]` (or top-level
  `groups`). Each entry has a window name, `used_percentage` or `remaining_fraction`, and `resets_at` or
  `reset_time`. Across model groups, each window keeps the highest used percentage. Another form records nothing.

### Dynamic pacing

Nocti computes a `pacing` object (`level`, `max_subagents`, `reason`) for each bot from known usage readings, cooldown
state, and build slots.

| `level` | `max_subagents` | Trigger |
| --- | --- | --- |
| `pause` | `0` | Cooldown is active, five-hour or seven-day quota reaches 90%, or context reaches 85% |
| `slow` | `1` | Five-hour or seven-day quota reaches 75%, context reaches 65%, or all build slots are held |
| `normal` | `3` | Every known reading stays below those thresholds |

`nocti usage show --bot ID [--db FILE]` computes pacing from usage readings and cooldown state without build slots.
`nocti status` and `nocti fleet` also include build-slot occupancy in `pacing`. Plain `nocti status` and
`nocti usage show` print a pacing note when `level` is not `normal`. Stale or missing readings do not raise the pacing
level.

### Cooldowns

A rate-limit error of a session starts a cooldown for its bot. `nocti cooldown --bot ID` is the command of a
`StopFailure` hook with the matcher `rate_limit`. The cooldown ends when the full window of the usage file resets (a
window at 90% or more, the later one of two). Without such a window it ends at the reset of the five-hour window,
or else after `--seconds N` (3600 by default, 60 to 604800). An `unknown` reading decides nothing. The task list
keeps the end of the cooldown and one notice.

The provider can reset a window before its time. So the cooldown ends early when the account answers again:

- The session calls a tool of the bot (a task tool or a Discord tool). Only a model that answers calls a tool. A
  call that is refused, because another session holds the bot, does not count. A `nocti` process that runs is no
  evidence, because it also runs while the account is at its limit.
- `nocti usage record` gets another percentage from a session than that session gave before, and no known window is at
  90% or more. The same percentage again is no evidence, because the status line of an idle session repeats its last
  answer. The usage file keeps the last percentages of each session (`session_id`) for this, and its windows are
  those of the session with the newest answer. The reset time decides nothing, because an early reset can keep it.
  `--db FILE` names another task list.

Evidence of the first 5 minutes after the rate-limit error does not count. An answer that began before the error can
still make tool calls in that time. Another rate-limit error starts the cooldown and the 5 minutes again. An idle bot
with no new reading stays in its cooldown until the end. `nocti cooldown --bot ID --clear` ends the cooldown at once.

Each view shows the end with its day when that is not today: `cooldown until Sat 11:00`.

### One configuration directory for each Claude bot

By default, every Claude Code session of the user reads `~/.claude.json`, so every session loads every bot and uses
one login. To tie a bot to its account, give each Claude bot a configuration directory of its own. Do these steps
for each bot, here Phee:

1. Make the directory:

       install -d -m 700 ~/.claude-phee

2. Log in with the bot's account:

       CLAUDE_CONFIG_DIR=~/.claude-phee claude auth login

3. Write `~/.claude-phee/mcp.json` with only the bot's own MCP server:

       {"mcpServers": {"phee": {"command": "/home/USER/.local/bin/nocti", "args": ["--bot", "phee"]}}}

   Write the full path of `nocti` in place of `/home/USER/.local/bin/nocti`.
   The connectors of the account on claude.ai follow the login into every directory. Step 9 starts the session
   with `--strict-mcp-config`, so that it loads this file and nothing else.

4. Write `~/.claude-phee/settings.json`. It names the bot for the build slots and the shared memory directory, and
   it sets the status line and the hooks:

       {
         "env": {"RUN_SLOT_HOLDER": "phee"},
         "autoMemoryDirectory": "~/.claude/projects/PROJECT/memory",
         "statusLine": {"type": "command", "command": "~/.local/bin/nocti-statusline.sh phee"},
         "hooks": {
           "PreToolUse": [{"matcher": "Bash", "hooks": [{"type": "command", "command": "~/.local/bin/nocti ask-hook --bot phee"}]}],
           "PostToolUse": [{"matcher": "Bash", "hooks": [{"type": "command", "command": "~/.local/bin/nocti ask-hook --bot phee"}]}],
           "PostToolUseFailure": [{"matcher": "Bash", "hooks": [{"type": "command", "command": "~/.local/bin/nocti ask-hook --bot phee"}]}],
           "Stop": [{"hooks": [{"type": "command", "command": "~/.local/bin/nocti ask-hook --bot phee"}]}],
           "SubagentStop": [{"hooks": [{"type": "command", "command": "~/.local/bin/nocti ask-hook --bot phee"}]}],
           "SessionEnd": [{"hooks": [{"type": "command", "command": "~/.local/bin/nocti ask-hook --bot phee"}]}],
           "StopFailure": [{"matcher": "rate_limit", "hooks": [{"type": "command", "command": "~/.local/bin/nocti cooldown --bot phee"}]}]
         }
       }

   In place of `PROJECT`, write the folder of the project under `~/.claude/projects/` whose memory the bots share.

5. Add the directory as a line of the list file `phosphor-works/claude-config-dirs` in `$XDG_CONFIG_HOME`
   (`~/.config` without it). The list has one path on each line, absolute or with a leading `~/`:

       mkdir -p ~/.config/phosphor-works
       echo '~/.claude-phee' >> ~/.config/phosphor-works/claude-config-dirs

6. Run `tools/setup` of the workspace repository:

       ~/Projects/phosphor-works/workspace/tools/setup

   It registers the plugin marketplace and installs the plugins in the default configuration directory and in
   each directory of the list. It names and skips a path that is not a directory.

7. In `~/.config/phee/phee.env`, set `NOCTI_ACCOUNT` to the name of the account, such as `claude-2`.
8. Optional: in the same file, set `NOCTI_CLAUDE_CONFIG_DIR` to the absolute path of the directory. Without the
   key, `nocti` takes the `CLAUDE_CONFIG_DIR` of the session that starts it. The verifier uses the directory to run
   on this account for the tasks of the other bots.
9. Start the bot's sessions with the directory and only its own server:

       CLAUDE_CONFIG_DIR=~/.claude-phee claude --mcp-config ~/.claude-phee/mcp.json \
           --dangerously-load-development-channels server:phee --strict-mcp-config

   `--mcp-config` and `--dangerously-load-development-channels` each take a list. Put `--strict-mcp-config` last,
   so that a first prompt after the command is not one more entry of a list.

   A new directory starts its sessions in auto mode. Set the permission mode that you want in its `settings.json`.

What a bot's directory holds of its own, and what it shares with the other directories:

| Item | Own or shared |
| --- | --- |
| The login (`.credentials.json`, and the account in `.claude.json`) | Own |
| `.claude.json` (the trust of each project, the MCP state of each project) | Own |
| `settings.json` with its hooks, status line and `env` | Own |
| The plugins and their marketplaces, `skills/` | Own: `tools/setup` registers the marketplace and installs the plugins in each directory of its list `phosphor-works/claude-config-dirs` |
| Transcripts, history, sessions and the usage limits | Own |
| The connectors of the account on claude.ai | They follow the login, not the directory. `--strict-mcp-config` keeps them out of a session |
| The `.claude/settings.json` and the `.mcp.json` of a project | Shared: they are files of the project. `--strict-mcp-config` keeps the servers of `.mcp.json` out of a bot's session |
| The memory | Own by default (under `projects/`). Shared only through `autoMemoryDirectory` |

## The ask rules

A rule can make a bot ask the owner before a call. `nocti ask-hook` is the command of a `PreToolUse` hook on `Bash`
(step 4 above). It reads the call on its standard input. For a call that a rule matches, it answers `ask` with the
reason of the rule. Claude Code then shows its permission prompt with that reason, in the terminal and, with
`NOCTI_RELAY=1`, on the relay card. For every other call it prints nothing, and the settings of Claude Code decide.
A rule never allows a call.

| Default rule | Asks for | Does not ask for |
| --- | --- | --- |
| A tag | `git tag NAME` with any option that makes or deletes a tag, `git push` of a tag (`--tags`, `refs/tags/`, `vX.Y.Z`) | `git tag` with no name, `-l`, `--list`, `--contains` and the other options that only list |
| A release | `gh release create`, `edit`, `delete`, `upload` | `gh release view`, `list` |
| A packaging dispatch | `gh workflow run` that names `packaging` or runs in a `packaging` checkout, `gh api` on the `dispatches` of `packaging` | a workflow of another repository |
| A forced push without a lease | `git push --force`, `-f`, `+BRANCH` | `git push --force-with-lease` |

A merge does not ask: `gh pr merge` and `tools/pr-wait --merge` match no rule.

- The hook reads each command of the line by itself. It splits the line at `;`, `&`, `|`, parentheses and a new
  line outside quotes. It skips a comment, and what stands before a command: a keyword of the shell (`do`, `then`),
  a wrapper (`env`, `time`, `sudo`) and variable assignments.
- The hook does not read a here-document as one. Each line of it counts as a command, so a line there that looks
  like a tag or a forced push asks.
- The rules are a guardrail for the plain commands that a session types. They are not a security boundary.
- `nocti ask-hook --rules FILE` reads more rules from a JSON file, before the defaults:

      [
        {"pattern": "^make deploy", "reason": "a deploy"},
        {"pattern": "^git tag test-", "action": "pass"}
      ]

  | Key | Value |
  | --- | --- |
  | `pattern` | an ECMAScript regular expression, searched in one command. Start it with `^` to match from the first word |
  | `reason` | what the prompt says. An `ask` rule needs it |
  | `action` | `ask` (the default), or `pass`: the rules after it do not see the command |
  | `cwd` | optional: a regular expression that the directory of the call must match |

  With a rules file that is missing or wrong, every Bash call asks, and the reason says what is wrong. A wrong
  option of the hook has the same effect.
- `nocti ask-hook --bot ID` also records each call that it stops in the task list. A record has the bot, the
  session, the directory, the command (cut to 300 bytes at most) and the reason of the rule. `nocti tasks needs`
  shows the record as an `ask` item, so a view can show the reason beside the request of the session.
- Set the same command as a `PostToolUse` hook and a `PostToolUseFailure` hook on `Bash`. Set it also as a `Stop`,
  a `SubagentStop` and a `SessionEnd` hook (step 4 above). All five are needed. For an event other than
  `PreToolUse`, the hook asks nothing and only closes records:

  | Event | Closes |
  | --- | --- |
  | An event with a `tool_use_id`, such as `PostToolUse` and `PostToolUseFailure` | the record of that call. It comes when the command ends, so a long command that the owner approved shows until then |
  | `Stop` | the records of the main agent of the session. So the record of a call that the owner denied closes at the end of the turn |
  | `SubagentStop` | the records of the subagent that its `agent_id` names. With no `agent_id`, nothing |
  | `SessionEnd` | every record of the session |

- A subagent runs in the session of its parent, and its events have its `agent_id`. A record keeps that id. A
  subagent in the background can still wait at a call when the turn of the main agent ends. So `Stop` never closes
  the record of a subagent. The record of a subagent that ends with no `SubagentStop` shows until the session ends,
  or for 24 hours.
- A session can wait at one call while its other calls and its subagents go on, so another call closes no record.
  For a client that gives no `tool_use_id`, the next call of the same agent closes the record. A record that
  nothing closed shows for 24 hours. `--db FILE` names another list. A list that the hook cannot write changes
  nothing of the answer of the hook.

`nocti config ID` prints what the list and the rule table say of one bot. `--rules FILE` reads the rules of the
bot's hook, as for `nocti ask-hook`. `--db FILE` names another list. `--color` shows the labels muted.
`--width N` (20 to 1000 cells) wraps each line to N cells. With `--color` or `--width`, a control character prints as a space. A value that wraps goes on under the column of the
values.

| Field | What it shows |
| --- | --- |
| `bot` | The ID, the account and the agent |
| `roles`, `models` | `NOCTI_TASK_ROLES` and `NOCTI_MODELS` of the bot |
| `config dir` | The configuration directory of its Claude Code sessions |
| `reviewer` | Who reviews the work of the bot |
| `verifier` | The account that a verifier run of a task of the bot uses now, or why none can run |
| `ask before` | The calls that ask the owner first |
| `no ask` | The calls that run with no question |

For a router, it prints only `bot`, `roles` and `model`.

## The router

A router is a bot of `nocti` that runs all the time with no AI session, so it costs no usage of an AI account.
It reads each message of the owner in the channels that it watches and decides where the message goes. For a new
request, it writes a task to the task list and mentions the chosen bot in the agent channel.
`dist/tavi.persona.md` is the persona of such a bot, Tavi.

    nocti --bot tavi --daemon

- It has its own Discord application and env file, as every bot. It needs `NOCTI_ROUTE_BOTS` and
  `NOCTI_AGENT_CHANNELS`, and it stops without them. It also stops when `NOCTI_ROUTE_BOTS` names the router.
- It holds the lock `tavi.lock` of its state folder. A second router of the same bot ends at once.
- It reads the messages of the owner only, in the channels of `NOCTI_CHANNELS` and their threads, or in every
  channel of its servers when that list is empty. It never routes a message of an agent channel or a DM.
- It posts only fixed lines of its persona, directly: the five router lines of
  [More bots and personas](#more-bots-and-personas). It writes no text of its own, so it makes no draft.
- It logs what ran or failed, never what was said.

### The route

The steps run in this order. The first step that decides ends the route, and the task records that step
(`nocti tasks show`).

| Step | Message | Where it goes |
| --- | --- | --- |
| `reply` | a reply to a message of a bot of `NOCTI_ROUTE_BOTS` | to that bot. The router does nothing, and the bot opens its own task with `task_open` |
| `mention` | a mention of such a bot, of its managed role, or of a role of `NOCTI_ROUTE_ROLES` | to that bot, in the same way |
| `word` | it starts with `big:` or `small:` | a new task of that size, without the word |
| `rule` | it starts with `design:`, or it names more than one repository | a new big task |
| `model` | every other message | the local model answers followup, small or big. A followup is no task |

- The model does not see a reply to a bot or a mention of a bot.
- A repository is a folder of `NOCTI_WORK_ROOT` that is a git checkout. Its name counts in any case.
- A reply to a bot that gets no tasks goes to the model with the replied message as context. A reply to a
  person goes to the model alone, as a message that is no reply does. The text of a person is no part of the
  prompt.
- A mention of the router itself is a request. The route reads it without the mention.
- When the model gives no answer, the router does not guess. The task stays open with no size, with a notice
  and one line in the agent channel. While the model stays down, the next tasks get no line of their own.
  `nocti tasks route T-N big` or `small` gives a task its size. Inside a thread, such a message opens no task
  and gets no line, only the notice.
- One message opens one task, also when Discord sends it a second time. The router keeps a message whose
  route failed (the task list gave no answer). Its next list of the messages that it did not route holds that
  message.

### The hand-off

A small task goes to a Claude bot, and a big task goes to the Antigravity bot. A bot gets a task when all of
these are true:

- A session holds its lock.
- No task that is not ended is its own.
- It is not in a cooldown.
- Each usage window that is known is below the usage stop, 95% by default. `nocti tasks set usage-stop N`
  changes it. A reading that is old or missing is unknown, and it does not block.

Between two such bots, the lower seven-day usage wins. A known reading wins over an unknown one, then the order
of `NOCTI_ROUTE_BOTS` decides.

When no bot can take the task, it stays open with the reason, a notice, and one line in the agent channel. When
every Claude bot is at the usage stop, a small task waits. It does not go to the Antigravity bot. Each 30
seconds the router tries the open tasks that have a size and no bot again. This also gives a bot to a task from
`nocti tasks add --small` and to a task after `nocti tasks route`.

The router makes the directory before the hand-off:

| The request names | Directory |
| --- | --- |
| one repository other than `workspace` | the worktree of a new change set, `.worktrees/task-N/REPO`. The router runs `workspace/tools/change start task-N REPO` for it, for 120 seconds at most |
| no repository, more than one, or `workspace` | the `workspace` checkout |

When the command makes no worktree, the task stays open with that reason, and the router runs the command again
after 10 minutes. The hand-off line mentions the bot, and only the bot gets a ping. The bot then calls
`task_claim`, which runs the directory check. Trust the router as an agent in each worker bot (`/nocti agent`),
or the worker does not get its mention.

| Limit | Value | At the limit |
| --- | --- | --- |
| The hand-off line does not post | 120 seconds | The task has no bot again, and the router tries the hand-off again after that time |
| The bot does not claim its task | 10 minutes | The task has no bot again, and the router hands it off again. A task from `nocti tasks give` stays, and so does a task whose claim the directory check refused |

### Inside a thread

Inside a thread, the model only suggests. For a message that it reads as a new task, the router answers with
one line, and the owner reacts to that line: a check mark opens the task, and a cross drops the suggestion. The
router never moves a message out of its thread by itself. A word (`big:`, `small:`) and a rule still decide in
a thread, because the owner said it.

### When the router was down

While the router is down, a mention of a bot and a reply to a bot still reach that bot, and `task_open` records
the work. The router does not route the messages that came in that time. At its start it posts one notice in
the agent channel. The notice has a link to each such message of the owner, 20 at most.

- The list holds the messages since the last message of the owner that the router saw in each channel. A thread
  that started while the router was down is not in the list.

  | Limit | Value | At the limit |
  | --- | --- | --- |
  | Channels and threads that the router keeps a last message for | 200 | The channel with the oldest last message goes |
  | Messages that it reads in one channel at a start | 1,000 | The list says that a channel has more messages |
  | Links in the list | 20 | The list gives the count of the others |
  | Messages whose route failed that the router keeps for the list | 20 | The oldest goes |

- A message that came after the start is not in the list, because the router routes it.
- When Discord gives no answer for a channel, the router reads it again at the next 2 ticks. After that, the
  list says that a channel gave no answer.

### The slot watcher

Each minute, the router reads the build slots as `nocti status` does (`workspace/tools/run-slot --status --json`).
A slot that one run holds over 15 minutes gets one notice of the kind `slot` in the task list. The notice names the
slot, the holder, the start time and the command. The holder comes from `RUN_SLOT_HOLDER` (step 4 in
[One configuration directory for each Claude bot](#one-configuration-directory-for-each-claude-bot)). When the holder
starts with a bot ID alone or before `:`, `/` or a space, the notice belongs to that bot. `nocti tasks needs` and
`nocti status` show it.

- The notice closes when the slot is free again or another run holds it.
- The router only reports. It never frees a slot.
- `nocti tasks set slot-ask off` turns the watcher off. The router closes its notices at its next pass, in a
  minute or less. `on` turns it on again.
- With no answer of `run-slot`, the notices stay as they are.

### `/tavi tasks`

The slash command of the router has one subcommand, `tasks`, for the owner only. Only the owner sees the answer.
It has these parts, in this order:

1. Each bot with its account, session, usage windows, cooldown, task, directory and pull requests.
2. The open tasks with their reasons.
3. The counts of the open, active and finished tasks.

An answer over 1,900 bytes ends at a full line and names `nocti status`.

### The model

The router asks Ollama on this computer for one token. It sends a raw ChatML prompt to `/api/generate` with
`raw: true`, temperature 0, `logprobs` and `top_logprobs: 20`. The prompt has the system text that the model
was tuned with, the first 600 characters of the replied message, and the owner's message. The answer is the
letter with the highest probability among A (followup), B (small) and C (big), and the task records that
probability. `NOCTI_ROUTE_MODEL` and `NOCTI_ROUTE_URL` name the model and the server. `NOCTI_ROUTE_SCORE` is the
count of right answers that `nocti route eval` gave for the model, such as `36/38`. It has 1 to 16 digits, `/`, `.`,
`%` and spaces, with a digit first. The card of the router in Afterglow shows it beside the model.

    nocti route text [--parent TEXT] [--] TEXT...  # what the model says of one message
    nocti route eval FILE [--record OUT]           # counts and times for a file of labeled messages

Both take `--model M`, `--url U` (an address of this computer, as `NOCTI_ROUTE_URL`) and `--json`. A text that
starts with `-` goes after `--`. `route eval`
reads a JSON list of messages (`parent`, `text`, `label`) and prints only counts and times, never a message. `--record` writes the file again with the answer of
each message. `route eval` also asks Ollama for the digest of the model (`/api/tags`).

These are the measured results of `qwen3-route:8b` (digest `702e839826cb`, Q4_K_M) through Ollama:

| Messages | Right |
| --- | --- |
| 38 real messages of the owner | 36 |
| 153 synthetic messages (`nocti/tests/data/route_val.json`) | 147 |

- The real messages are not in the repository, and only their count and score are public. The synthetic
  messages are written for the test. They are in the repository with the recorded answers, so the tests run
  with no model. The 6 errors of the synthetic set are 5 small requests read as followup and 1 followup read as
  small.
- Both scores are of the model alone. Some messages of the two sets are replies to a bot or hold a mention,
  and the route gives such a message to its bot before the model.
- The real score is optimistic. Only 2 of the 38 real messages are big, so the big class has almost no real
  test.
- The steps `reply` and `mention` and the rule for threads protect against a followup that the model reads as a
  new task.

### Run the router

1. Make a Discord application for the router ([The Discord application](#the-discord-application)), with the
   Message Content intent and the `applications.commands` scope.
2. Write its env file from `dist/tavi.env.sample`, mode 600, as `~/.config/tavi/tavi.env`.
3. Set `NOCTI_WORK_ROOT` in it to the folder that holds the repositories. Without it, every task stays open.
4. Copy `dist/tavi.persona.md` beside it as `persona.md`.
5. Set `NOCTI_PERSONA=persona.md` in the env file.
6. Make sure that Ollama runs and has the model of `NOCTI_ROUTE_MODEL` (`ollama list`). The default model is
   tuned for this route and is in no public registry. When Ollama does not have the model, the router opens
   each task with no size. Another model answers, but it is not tuned for this route.
7. Ask the model about one message. The answer is `followup`, `small` or `big` with a percentage:

       nocti route text 'is the nightly green?'

   When the env file sets `NOCTI_ROUTE_MODEL` or `NOCTI_ROUTE_URL`, give the same values with `--model` and
   `--url`.

8. In each worker bot, make the router an agent that the bot trusts (`/nocti agent`).
9. Copy `dist/tavi.service` to `~/.config/systemd/user/tavi.service`.
10. For the refresh of Agent Fleet, set `AFTERGLOW_SOCKET` in the unit to the socket of the Afterglow window. A
    unit can have no display, and then `aglow` finds no window without it.
11. Start it:

        systemctl --user daemon-reload
        systemctl --user enable --now tavi.service

The router writes `router.json` in its state folder. The task list knows the router as a bot with the agent
`router`, so a view finds that file.

| Field | What |
| --- | --- |
| `format` | the version of the file, 1 |
| `bot`, `model` | the id of the router and the model of the route |
| `since`, `updated` | when the router started and when it wrote the file, in seconds since 1970 |
| `messages` | the count of the owner's messages that it read |
| `model_answers` | the count of the answers of the model |
| `model_seconds` | the median time of the last 50 answers of the model, or null |
| `handed` | the count of the hand-offs |

## What it keeps

`~/.local/state/nocti/` (`XDG_STATE_HOME`, folder 700; another bot's is `~/.local/state/ID/`): `people.json` (who is trusted, untrusted, allowed and until
when, and each agent with its weight, by id), `direct.json` (when each direct post of the last day went, by the message it answered), `greetings.json` (each
stranger greeted within `NOCTI_GREET_HOURS`: their id and when), `admins.json` (each server's admin role), `tones.json` (each channel's tone the owner set), `line` (the status line, while Nocti runs), `away.json` (the mode and until when, the approver and until when, each
queued and held post with its text, and how each one of the last day left), `usage.json` (the last reading of each
usage window of the bot's account), and
`nocti.lock`. `session.json` records active state, `last_seq`, `next_armed`, hook lifecycle fields, and owed Discord
message IDs. A router keeps `route.json` (the last message of the owner that it saw in each channel, the messages whose route
failed, and its open suggestions with their requests) and `router.json` (its counts and times). The task list is one file for all bots, `~/.local/state/nocti-shared/tasks.db`. `people.json` also holds each ice: its end and its strikes of the last 7 days. Drafts, and the last 500 messages that reached the session, are kept in memory only. It
logs to stderr what ran or failed, never what was said.

One session drives Nocti on Discord at a time: the first to start takes the lock, and Discord tools of another
session say so. The other session waits: when the session that holds the lock ends, the other one takes the lock
in 2 seconds, connects, and gets a `notice`. An activated worker session (`NOCTI_ROLE=worker` or a non-empty `NOCTI_TASK_ID`) still uses `task_*` and `mail_*` tools while
Discord stays with the lock holder. When `NOCTI_TASK_ID` is set, the worker also pins its pane header
(`agent_x_task`) to that task.

Only an activated session takes the lock. On Claude Code, a session activates a bot with `server:ID` after
`--channels` or `--dangerously-load-development-channels`, or with `NOCTI_ACTIVE=ID` for MCP Tasks without channels. On
Antigravity (`agy`), a session activates a bot with `--agent ID` or `NOCTI_ACTIVE=ID`. Passing `--active` to `nocti`
also activates the bot for a scoped config. Nocti reads the parent command line on Linux to check these flags. A
session without them leaves the lock free, and its tools say how to activate the bot. If the parent process is neither
`claude` nor `agy`, or its command line cannot be read, Nocti takes the lock as before.

## Install

### The Discord application

In the Discord Developer Portal:

1. Make an application named Nocti, with the Nocti mascot as its icon (a PNG of `svg/mascot/avatar/nocti.svg`).
2. Installation: set the Install Link to None. Bot: turn off **Public Bot**, turn on **Message Content Intent**, reset
   the token.
3. Invite it with View Channels, Send Messages, Send Messages in Threads, Embed Links, Attach Files, Read Message
   History and Add Reactions, and the `applications.commands` scope for `/nocti`:

       https://discord.com/oauth2/authorize?client_id=<APPLICATION_ID>&scope=bot+applications.commands&permissions=274878024768

4. In the server's Privacy Settings, the owner lets its members send him DMs: the drafts go there.
5. If you use `/nocti admins`, open that role in Server Settings, Roles, and turn on **Allow anyone to @mention this
   role**. Without it, the ice line posts but the role gets no ping. The bot does not have Mention Everyone.

It needs only the seven permissions above and one privileged intent, Message Content. It also asks for the server
emojis intent, which is not privileged, to see the emojis of a persona's `reactions` as they change. It needs no admin or manage
permission. Without Attach Files, a post with files fails, and Discord's error comes back.

To change the permissions of a bot that is already in a server, do one of these:

- Open the invite link again with the new `permissions`, and authorize it for the same server. Discord changes the
  bot's own role. The bot stays in the server.
- In Server Settings, Roles, edit the role with the bot's name, and save it.

The URL Generator of the Developer Portal only makes a link and saves nothing. With the Install Link set to None, the
portal shows no default install settings to save.

### Nocti

1. Build it ([README](../README.md)), and put `build/nocti/nocti` where Claude Code can start it, such as
   `~/.local/bin/nocti`.
2. Its env file, mode 600:

       install -d -m 700 ~/.config/nocti
       install -m 600 dist/nocti.env.sample ~/.config/nocti/nocti.env     # then fill it in

   | Key | Default | Value |
   | --- | --- | --- |
   | `NOCTI_TOKEN` | none (needed) | the bot's token |
   | `NOCTI_OWNER` | none (needed) | the owner's Discord user id |
   | `NOCTI_TRUSTED` | none | ids that start trusted, separated by commas |
   | `NOCTI_CHANNELS` | every channel the bot sees | the channel ids it reads and posts in; a thread of one counts as it |
   | `NOCTI_AGENT_CHANNELS` | none | channel ids where agents (`/nocti agent`) talk to it; it reads and posts there even when `NOCTI_CHANNELS` does not list them, and a message there carries `channel_kind=agents` |
   | `NOCTI_AGENT_FLOOR` | `0` | 0 to 100: when the owner sets an agent's weight below it, Nocti asks the agent once, in the first agent channel, which model it runs and for what purpose; `0`: never |
   | `NOCTI_ADMIN_ROLE` | none | the role id that this question mentions too, so that the admins can check if they must act |
   | `NOCTI_ROLES` | none | role ids whose mention counts as a mention of the bot; its own managed role always counts |
   | `NOCTI_DIRECT` | `1` | `0`: every post is a draft |
   | `NOCTI_DIRECT_MINUTES` | `0` | 0 to 120: `0` for no interval limit, or 1 to 120 minutes between posts of its own and replies to allowed users or agents |
   | `NOCTI_GREET_HOURS` | `24` | 1 to 720: hours before a stranger is greeted again |
   | `NOCTI_GREET_PER_HOUR` | `10` | 0 to 100: greetings in an hour, everyone together; `0` greets no one |
   | `NOCTI_RELAY` | `0` | `1`: Claude Code's permission prompts come to the owner's DMs too (above) |
   | `NOCTI_NAME` | the ID, capitalized | 1 to 32 bytes, with no control letter and none of ``@#:`<>{}*_~\|``: what the bot calls itself |
   | `NOCTI_COMMAND` | the ID | 1 to 32 lowercase letters, digits, dashes and underscores: the slash command |
   | `NOCTI_PERSONA` | none: Nocti's lines | the persona file (above) |
   | `NOCTI_CARD` | none | a local copy of the bot's agent card, Markdown; a relative path is in the env file's folder. Its introduction must pass the outbound rules |
   | `NOCTI_ACCOUNT` | none | the name of the AI account that the bot's sessions use, such as `claude-2`: 1 to 100 letters, digits, dashes, underscores and dots. The task list shows it |
   | `NOCTI_TASK_ROLES` | none | the roles that the bot takes, separated by commas: `lead`, `worker`, `reviewer`, `verifier` |
   | `NOCTI_MODELS` | none | the model of each role, as `role=model` separated by commas |
   | `NOCTI_TASKS_DB` | `~/.local/state/nocti-shared/tasks.db` | the file of the shared task list, as an absolute path |
   | `NOCTI_IPC_DIR` | `~/.local/state/phosphor-bots/ipc` | the local IPC mailbox directory, as an absolute path |
   | `NOCTI_CLAUDE_CONFIG_DIR` | the `CLAUDE_CONFIG_DIR` of the session that starts the bot, else the default directory of Claude Code | the configuration directory of the bot's Claude Code sessions, as an absolute path. The verifier of another bot's task uses it to run on this bot's account (see [The verifier](#the-verifier)) |
   | `NOCTI_WORK_ROOT` | found from a task's directory | the folder that holds the repositories, as an absolute path |
   | `NOCTI_PREHARNESS_RULES` | none | optional JSON rule file for inbound pre-harness checks, as an absolute path. Invalid files fall back to the built-in rules |
   | `NOCTI_BRIDGE_URL` | none | base URL of Fluxcord's links service (`https://host[:port]` or loopback `http://127.0.0.1` / `localhost` / `[::1]`, no path). Requires `NOCTI_BRIDGE_SECRET`. Resolves bridged Fluxer webhook messages to their linked Discord accounts with two-way HMAC-SHA256 |
   | `NOCTI_BRIDGE_SECRET` | none | absolute path to a mode `600` file holding the shared HMAC secret (32 or more bytes) for `NOCTI_BRIDGE_URL`. Requires `NOCTI_BRIDGE_URL` |
   | `NOCTI_FLEET_REFRESH` | `1` | `0`: the bot does not run `aglow run agent-fleet refresh` after a write to the task list |
   | `NOCTI_ROUTE_BOTS` | none (needed for a router) | the bots that a router gives tasks to, as `bot:user:agent` separated by commas: the id of the bot, the user id of its Discord account, and `claude` or `agy` |
   | `NOCTI_ROUTE_ROLES` | none | for a router: the roles that the worker bots answer to (their `NOCTI_ROLES`). The router does not route a message that mentions one |
   | `NOCTI_ROUTE_MODEL` | `qwen3-route:8b` | the model of the route in Ollama: 1 to 100 letters, digits and `-_.:/` |
   | `NOCTI_ROUTE_URL` | `http://127.0.0.1:11434` | where Ollama listens: `http://127.0.0.1`, `http://localhost` or `http://[::1]`, then a port if it has one, and no path. The router sends the owner's messages there, so another computer is refused |
   | `NOCTI_ROUTE_SCORE` | none | for a router: the score of the model that `nocti route eval` gave, such as `36/38`. The card of the router shows it |

   A key it does not know, a key set twice, an id that is no id, and a file that other users may read stop it, naming
   what is wrong.
   For the status line, also `install -m 755 dist/nocti-statusline.sh ~/.local/bin/`.
3. Claude Code, for every session of the account:

       claude mcp add --scope user nocti -- ~/.local/bin/nocti

4. A session that Nocti should wake, with the development flag (custom channels are not on the research preview's
   allowlist):

       claude --dangerously-load-development-channels server:nocti

   Claude Code shows a warning that names the channel: answer **I am using this for local development**. A session
   without the flag does not take the bot: its tools say so. To run Claude Code without the development channel flag,
   start it with `NOCTI_ACTIVE=nocti claude` and use `discord_next` through MCP Tasks (`2026-07-28`
   `io.modelcontextprotocol/tasks` or `2025-11-25` tasks).

Nocti serves `claude-code` and `antigravity-client`: another client's handshake is refused.

### Antigravity (`agy`)

Antigravity does not use Claude Code's `claude/channel` push events. Instead, the session wakes on `discord_next`
running as a background MCP tool (`"background": "always"` and `"timeoutSeconds": -1`).

1. Make the bot's Discord application, env file and persona as below (for example `aster` with
   `dist/aster.persona.md`). Keep `NOCTI_RELAY=0`, because Antigravity does not speak Claude Code's permission relay.
2. Add the bot in `~/.gemini/config/mcp_config.json` with `timeoutSeconds: -1`, `eager: true` on the core tools and
   `background: "always"` on `discord_next`:

       {
         "mcpServers": {
           "aster": {
             "command": "/home/USER/.local/bin/nocti",
             "args": ["--bot", "aster"],
             "timeoutSeconds": -1,
             "tools": {
               "discord_next": { "eager": true, "background": "always" },
               "discord_post": { "eager": true },
               "discord_react": { "eager": true },
               "discord_read": { "eager": true },
               "discord_quick": { "eager": true }
             }
           }
         }
       }

3. For the status line, set `statusLine` in `~/.gemini/antigravity-cli/settings.json` to
   `~/.local/bin/nocti-statusline.sh aster` (with `"stack_with_default": true` to keep the built-in bar).
4. Optional: install `dist/nocti-agy-stop.sh` to `~/.local/bin/` and add it as a `Stop` hook in the bot's `hooks.json`
   (`~/.local/bin/nocti-agy-stop.sh aster`). It runs `nocti --hook --bot aster` and records usage. You can
   also call `nocti --hook --bot aster` directly for lifecycle hooks (`SessionStart`, `Stop`, `SessionEnd`). When a turn
   finishes idle while the bot runs, the hook checks `session.json`. If Discord messages still owe an answer, it prompts
   the session to reply first. If the session owes no answer and `discord_next` does not wait, it prompts the session to
   re-arm `discord_next`. If `discord_next` already waits and the session owes no answer, it prints `{}`.
5. Start an Antigravity session that activates the bot with `agy --agent aster` or `NOCTI_ACTIVE=aster agy`. Plain `agy`
   sessions leave the lock free. For a workspace-only `mcp_config.json`, you can also pass `--active` in `args`.

### A second bot

Do these steps for each more bot, here Phee in another server:

1. Make a Discord application for it, as in [The Discord application](#the-discord-application), with its own
   name and icon. Invite it to its server.
2. Make its folder and its env file, mode 600:

       install -d -m 700 ~/.config/phee
       install -m 600 dist/nocti.env.sample ~/.config/phee/phee.env     # then fill it in

3. Copy its persona next to the env file:

       install -m 644 dist/phee.persona.md ~/.config/phee/persona.md

4. In `phee.env`, set `NOCTI_PERSONA=persona.md`.
5. Add it to Claude Code under its ID:

       claude mcp add --scope user phee -- ~/.local/bin/nocti --bot phee

6. Start a session that Phee should wake with `--dangerously-load-development-channels server:phee`.

The result: `/phee` in its server, and its lines and posts in Phee's voice. Nocti and its files do not change.
