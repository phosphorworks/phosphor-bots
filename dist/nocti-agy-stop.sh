#!/bin/sh
# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Antigravity lifecycle hook wrapper for a nocti bot. Keeps discord_next armed
# and checks for unanswered Discord messages when a turn finishes idle while
# the bot is running. The first argument names the bot (--bot), nocti when
# none. An optional second argument overrides the hook event.
# Reads the hook JSON on stdin and prints {} or a continue decision on stdout.
LC_ALL=C
export LC_ALL
bot="${1:-nocti}"
event="${2:-}"
case "$bot" in
    *[!a-z0-9-]* | -* | "")
        printf '{}\n'
        exit 0
        ;;
esac
if [ "${#bot}" -gt 32 ]; then
    printf '{}\n'
    exit 0
fi
if [ -n "$event" ]; then
    case "$event" in
        *[!A-Za-z0-9_-]* | -*)
            printf '{}\n'
            exit 0
            ;;
    esac
    if [ "${#event}" -gt 64 ]; then
        printf '{}\n'
        exit 0
    fi
fi
# Records the usage of the bot's account for the task list (docs/NOCTI.md),
# beside the hook and with no wait for it.
nocti="${NOCTI_BIN:-$(dirname "$0")/nocti}"
if [ ! -f "$nocti" ] || [ ! -x "$nocti" ]; then
    nocti=$(command -v nocti 2>/dev/null)
fi
if [ ! -f "$nocti" ] || [ ! -x "$nocti" ]; then
    nocti=""
fi
if [ -n "$nocti" ] && [ "${2:-Stop}" = "Stop" ] && command -v agy >/dev/null 2>&1; then
    (timeout -k 5 20 agy usage --json 2>/dev/null | timeout 30 "$nocti" usage record --bot "$bot" --agy >/dev/null 2>&1) </dev/null >/dev/null 2>&1 &
fi
if [ -n "$nocti" ]; then
    if [ -n "$event" ]; then
        exec "$nocti" --hook --bot "$bot" --event "$event"
    fi
    exec "$nocti" --hook --bot "$bot"
fi
printf '{}\n'
