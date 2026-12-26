#!/bin/sh
# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs the built nocti with --help, -h and wrong command lines, and checks
# that each one ends at once and starts no MCP server. Run it in the sandbox
# of the tests:
#
#   common/tests/sandbox.sh sh nocti/tests/command_line.sh build/nocti/nocti
set -u

if [ "${BOTS_TEST-}" != 1 ] || [ -z "${BOTS_TEST_STUBS-}" ]; then
    echo "command_line.sh: run it through common/tests/sandbox.sh" >&2
    exit 2
fi
nocti=$1
failed=0
out=$(mktemp)
err=$(mktemp)
trap 'rm -f "$out" "$err"' EXIT

# The sandbox has no env file, so a run that goes on to the bot stops there
# with the exit status 2 and no usage. The timeout stops a run that hangs.
run() {
    echo '{}' | timeout 3 "$nocti" "$@" >"$out" 2>"$err"
}

# expect_help PREFIX ARG...: the first line of the output starts with PREFIX.
expect_help() {
    prefix=$1
    shift
    run "$@"
    status=$?
    case $(head -n 1 "$out") in
        "$prefix"*) first=yes ;;
        *) first=no ;;
    esac
    if [ "$status" -ne 0 ] || [ -s "$err" ] || [ "$first" = no ]; then
        echo "FAIL: nocti $*: exit status $status, the output:" >&2
        cat "$out" "$err" >&2
        failed=1
    fi
}

expect_error() {
    pattern=$1
    shift
    run "$@"
    status=$?
    if [ "$status" -ne 2 ] || [ -s "$out" ] || ! grep -q -e "$pattern" "$err"; then
        echo "FAIL: nocti $*: exit status $status, not 2 with \"$pattern\", the output:" >&2
        cat "$out" "$err" >&2
        failed=1
    fi
}

expect_help "usage: nocti [--bot" --help
expect_help "usage: nocti [--bot" -h
expect_help "usage: nocti [--bot" --bot phee --help
expect_help "usage: nocti [--bot" --active -h
expect_help "usage: nocti --hook " --hook --help
expect_help "usage: nocti --hook " --hook -h
expect_help "usage: nocti --hook " --bot phee --hook --help
for mode in tasks status fleet check config ask-hook usage cooldown route mail systems preharness; do
    expect_help "usage: nocti $mode " "$mode" --help
    expect_help "usage: nocti $mode " "$mode" -h
done
expect_error "--frobnicate is no option" --frobnicate
expect_error "-x is no option" -x
expect_error "--env needs a value" --env
expect_error "--bot needs a value" --bot
expect_error "\"stray\" is no mode" stray
expect_error "\"bogus\" is not test" preharness bogus

if [ -s "$BOTS_TEST_STUBS/calls.log" ]; then
    echo "FAIL: a stub program was started" >&2
    failed=1
fi
exit "$failed"
