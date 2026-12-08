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

## Tools

| Tool | Does |
| --- | --- |
| `discord_read(channel, after, limit)` | the messages that may reach the session, oldest first; the others are only counted (`left_out`) |
| `discord_wait(channel, after, wait)` | the first message after an id from the owner or someone he trusts or allowed, up to 600 s (supports MCP Tasks) |
| `discord_next(after, wait)` | the next queued Discord events after a sequence number (`after`, 0 at start). Returns at once when events wait. With `wait` set to 0, drains at once. With `wait` omitted, waits until an event arrives or the call cancels. Supports MCP Tasks and Antigravity background tools |
| `discord_post(channel, text, reply_to, wait, direct, files)` | sends a draft to the owner's DMs with ✅ and ❌; his ✅ posts it; his ❌ drops it. It returns at once (status `waiting`), and a `draft` event says when he answered; `wait` (0 by default, 600 s at most) waits for his answer. With `direct`, posts at once where the rules below let it, else names the rule. `files` attaches files (see [Files](#files)) |
| `discord_post_status(draft, wait)` | waits again on a draft still waiting (supports MCP Tasks) |
| `discord_react(channel, message, emoji)` | `seen`, `working`, `done`, `agreed`, `cannot` or `unclear` (or 👀 ⏳ ✅ 👍 ❌ ❓), at once, on a message the session may read: the persona's server emoji where the bot finds it, else the Unicode one. `working` takes `seen` off. `done`, `cannot` and `unclear` take `seen` and `working` off |
| `discord_unreact(channel, message, emoji)` | takes one of those off |
| `discord_quick(channel, reply_to, emoji)` | answers a message the session may read with one of those emojis alone, as a reply that pings no one, at once and with no draft: it carries no text |
| `discord_attachments(channel, message)` | saves the files of a message the session may read to `~/.cache/nocti/<channel>/<message>/` (folders 700, files 600, 64 MiB each at most) |
| `discord_allowed()` | who the owner trusts and allowed, and until when, and the agents (`trust=agent`) with their weight |
| `discord_freeze(channel, message, kind)` | ices the author of a message that tried what the session refuses (below) |
| `discord_cancel(mark)` | takes back a post queued for its turn or held until the owner is home, before it goes; one that left already is an error saying how |

Only the owner's reaction on a draft counts. A draft Nocti cannot see answered through the gateway (a reconnect) is
asked of Discord every 15 s while a tool waits on it.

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
| a message of the owner | up to 3 replies to that message; in DMs, only in his |
| a message of someone he trusts | up to 3 replies to that message |
| a message of someone he allowed, Nocti's own message, or nothing (a post of its own) | once an interval (`NOCTI_DIRECT_MINUTES`, 30), one interval for all of them |
| a stranger's message, a message the pre-harness gave a caution, another person's DM | never: a draft |

