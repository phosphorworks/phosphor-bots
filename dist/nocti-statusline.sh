#!/bin/sh
# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Prints a bot's line ("nocti: work until 18:00, approves Sam until 26/11 14:07")
# for Claude Code's status line, while a session runs the bot. The first
# argument names the bot (--bot), nocti when none. A running bot writes the line
# again each 5 minutes, so a line older than 10 is a stopped one's.
#
# With Claude Code's status line JSON on stdin, it also records the usage of
# the bot's account (`nocti usage record`, docs/NOCTI.md). NOCTI_BIN names the
# nocti program when it is not beside this script or on PATH.
bot="${1:-nocti}"
case "$bot" in
    *[!a-z0-9-]* | -* | "") exit 0 ;;
esac
if [ ! -t 0 ]; then
    nocti="${NOCTI_BIN:-$(dirname "$0")/nocti}"
    [ -x "$nocti" ] || nocti=$(command -v nocti 2>/dev/null)
    if [ -n "$nocti" ]; then
        # A client that keeps the input open must not hold the status line: 2 seconds at most.
        timeout 2 "$nocti" usage record --bot "$bot" >/dev/null 2>&1
    fi
fi
line="${XDG_STATE_HOME:-$HOME/.local/state}/$bot/line"
if [ -n "$(find "$line" -mmin -10 2>/dev/null)" ]; then
    cat "$line"
fi
exit 0
