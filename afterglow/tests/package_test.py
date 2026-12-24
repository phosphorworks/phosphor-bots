# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
"""Loads the `bots` package into an Afterglow of its own and runs its commands against a task list of the test.

  package_test.py --nocti NOCTI --fixture FIXTURE

The Afterglow runs in a KWin with no window on the user's desktop (the virtual backend), on a private session bus,
with a home, a runtime directory and XDG directories of its own. The test reaches no Afterglow, no bot and no file
of the user. It needs two things from the environment, and it skips (exit status 77) when one is not set. With both
set, a program that is missing fails the test:

  BOTS_TEST_AFTERGLOW          the afterglow binary to test with. Its aglow is beside it.
  BOTS_TEST_AFTERGLOW_HARNESS  the directory afterglow/tests of an Afterglow checkout, for nested_desktop.py.

NOCTI is the nocti of the build, and FIXTURE the nocti_package_fixture of the build, which makes the task list.
The tools of the workspace (run-slot, pr-wait, change), aglow and afterglow are stubs of the test, first on PATH or
under the folder of the repositories of the test. Each stub writes its call to a log.
"""
import argparse
import fcntl
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import time

SKIP = 77

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--nocti", type=Path, required=True)
parser.add_argument("--fixture", type=Path, required=True)
parser.add_argument("--timeout", type=float, default=240, help="Seconds for the whole run (default: 240)")
parser.add_argument("--private-bus", action="store_true", help=argparse.SUPPRESS)
options = parser.parse_args()

afterglow = os.environ.get("BOTS_TEST_AFTERGLOW", "")
harness = os.environ.get("BOTS_TEST_AFTERGLOW_HARNESS", "")
if not afterglow or not harness:
    print("skipped: set BOTS_TEST_AFTERGLOW to an afterglow binary and BOTS_TEST_AFTERGLOW_HARNESS to the "
          "afterglow/tests directory of an Afterglow checkout")
    sys.exit(SKIP)
binary = Path(afterglow).resolve()
# The owner asked for the test: from here on, what is missing fails it. A skip would look like a pass.
for program in (binary, binary.parent / "aglow", Path(harness) / "nested_desktop.py", options.nocti,
                options.fixture):
    if not program.exists():
        sys.exit(f"{program} does not exist")
for program in ("kwin_wayland", "dbus-run-session"):
    if not shutil.which(program):
        sys.exit(f"{program} is not installed")

sys.path.insert(0, str(Path(harness).resolve()))
try:
    from nested_desktop import (HeadlessDesktop, Session, check, exit_on_sigterm, private_root,  # noqa: E402
                                require_private_mux, run_on_private_bus)
except ImportError as problem:
    sys.exit(f"{harness}/nested_desktop.py is too old for this test ({problem}): it must have the private bus "
             "and the private environment of Afterglow's main branch")

if not options.private_bus:
    # At the time limit, the whole run stops: KWin and Afterglow too (run_on_private_bus).
    sys.exit(run_on_private_bus([sys.executable, "-I", __file__, "--nocti", options.nocti.resolve(), "--fixture",
                                 options.fixture.resolve(), "--private-bus"], options.timeout))
exit_on_sigterm()

# The private directory of run_on_private_bus. Without it, private_root stops the run.
root = private_root()
home = os.environ["HOME"]
for name in ("XDG_RUNTIME_DIR", "HOME", "XDG_STATE_HOME", "XDG_CONFIG_HOME"):
    check(Path(os.environ.get(name, "/")).resolve().is_relative_to(root), f"{name} is not in {root}")
for name in ("AFTERGLOW_SOCKET", "AFTERGLOW_PANE_ID", "AFTERGLOW_SESSION", "WAYLAND_DISPLAY", "DISPLAY"):
    check(name not in os.environ, f"{name} of the user's session reached the test")
# The settings of the user's bots and accounts go, as in common/tests/sandbox.sh: a nocti of the test that got no
# --db must never open the task list that NOCTI_TASKS_DB names. Every program of the test starts after this.
for name in list(os.environ):
    if (name.startswith(("NOCTI_", "WISP_", "GLIM_", "OLLAMA_", "DISCORD", "BOTS_TEST", "BOTS_SANDBOX"))
            or "TOKEN" in name or name in ("CLAUDE_CONFIG_DIR", "RUN_SLOT_HOLDER")):
        del os.environ[name]