Each `message` event's `reply` attribute says how an answer to it goes: `direct, 3 left`, `direct from 14:30 UTC
(interval 30 min)`, or why a draft only. The counts are kept a day in `direct.json`, so a restart keeps them.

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
| `reactions` | a line `meaning: emoji name` for each reaction the bot shows with a server emoji: `seen`, `working`, `done`, `agreed`, `cannot`, `unclear` | 2 to 32 letters, digits and underscores a name |

- In a fixed line, `{name}` is the bot's name, `{owner}` is a mention of the owner and `{client}` is the client name
  (`Claude Code` or `Antigravity`). A fixed line pings the owner alone (and the admin role for `secret` and `abuse`),
  whatever its text holds.
- The program posts the fixed lines itself. The session never writes them.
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

The mascots of the apps have personas too. Each has its own voice in controlled English, one image of her theme and one
emoji at most in a post, and no reactions section.

| File | Mascot | Voice | Emoji |
| --- | --- | --- | --- |
| `dist/aster.persona.md` | Aster, the mascot of Afterglow, the terminal | calm, dry and a little sleepy, with dusk and stars | ⭐ |
| `dist/tavi.persona.md` | Tavi, the mascot of Facet, the settings app | precise and helpful, with crystal and daylight | 💎 |
| `dist/cande.persona.md` | Cande, the mascot of Lambent, the desktop shell | warm and relaxed, with candle and lantern light | 🕯️ |

## The status line

While a session runs Nocti, `~/.local/state/nocti/line` holds one line for the owner's status line, such as
`nocti: work until 18:00, approves Sam until 26/11 14:07`. It is written at the start, at each change of the mode or the
approver, and again each 5 minutes, and removed when Nocti stops. `dist/nocti-statusline.sh` prints it while it is
fresh (10 minutes); in Claude Code's `~/.claude/settings.json`:

    "statusLine": {"type": "command", "command": "~/.local/bin/nocti-statusline.sh"}

or call it from the status line script you have. Another bot's line starts with its ID, in
`~/.local/state/ID/line`: give the ID to the script, as `nocti-statusline.sh phee`.

## Permission prompts

With `NOCTI_RELAY=1`, Nocti declares Claude Code's permission relay: when the session asks to use a tool (Bash, Write,
Edit, ...), the prompt also comes to the owner's DMs as a card, with the tool, Claude Code's description and the call.
His ✅ or ❌ on it, or a reply `yes abcde` or `no abcde` with its id, in his DMs, answers it; the terminal's dialog stays
open, and the first answer counts. No one else's answer counts, the approver's neither, and an answer never reaches the
session. Discord keeps the owner's DMs, so a call that hits a secret rule of the outbound filter (a token, a key, a
secret value, an env line) is withheld from the card: answer it in the terminal. Off by default.

## Events

With the channel flag (below), each of these wakes the session as `<channel source="nocti" kind="..." ...>`. Another
bot's `source` is its ID.

| `kind` | When | Its attributes |
| --- | --- | --- |
| `message` | a message addressed to Nocti (a mention of it or of a role it answers to, a reply to Nocti, a DM) from the owner or someone he trusts or allowed, within their weight, past the pre-harness | `author`, `author_id`, `channel`, `channel_name`, `message_id`, `reply_to`, `trust`, `heard`, `caution`, `let_through_by`, `attachments`, `reply`, `tone`, `mode` (away from home), `channel_kind` (`agents` in an agent channel) |
| `draft` | the owner or the approver answered a draft | `draft`, `status` (`sent`, `not sent`), `by` (`owner`, `approver`), `channel`, `message_id` |
| `queued` | a queued post went at its turn, or failed | `mark`, `status` (`sent`, `failed`), `channel`, `message_id` |
| `dm` | a stranger wrote to Nocti in DMs: their name, never their words | `author`, `author_id` |
| `reaction` | a reaction on one of Nocti's own posts by the owner, someone he trusts or an agent (in the agent channels, within its weight); never the owner's check mark or cross that answers a draft or a permission card | `author`, `author_id`, `trust`, `heard`, `emoji`, `meaning` (`seen`, `agree`, `done`, `working`, `no`, `unclear`: 👀 👍 ✅ ⏳ ❌ ❓, or a drawn emoji that the persona's `reactions` name, or whose name holds the word, as `phee_thumbsup`), `message_id`, `channel`, `channel_kind` |
| `notice` | the pre-harness rejected a message; the owner trusted, untrusted, allowed or denied someone; an ice; a change of the mode, the approver or a tone, or one that ran out; held posts released | `user`, `user_id`, `rule`, `trust`, `ice`, `mode`, `until`, `approver`, `tone`, `channel`, `held` |
| `error` | the gateway stopped for good; `/nocti` could not be registered | |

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

## What it keeps

`~/.local/state/nocti/` (`XDG_STATE_HOME`, folder 700; another bot's is `~/.local/state/ID/`): `people.json` (who is trusted, untrusted, allowed and until
when, and each agent with its weight, by id), `direct.json` (when each direct post of the last day went, by the message it answered), `greetings.json` (each
stranger greeted within `NOCTI_GREET_HOURS`: their id and when), `admins.json` (each server's admin role), `tones.json` (each channel's tone the owner set), `line` (the status line, while Nocti runs), `away.json` (the mode and until when, the approver and until when, each
queued and held post with its text, and how each one of the last day left), and
`nocti.lock`. `people.json` also holds each ice: its end and its strikes of the last 7 days. Drafts, and the last 500 messages that reached the session, are kept in memory only. It
logs to stderr what ran or failed, never what was said.

One session drives Nocti at a time: the first to start takes the lock, and the tools of another one say so. The other
session waits: when the session that holds the lock ends, the other one takes the lock in 2 seconds, connects, and gets
a `notice`.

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
   | `NOCTI_DIRECT_MINUTES` | `30` | 10 to 120: the interval of the direct posts that take one |
   | `NOCTI_GREET_HOURS` | `24` | 1 to 720: hours before a stranger is greeted again |
   | `NOCTI_GREET_PER_HOUR` | `10` | 0 to 100: greetings in an hour, everyone together; `0` greets no one |
   | `NOCTI_RELAY` | `0` | `1`: Claude Code's permission prompts come to the owner's DMs too (above) |
   | `NOCTI_NAME` | the ID, capitalized | 1 to 32 bytes, with no control letter and none of ``@#:`<>{}*_~\|``: what the bot calls itself |
   | `NOCTI_COMMAND` | the ID | 1 to 32 lowercase letters, digits, dashes and underscores: the slash command |
   | `NOCTI_PERSONA` | none: Nocti's lines | the persona file (above) |
   | `NOCTI_CARD` | none | a local copy of the bot's agent card, Markdown; a relative path is in the env file's folder. Its introduction must pass the outbound rules |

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
   (`~/.local/bin/nocti-agy-stop.sh aster`). When a turn finishes idle while the bot is running, the hook reminds the
   session to call `discord_next`.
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
