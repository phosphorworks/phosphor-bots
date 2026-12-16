#!/bin/sh
# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Antigravity Stop hook for a nocti bot. Keeps discord_next armed when a turn
# finishes idle while the bot is running. The first argument names the bot
# (--bot), nocti when none. Reads the hook JSON on stdin and prints {} or a
# continue decision on stdout.
bot="${1:-nocti}"
case "$bot" in
    *[!a-z0-9-]* | -* | "")
        printf '{}\n'
        exit 0
        ;;
esac
# Records the usage of the bot's account for the task list (docs/NOCTI.md),
# beside the hook and with no wait for it.
nocti="${NOCTI_BIN:-$(dirname "$0")/nocti}"
[ -x "$nocti" ] || nocti=$(command -v nocti 2>/dev/null)
if [ -n "$nocti" ] && command -v agy >/dev/null 2>&1; then
    (timeout 20 agy usage --json 2>/dev/null | "$nocti" usage record --bot "$bot" --agy) </dev/null >/dev/null 2>&1 &
fi
line="${XDG_STATE_HOME:-$HOME/.local/state}/$bot/line"
if [ -z "$(find "$line" -mmin -10 2>/dev/null)" ]; then
    printf '{}\n'
    exit 0
fi
exec python3 -I -c '
import json, sys
try:
    data = json.load(sys.stdin)
except Exception:
    print("{}")
    sys.exit(0)
if (
    data.get("terminationReason") == "NO_TOOL_CALL"
    and data.get("fullyIdle") is True
    and not data.get("continuationActive")
):
    print(json.dumps({
        "decision": "continue",
        "reason": "Call discord_next with the last seq so you stay listening on Discord.",
    }))
else:
    print("{}")
'