package = Path(__file__).resolve().parents[1] / "bots"
pw = root / "pw"  # the folder of the repositories of the test
stubs = root / "stubs"
data = root / "nocti"
tasks_db = data / "tasks.db"
nocti = str(options.nocti)


def script(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    path.chmod(path.stat().st_mode | stat.S_IXUSR)


def log_lines(path):
    return path.read_text().splitlines() if path.exists() else []


# The tools of the workspace, as stubs under the folder of the repositories.
tools = pw / "workspace/tools"
(pw / "workspace/.claude").mkdir(parents=True)
(pw / "workspace/workspace.repos").write_text("")
(pw / "workspace/.claude/settings.json").write_text("{}")
(pw / ".worktrees/obs-check/packaging/.claude").mkdir(parents=True)
(pw / ".worktrees/obs-check/packaging/.claude/settings.json").write_text("{}")
(pw / "Afterglow/.claude").mkdir(parents=True)
(pw / "Afterglow/.claude/settings.json").write_text("{}")
slots = {"slots": [{"slot": 1, "state": "held", "pid": 4242, "holder": "nocti", "command": ["ctest", "-j12"],
                    "cwd": "/w", "since": 1, "exclusive": False, "idle_seconds": 0},
                   {"slot": 2, "state": "free"}],
         "waiters": [{"pid": 4300, "holder": "phee", "command": ["cmake", "--build", "build"], "since": 1}]}
(tools).mkdir(parents=True)
(tools / "slots.json").write_text(json.dumps(slots))
script(tools / "run-slot", '#!/bin/sh\necho "$*" >> "$(dirname "$0")/run-slot.log"\n'
       'if [ "$1" = --free ]; then echo "freed slot $2"; exit 0; fi\ncat "$(dirname "$0")/slots.json"\n')
script(tools / "pr-wait", '#!/bin/sh\necho \'{"runs": [{"prs": [{"pr": "workspace#70", "owner": "phosphorworks", '
       '"repo": "workspace", "number": 70, "result": null, "checks_passed": 5, "checks_total": 7, '
       '"waits_for_merge": true}]}]}\'\n')
script(tools / "change", '#!/bin/sh\necho "$*" >> "$(dirname "$0")/change.log"\n'
       'root=$(dirname "$0")/../..\nset=$2\nshift 2\n'
       'for repo in "$@"; do mkdir -p "$root/.worktrees/$set/$repo/.claude"; '
       'echo "{}" > "$root/.worktrees/$set/$repo/.claude/settings.json"; done\n')
# The programs of Afterglow that nocti and the package start, as stubs first on PATH. The test itself calls the
# real aglow and afterglow by their paths.
script(stubs / "aglow", '#!/bin/sh\necho "$*" >> "$(dirname "$0")/aglow.log"\necho refreshed\n')
script(stubs / "afterglow", '#!/bin/sh\necho "$*" >> "$(dirname "$0")/afterglow.log"\n'
       'if [ "$1 $2" = "mux new" ]; then env | grep -E "^(RUN_SLOT_HOLDER|AFTERGLOW_AGENT_NAME)=" '
       '>> "$(dirname "$0")/afterglow.env"; fi\necho "[]"\n')

# What the test starts itself gets the stubs first on PATH too, and tells Agent Fleet nothing.
tool_env = dict(os.environ, PATH=f"{stubs}:{os.environ['PATH']}", NOCTI_FLEET_REFRESH="0")

# The task list of the test, made through the task list code of nocti.
data.mkdir()
made = subprocess.run([str(options.fixture), str(data), str(pw)], capture_output=True, text=True, timeout=30,
                      env=tool_env)
check(made.returncode == 0, made.stderr)

started = root / "started"
conf = root / "phosphor-works/afterglow"
(conf / "scripts").mkdir(parents=True)
shutil.copytree(package, conf / "scripts/bots")
(Path(home) / ".bashrc").write_text("PS1='BOTS> '\n")
bot_command = ["/bin/sh", "-c", 'echo "$RUN_SLOT_HOLDER|$PWD|$*" >> "$0"; exec sleep 600', str(started)]
(conf / "config.json").write_text(json.dumps({
    "Terminal": {"shell": "/bin/bash", "env": {"HOME": home}, "confirmClose": False},
    "Control": {"allowReadText": True}, "QuickTerminal": {"shortcut": ""}, "Audio": {"enabled": False},
    "Animation": {"cursor": False, "scroll": False, "splits": False},
    "Scripts": {"config": {"bots": {
        "nocti": nocti, "tasks_db": str(tasks_db), "work_root": str(pw), "refresh_seconds": 5,
        "bots": {"nocti": {"argv": bot_command, "prompt_flag": "", "env": {"RUN_SLOT_HOLDER": "nocti"}},
                 "phee": {"argv": bot_command, "prompt_flag": "", "env": {"RUN_SLOT_HOLDER": "phee"},
                          "open": "split"},
                 "aster": {"argv": bot_command, "prompt_flag": "", "env": {"RUN_SLOT_HOLDER": "aster"},
                           "open": "detached"}}}}}}))


def nocti_json(*args):
    """What a command mode of nocti prints for the task list of the test, as JSON."""
    result = subprocess.run([nocti, *args, "--json", "--db", str(tasks_db)], capture_output=True, text=True,
                            timeout=20, env=tool_env)
    check(result.returncode == 0, f"nocti {args}: {result.stderr}")
    return json.loads(result.stdout)


def task(name):
    return next(entry for entry in nocti_json("tasks", "list", "--all") if entry["id"] == name)


with HeadlessDesktop(root) as desktop:
    # nocti tells Agent Fleet nothing by itself here, so each "refresh" in the log of the aglow stub is a call of
    # the package.
    env = dict(desktop.env, QT_FORCE_STDERR_LOGGING="1", QT_LOGGING_TO_CONSOLE="1", NOCTI_FLEET_REFRESH="0",
               PATH=tool_env["PATH"])
    require_private_mux(env, root)
    s = Session(str(binary), env, root / "application.log")
    try:
        s.start("bots package")
        first = s.wait(s.panes)[0]["id"]
        s.wait(lambda: "BOTS>" in s.screen(first))
        s.wait(lambda: (s.script("bots") or {}).get("status") == "active")

        def pane(pane_id):
            return next(entry for entry in s.panes() if entry["id"] == pane_id)

        def refreshes():
            return log_lines(stubs / "aglow.log").count("run agent-fleet refresh")

        # The panel reads the state through `nocti fleet panel`, and shows 8 rows at the bottom of the window.
        text = s.run("bots", "panel", "print", "slots").stdout
        check("Slots 1/2" in text and "Nocti" in text and "ctest -j12" in text and "waits" in text, text)
        check("tools/run-slot · 15G cap each" in text and "SLOT  HELD BY" in text, text)
        text = s.run("bots", "panel", "print", "board").stdout
        check("Board 1" in text and "TASK" in text and "QUESTION" in text, text)
        check("T-1" in text and "? asks" in text and "check the OBS rebuild of 3.6.2" in text, text)
        check("which branch is the base?" in text, text)
        text = s.run("bots", "panel", "print", "pr_waits").stdout
        check("PR waits 1" in text and "workspace#70" in text and "5/7" in text, text)
        text = s.run("bots", "panel", "print", "notices").stdout
        check("the model of the route gives no answer" in text, text)
        check(s.run("bots", "panel", "print", "memory", check_status=False).returncode != 0, "a tab that is none")
        with_panel = pane(first)["rows"]
        s.run("bots", "panel", "hide")
        s.wait(lambda: pane(first)["rows"] == with_panel + 8)
        s.run("bots", "panel", "tab", "board")
        s.wait(lambda: pane(first)["rows"] == with_panel)

        # The task list, and the actions of a task. Each one changes the list through `nocti tasks` only, and
        # tells Agent Fleet to read its sections again.
        titles = s.run("bots", "tasks", "print").stdout.splitlines()
        check(titles == ["T-1 asks · Nocti · small · check the OBS rebuild of 3.6.2 · packaging#70",
                         "T-2 open · no bot · a second task", "T-3 open · no bot · a third task"], titles)
        before = refreshes()
        s.run("bots", "task", "T-2", "big")
        check(task("T-2")["size"] == "big", task("T-2"))
        check(refreshes() == before + 1, log_lines(stubs / "aglow.log"))
        s.run("bots", "task", "T-2", "give", "phee")
        check(task("T-2")["bot"] == "phee", task("T-2"))
        s.run("bots", "task", "T-2", "cancel")
        check(task("T-2")["state"] == "failed" and task("T-2")["reason"] == "canceled", task("T-2"))
        check(s.run("bots", "tasks", "print").stdout.count("\n") == 2, "the active tasks after the cancel")
        check("T-2 failed" in s.run("bots", "tasks-all", "print").stdout, "all tasks")
        check("T-2 failed" in s.run("bots", "tasks-today", "print").stdout, "the tasks of today")
        shown = s.run("bots", "task", "T-1", "messages").stdout
        check("request    check the OBS rebuild of 3.6.2" in shown and "\nevents\n" in shown, shown)
        refused = s.run("bots", "task", "T-9", "big", check_status=False)
        check(refused.returncode == 1 and "T-9 is not in the task list" in refused.stderr, refused.stderr)
        refused = s.run("bots", "task", "T-1", "give", "Bad Bot", check_status=False)
        check(refused.returncode == 1 and "id of a bot" in refused.stderr, refused.stderr)
        check(s.run("bots", "task", "nothing", check_status=False).returncode == 2, "no id of a task")
        # nocti refuses a change of a task that ended, and the package says why.
        refused = s.run("bots", "task", "T-2", "big", check_status=False)
        check(refused.returncode == 1 and "T-2" in refused.stderr, refused.stderr)
        # An answer to the question of a task goes through `nocti tasks answer`, with the number of the question.
        s.run("bots", "task", "T-1", "answer", "the", "branch", "--json", "v3.6")
        answered = nocti_json("tasks", "show", "T-1")["questions"][0]
        check(answered["answer"] == "the branch --json v3.6", answered)

        # "Answer the question…" of the task menu asks for the answer in a prompt. The keys go through the
        # emulated keyboard of the nested KWin.
        def questions():
            return nocti_json("tasks", "show", "T-1")["questions"]

        def prompt_open():
            """Whether the window shows a prompt: a keybind action fails while it does."""
            probe = subprocess.run([str(binary), "ctl", "action", "scroll_bottom", "--pane", str(first)], env=env,
                                   capture_output=True, text=True, timeout=5)
            return probe.returncode != 0 and "unavailable" in probe.stderr

        def ask_answer():
            """Starts the action with no answer, and waits for its prompt."""
            run = subprocess.Popen([s.aglow, "run", "--pane", str(first), "bots", "task", "T-1", "answer"], env=env,
                                   stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                   text=True)
            s.wait(prompt_open, timeout=20)
            return run

        def ended(run):
            out, err = run.communicate(timeout=30)
            check(run.returncode == 0, f"the run exited {run.returncode}: {err}")
            s.wait(lambda: not prompt_open())
            return out

        s.ctl("focus", "--pane", first)
        desktop.activate()
        check(not prompt_open(), "a prompt is open before the test opens one")
        # A prompt that the owner closes runs nothing.
        asked = ask_answer()
        desktop.key("Escape")
        ended(asked)
        check(questions()[1]["answer"] is None, questions())
        # An empty answer runs nothing.
        asked = ask_answer()
        desktop.key("Return")
        ended(asked)
        check(questions()[1]["answer"] is None, questions())
        # The text of the prompt is one word of the command line of nocti, after "--": its two spaces in a
        # row and its dashes stay in the answer, and the answer goes to the oldest question that has none.
        asked = ask_answer()
        desktop.text("use  --db and -x")
        desktop.key("Return")
        check("T-1: answered" in ended(asked), "the answer of the prompt")
        check(questions()[1]["answer"] == "use  --db and -x" and questions()[2]["answer"] is None, questions())
        # A question that got its answer from another place while the prompt was open: nocti changes
        # nothing and says why, and the package gives that text.
        asked = ask_answer()
        other = subprocess.run([nocti, "tasks", "answer", "--db", str(tasks_db), "T-1", "--question", "3", "--",
                                "yes"], capture_output=True, text=True, timeout=20, env=tool_env)
        check(other.returncode == 0, other.stderr)
        desktop.text("no")
        desktop.key("Return")
        said = ended(asked)
        check("has another answer already" in said, said)
        check(questions()[2]["answer"] == "yes", questions())
        # With no question left, the action says so and opens no prompt.
        refused = s.run("bots", "task", "T-1", "answer", check_status=False)
        check(refused.returncode == 1 and "no question" in refused.stderr, refused.stderr)
        check(not prompt_open(), "a prompt for a task with no question")
        # The task list: Enter on a task opens its actions beside the list, and "Big or small" asks next. The
        # first pane shows no task yet, so the actions of T-1 start with "Big or small" (its questions have
        # their answers).
        listed = subprocess.Popen([s.aglow, "run", "--pane", str(first), "bots", "tasks", "active"], env=env,
                                  stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                  text=True)
        s.wait(prompt_open, timeout=20)
        desktop.text("T-1")
        desktop.key("Return")
        desktop.key("Return")
        # The list closes, and the script opens the next dialog: Big is its first row. The probe cannot tell the
        # two dialogs apart, so it waits for the close first. A close that it misses is a gap of under a second.
        try:
            s.wait(lambda: not prompt_open(), timeout=3)
        except AssertionError:
            pass
        s.wait(prompt_open, timeout=20)
        # The new dialog takes the keys only when its field has the focus, a moment after it shows.
        time.sleep(0.5)
        desktop.key("Return")
        ended(listed)
        check(task("T-1")["size"] == "big", task("T-1"))
        s.run("bots", "task", "T-1", "small")

        # A word that starts with a dash is no bot: it would read as an option of nocti.
        refused = s.run("bots", "task", "T-1", "give", "--db", check_status=False)
        check(refused.returncode == 1 and "id of a bot" in refused.stderr, refused.stderr)
        check(task("T-1")["bot"] == "nocti", task("T-1"))

        # The commands that the package sets at runtime: the slots and the settings of the list.
        listed = s.run("bots", "--help").stdout
        for name in ("slot-holders", "free-slot-1", "set-slot-ask"):
            check(name in listed, listed)
        check("free-slot-2" not in listed, listed)  # a free slot has nothing to stop
        check("Slots 1/2" in s.run("bots", "slot-holders").stdout, "slot-holders")
        s.run("bots", "set-slot-ask")
        check(nocti_json("tasks", "set", "slot-ask") == {"slot-ask": "off"}, "slot-ask after the first run")
        s.run("bots", "set-slot-ask")
        check(nocti_json("tasks", "set", "slot-ask") == {"slot-ask": "on"}, "slot-ask after the second run")
        before = refreshes()
        freed = s.run("bots", "free-slot-1", "yes").stdout
        check("freed slot 1" in freed, freed)
        # The pid of the run that the command saw goes with it, so a run that took the slot since keeps running.
        check("--free 1 --pid 4242" in log_lines(tools / "run-slot.log"), log_lines(tools / "run-slot.log"))
        check(refreshes() == before + 1, log_lines(stubs / "aglow.log"))
        # A slot that became free loses its command at the next read.
        (tools / "slots.json").write_text(json.dumps({"slots": [{"slot": 1, "state": "free"},
                                                                {"slot": 2, "state": "free"}], "waiters": []}))
        s.run("bots", "refresh")
        check("free-slot-1" not in s.run("bots", "--help").stdout, "the command of a free slot")
        gone = s.run("bots", "free-slot-1", "yes", check_status=False)
        check(gone.returncode != 0, "a command that is gone")

        # The request block: a pane whose agent_x_task names a claimed task gets two rows at its top.
        rows = pane(first)["rows"]
        s.ctl("set-user-var", "--pane", first, "agent_x_task=T-1")
        s.wait(lambda: pane(first)["rows"] == rows - 2)
        # A task with no bot has no request block.
        s.ctl("set-user-var", "--pane", first, "agent_x_task=T-3")
        s.wait(lambda: pane(first)["rows"] == rows)
        s.ctl("set-user-var", "--pane", first, "agent_x_task=T-1")
        s.wait(lambda: pane(first)["rows"] == rows - 2)

        # "Open pane" focuses the pane of the task. Nothing else moves the focus.
        second = int(s.ctl("new-tab", "--pane", first))
        s.wait(lambda: pane(second)["focused"])
        s.run("--pane", second, "bots", "refresh")
        check(pane(second)["focused"], "a refresh moved the focus")
        s.run("--pane", second, "bots", "task", "T-1", "pane")
        s.wait(lambda: pane(first)["focused"])
        missing = s.run("bots", "task", "T-3", "pane", check_status=False)
        check(missing.returncode == 1 and "no pane shows T-3" in missing.stderr, missing.stderr)

        # The spawn steps with every choice given: the check of the directory, then the preset of the bot.
        worktree = pw / ".worktrees/obs-check/packaging"
        count = len(s.panes())
        before = refreshes()
        out = s.run("--pane", first, "bots", "spawn", "nocti", "none", worktree).stdout
        check(f"bot=nocti directory={worktree}" in out, out)
        s.wait(lambda: len(log_lines(started)) == 1)
        check(log_lines(started)[0] == f"nocti|{worktree}|", log_lines(started))
        check(len(s.panes()) == count + 1, s.panes())
        check(refreshes() == before + 1, log_lines(stubs / "aglow.log"))
        # A bot whose lock a session holds does not start: a second session of a bot is passive.
        count = len(s.panes())
        with open(data / "state/phee/phee.lock", "w") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            held = s.run("--pane", first, "bots", "spawn", "phee", "T-3", worktree, check_status=False)
            check(held.returncode == 1 and "a session of phee runs already" in held.stderr, held.stderr)
            fcntl.flock(lock, fcntl.LOCK_UN)
        check(len(s.panes()) == count and len(log_lines(started)) == 1, "a bot with a held lock started")
        check(task("T-3")["bot"] == "", task("T-3"))  # the task is not given before the refusal
        # With a task: the task is for the bot, and the bot gets its first prompt.
        s.run("--pane", first, "bots", "spawn", "phee", "T-3", worktree)
        s.wait(lambda: len(log_lines(started)) == 2)
        check(log_lines(started)[1] == f"phee|{worktree}|Claim the task T-3 of the shared task list with "
              "task_claim, and do it.", log_lines(started))
        check(task("T-3")["bot"] == "phee" and task("T-3")["state"] == "open", task("T-3"))
        # A directory that fails the check starts nothing: the main checkout of a repository.
        count = len(s.panes())
        failed = s.run("--pane", first, "bots", "spawn", "nocti", "none", pw / "Afterglow", check_status=False)
        check(failed.returncode == 1 and "the check failed" in failed.stderr, failed.stderr)
        check(len(s.panes()) == count and len(log_lines(started)) == 2, "a failed check started a bot")
        # A bot with no preset, and a bot that the list does not know.
        failed = s.run("--pane", first, "bots", "spawn", "tavi", "none", worktree, check_status=False)
        check(failed.returncode == 1, failed.stderr)
        failed = s.run("--pane", first, "bots", "spawn", "wisp", "none", worktree, check_status=False)
        check(failed.returncode == 1 and "wisp is no bot of the task list" in failed.stderr, failed.stderr)
        # A preset with the place "detached" starts the bot in a mux session that no window shows, with the
        # variables of the preset given by env.
        (worktree / ".agents").mkdir(exist_ok=True)
        count = len(s.panes())
        out = s.run("--pane", first, "bots", "spawn", "aster", "none", worktree).stdout
        check(f"session=aster bot=aster directory={worktree}" in out, out)
        check(len(s.panes()) == count, "a detached start opened a pane")
        detached = [line for line in log_lines(stubs / "afterglow.log") if line.startswith("mux new")]
        check(detached == [f"mux new --name aster --detach --agent --cwd {worktree} -- /bin/sh -c {bot_command[2]} "
                           f"{started}"], detached)
        # The variables of the preset reach the session through the environment of `afterglow mux new`.
        given = (stubs / "afterglow.env").read_text() if (stubs / "afterglow.env").exists() else ""
        check("RUN_SLOT_HOLDER=aster" in given and "AFTERGLOW_AGENT_NAME=aster" in given, given)

        # The configuration of a bot, from the list and the ask rules.
        shown = s.run("bots", "bot-config", "phee").stdout
        check("bot         phee · claude-2 · claude" in shown and "ask before  a tag" in shown, shown)
        refused = s.run("bots", "bot-config", "Bad Bot", check_status=False)
        check(refused.returncode == 1 and "id of a bot" in refused.stderr, refused.stderr)

        # No call of the package reached the Afterglow programs for anything but the refresh and the list of panes.
        check(set(log_lines(stubs / "aglow.log")) == {"run agent-fleet refresh"}, log_lines(stubs / "aglow.log"))
        check({line for line in log_lines(stubs / "afterglow.log") if not line.startswith("mux new --name aster ")}
              <= {"ctl ls --json", "mux ls --json"}, log_lines(stubs / "afterglow.log"))
        check((s.script("bots") or {}).get("status") == "active", s.script("bots"))
        print("The bots package passed.")
    except BaseException:
        print(s.log_text(4000), file=sys.stderr)
        raise
    finally:
        s.close()
