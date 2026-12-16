#!/bin/sh
# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs a command in the sandbox of the tests, so that a built bot never
# reaches the programs, bots or accounts of the user.
#
#   common/tests/sandbox.sh build/nocti/nocti status
#   BOTS_SANDBOX_OLLAMA=1 common/tests/sandbox.sh build/nocti/nocti route eval FILE
#   common/tests/sandbox.sh --stubs DIR        only writes the stub programs into DIR
#
# The command gets:
# - a HOME, XDG_RUNTIME_DIR, XDG_STATE_HOME, XDG_CONFIG_HOME, XDG_CACHE_HOME
#   and TMPDIR of its own, in a temporary folder that goes when the command ends;
# - no NOCTI_, WISP_, GLIM_, AFTERGLOW_, OLLAMA_ or DISCORD variable of the
#   user, no variable with TOKEN in its name, no DISPLAY and no
#   CLAUDE_CONFIG_DIR;
# - an AFTERGLOW_SOCKET, a WAYLAND_DISPLAY and a DBUS_SESSION_BUS_ADDRESS in
#   that folder, where nothing listens;
# - stub programs first on PATH for aglow, afterglow, agy, claude, gh, git,
#   ollama, systemctl and systemd-run. A stub writes its call to calls.log and
#   fails;
# - BOTS_TEST=1. Under it the program stops (abort) at an HTTP request, at a
#   gateway connection and at a command that is no stub. It also stops when
#   HOME, XDG_STATE_HOME, XDG_CONFIG_HOME, XDG_RUNTIME_DIR, AFTERGLOW_SOCKET
#   or WAYLAND_DISPLAY is not set, when one of the last three is outside this
#   folder, or when the stubs are not first on PATH. BOTS_SANDBOX_OLLAMA=1
#   lets requests to Ollama on this computer (http://127.0.0.1:11434/)
#   through, for the measurement of the route model.
#
# A path that the command line names is not changed: `--env FILE`, `--db FILE`
# and `--state DIR` open the file or folder that they name. Give them no path
# of the user.
#
# After the command, the script prints the calls that the stubs got.
set -eu

make_stubs() {
    mkdir -p "$1"
    for program in aglow afterglow agy claude gh git ollama systemctl systemd-run; do
        cat >"$1/$program" <<'STUB'
#!/bin/sh
echo "$(basename "$0") $*" >>"$(dirname "$0")/calls.log"
exit 1
STUB
        chmod 755 "$1/$program"
    done
}

if [ "${1-}" = --stubs ] && [ $# -eq 2 ]; then
    make_stubs "$2"
    exit 0
fi
if [ $# -eq 0 ]; then
    echo "usage: sandbox.sh COMMAND [ARG...] | --stubs DIR" >&2
    exit 2
fi

box=$(mktemp -d "${TMPDIR:-/tmp}/bots-sandbox-XXXXXX")
trap 'rm -rf "$box"' EXIT
trap 'exit 130' INT TERM HUP
make_stubs "$box/stubs"
mkdir -p "$box/home" "$box/run" "$box/state" "$box/config" "$box/cache" "$box/tmp"
chmod 700 "$box/run"

allow=
if [ "${BOTS_SANDBOX_OLLAMA-}" = 1 ]; then
    allow=http://127.0.0.1:11434/
fi
for name in $(env | sed -n 's/^\([A-Za-z_][A-Za-z0-9_]*\)=.*/\1/p'); do
    case $name in
        NOCTI_* | WISP_* | GLIM_* | AFTERGLOW_* | OLLAMA_* | DISCORD* | *TOKEN* | BOTS_TEST* | BOTS_SANDBOX* | \
            WAYLAND_DISPLAY | DISPLAY | DBUS_SESSION_BUS_ADDRESS | CLAUDE_CONFIG_DIR)
            unset "$name"
            ;;
    esac
done

status=0
HOME="$box/home" XDG_RUNTIME_DIR="$box/run" XDG_STATE_HOME="$box/state" XDG_CONFIG_HOME="$box/config" \
    XDG_CACHE_HOME="$box/cache" TMPDIR="$box/tmp" AFTERGLOW_SOCKET="$box/run/no-afterglow.sock" \
    WAYLAND_DISPLAY="$box/run/no-wayland" DBUS_SESSION_BUS_ADDRESS="unix:path=$box/run/no-bus" \
    PATH="$box/stubs:$PATH" BOTS_TEST=1 BOTS_TEST_STUBS="$box/stubs" \
    BOTS_TEST_ALLOW_URLS="$allow" "$@" || status=$?
if [ -s "$box/stubs/calls.log" ]; then
    echo "sandbox: the stubs got these calls:" >&2
    sed 's/^/  /' "$box/stubs/calls.log" >&2
fi
exit "$status"
