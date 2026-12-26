-- SPDX-FileCopyrightText: 2026 Phosphor Works Team
-- SPDX-License-Identifier: GPL-3.0-or-later

-- The entry module of bots: the bottom panel, the request block of a pane,
-- the task list, the commands of the palette and the spawn steps. It reads
-- the state of the bots from `nocti fleet ...`, and it changes a task only
-- through `nocti tasks ...`. `view.luau` holds what it shows, as values.
-- These pages of Afterglow tell the manifest fields and the API:
-- https://github.com/phosphorworks/Afterglow/blob/main/docs/PACKAGES.md
-- https://github.com/phosphorworks/Afterglow/blob/main/docs/SCRIPTING.md
local json = require("json")
local theme = require("theme")
local view = require("view")

local script = {}

local PanelDock = "bots-panel"
local RequestDock = "bots-request"
local RefreshTimer = "bots-refresh"
-- nocti starts two tools of the workspace at most, each for 2 seconds at most.
local NoctiMs = 8000

-- The options, read by readConfig.
local config: any = {}
-- The last answer of `nocti fleet panel`, and why there is none.
local panel: any = nil
local problem: string? = "no state of the bots yet"
local activeTab = "slots"
-- By tab: the first data row that shows, from 0.
local scrolls: { [string]: number } = {}
local shown = true
-- By pane: the task of its `agent_x_task` variable, known worker panes, the request block that it shows, and whether it ever got one.
local taskPanes: { [number]: string } = {}
local workerPanes: { [number]: boolean } = {}
local lined: { [number]: string } = {}
local hadLine: { [number]: boolean } = {}
-- By window: the panel that it shows, as one text.
local docked: { [number]: string } = {}
-- The commands of the last set_commands, by name, and their key.
local commands: { [string]: any } = {}
local commandsKey = ""
-- A number for the name of each task, so that two runs never share a name.
local serial = 0
local refreshing = false

local function add(out: { any }, effect: any)
    if effect ~= nil then
        table.insert(out, effect)
    end
end

local function text(value: any, fallback: string): string
    return if type(value) == "string" and value ~= "" then value else fallback
end

local function validPaneId(value: any): number?
    if type(value) == "number" and value > 0 and value == math.floor(value) and value < math.huge then
        return value
    end
    return nil
end

local function trimClean(value: string, limit: number): string
    return string.match(view.clean(value, limit), "^%s*(.-)%s*$") or ""
end

local function readConfig(raw: any)
    local options = if type(raw) == "table" then raw else {}
    local seconds = if type(options.refresh_seconds) == "number" then options.refresh_seconds else 15
    config = {
        nocti = text(options.nocti, "nocti"),
        tasks_db = text(options.tasks_db, ""),
        work_root = text(options.work_root, ""),
        refresh_seconds = math.clamp(math.floor(seconds), 5, 300),
        panel = options.panel ~= false,
        request_lines = options.request_lines ~= false,
        forge = text(options.forge, "https://github.com/phosphorworks"),
        bots = if type(options.bots) == "table" then options.bots else {},
        panel_tab = if view.isTab(options.panel_tab) then options.panel_tab else "slots",
    }
end

-- The command line of nocti for @p words. @p db adds the task list of the
-- `tasks_db` option, and @p root the folder of the `work_root` option.
local function nocti(words: { string }, db: boolean, root: boolean): { string }
    local argv = { config.nocti }
    for _, word in ipairs(words) do
        table.insert(argv, word)
    end
    if db and config.tasks_db ~= "" then
        table.insert(argv, "--db")
        table.insert(argv, config.tasks_db)
    end
    if root and config.work_root ~= "" then
        table.insert(argv, "--root")
        table.insert(argv, config.work_root)
    end
    return argv
end

-- Runs a command with no shell and waits for it. Returns its result, or
-- nil and why it failed, as one line. The third value is the terminal after
-- the run. The fourth value is the output of a failed process (stdout,
-- stderr, exit_code), or an empty table.
local function run(name: string, argv: { string }, options: any?): (any, string?, any, any)
    local data, err, event
    -- Afterglow applies 20 effects of a script in each second. A run past them waits for the next second.
    for attempt = 1, 4 do
        serial += 1
        data, err, event = afterglow.await(afterglow.exec("bots-" .. name .. ":" .. tostring(serial), argv, options or { timeout_ms = NoctiMs }))
        if data or not err or err.code ~= "rate_limited" or attempt == 4 then
            break
        end
        afterglow.sleep(1100)
    end
    local terminal = event and event.terminal or nil
    if data then
        return data, nil, terminal
    end
    local printed = event and type(event.data) == "table" and event.data or {}
    -- Without the colors of --color: the error is plain text.
    local said = (string.gsub((type(printed.stderr) == "string" and printed.stderr or "") .. " " .. (type(printed.stdout) == "string" and printed.stdout or ""), "\27%[[%d;]*m", ""))
    said = view.clean(said, 400)
    said = string.match(said, "^%s*(.-)%s*$") or ""
    local code = err and err.code or ""
    local why = if code == "spawn_failed"
        then argv[1] .. " did not start"
        elseif code == "timeout" then argv[1] .. " took too long"
        elseif code == "process_failed" and said ~= "" then said
        elseif err and type(err.message) == "string" then view.clean(err.message, 200)
        else "no result"
    return nil, why, terminal, printed
end

-- Runs `nocti fleet WHAT` and reads its JSON. Returns the value, or nil and why.
local function fleet(what: { string }): (any, string?, any)
    local words = { "fleet" }
    for _, word in ipairs(what) do
        table.insert(words, word)
    end
    local data, why, terminal = run("fleet", nocti(words, true, true), { timeout_ms = NoctiMs, max_bytes = json.MaxBytes })
    if not data then
        return nil, why, terminal
    end
    local value, wrong = json.decode(data.stdout)
    if type(value) ~= "table" then
        return nil, "nocti printed no JSON: " .. (wrong or "no object"), terminal
    end
    return value, nil, terminal
end

-- The focused pane of @p window, or any of its panes while the focus moves.
local function windowPane(terminal: any, window: any): any
    local any
    for _, pane in ipairs(terminal.panes) do
        if pane.id == window.active_pane then
            return pane
        end
        if pane.window == window.id then
            any = any or pane
        end
    end
    return any
end

-- A returned list takes 64 effects. A draw sends fewer, so that the effects of its caller have room. What
-- does not fit goes out at the next draw.
local MaxDraw = 40

-- The effects that make every window and pane show the state: the bottom
-- panel, the request blocks and the commands of the palette. An area or a
-- list of commands that did not change is not sent again. With @p resend,
-- all of it goes out again: Afterglow can refuse an effect (a limit of
-- effects in a second, a pane that closed), and tells a draw nothing of it.
local resendFrom = 0

local function redraw(terminal: any, resend: boolean?): { any }
    local out: { any } = {}
    if type(terminal) ~= "table" then
        return out
    end
    local liveWindows: { [number]: boolean } = {}
    -- The colors of each window, from its theme.
    local colorsOf: { [number]: view.Colors } = {}
    for _, window in ipairs(terminal.windows) do
        liveWindows[window.id] = true
        colorsOf[window.id] = theme.derive(window.theme)
    end
    for _, window in ipairs(terminal.windows) do
        local pane = windowPane(terminal, window)
        local colors = colorsOf[window.id]
        -- The columns of the tab fit the width of each window.
        local lines = view.panelLines(panel, activeTab, scrolls[activeTab] or 0, problem, window.cols, colors)
        local fill = colors.roles.bar_bg
        local key = fill .. json.encode(lines)
        if #out >= MaxDraw then
            break
        elseif pane and shown and (resend or docked[window.id] ~= key) then
            add(out, afterglow.dock(pane, { id = PanelDock, edge = "bottom", size = 2 + view.DataRows, fill = fill, lines = lines }))
            docked[window.id] = key
        elseif pane and not shown and docked[window.id] ~= nil and (resend or docked[window.id] ~= "") then
            add(out, afterglow.undock(pane, PanelDock))
            -- An empty entry stays until the next full draw, which sends the removal one more time.
            docked[window.id] = if resend then nil else ""
        end
    end
    for id in pairs(docked) do
        if not liveWindows[id] then
            docked[id] = nil
        end
    end

    local livePanes: { [number]: boolean } = {}
    -- Two passes: first the panes whose line changed, then the lines that go out again. So a full draw
    -- with many panes never keeps a changed line back.
    local drawn: { [number]: boolean } = {}
    local count = #terminal.panes
    for pass = 1, 2 do
        -- The second pass starts after the pane that the last full draw ended at: with more panes than a
        -- draw sends, each pane gets its turn.
        local first = if pass == 2 and resend and count > 0 then resendFrom % count else 0
        for step = 1, count do
            local index = (first + step - 1) % count + 1
            local pane = terminal.panes[index]
            livePanes[pane.id] = true
            local task = taskPanes[pane.id]
            -- A pane of a window that the snapshot does not list has no colors, so it gets no line.
            local colors = colorsOf[pane.window]
            local request = if config.request_lines and task and colors then view.request(panel, task) else nil
            local wanted = if request then task .. "\1" .. request.line .. "\1" .. request.text .. "\1" .. request.state .. "\1" .. colors.key else nil
            local due = if pass == 1 then wanted ~= lined[pane.id] else resend and wanted == lined[pane.id] and (request ~= nil or hadLine[pane.id] == true)
            if due and not drawn[pane.id] and #out < MaxDraw then
                drawn[pane.id] = true
                if pass == 2 then
                    resendFrom = index
                end
                if request then
                    add(out, afterglow.dock(pane, { id = RequestDock, edge = "top", scope = "pane", size = 2, fill = colors.roles.header_bg, lines = view.requestLines(task, request, colors) }))
                    hadLine[pane.id] = true
                else
                    add(out, afterglow.undock(pane, RequestDock, "pane"))
                    -- After a removal, one full draw sends the removal one more time, and then no more.
                    hadLine[pane.id] = if pass == 1 and hadLine[pane.id] then true else nil
                end
                lined[pane.id] = wanted
            end
        end
    end
    -- The task of a pane goes only when the pane closes (on_pane_closed): this snapshot can be older than a pane.
    for _, byPane in ipairs({ lined, hadLine } :: { any }) do
        for id in pairs(byPane) do
            if not livePanes[id] then
                byPane[id] = nil
            end
        end
    end

    local nextCommands = view.runtimeCommands(panel)
    local nextKey = view.commandsKey(nextCommands)
    if nextKey ~= commandsKey or resend then
        add(out, afterglow.set_commands(view.commandSpecs(nextCommands)))
        commands, commandsKey = nextCommands, nextKey
    end
    return out
end

-- Waits until no read of the state runs, for 10 seconds at most.
local function settled()
    for _ = 1, 50 do
        if not refreshing then
            return
        end
        afterglow.sleep(200)
    end
end

-- Reads the state of the bots again, and draws it. While a read runs, a
-- second call reads nothing: a caller that needs the new state waits with
-- settled() first. @p resend sends every area again (see redraw). The second
-- value tells whether this call read the state: false while another read
-- runs, and when nocti gave none. Then `panel` is the state of an older read.
local function refresh(terminal: any, resend: boolean?): ({ any }, boolean)
    if refreshing then
        return {}, false
    end
    refreshing = true
    local data, why, after = run("fleet", nocti({ "fleet", "panel" }, true, true), { timeout_ms = NoctiMs, max_bytes = json.MaxBytes })
    -- The flag is down before any work that can fail: a handler that stops here must not stop every later read.
    refreshing = false
    if data then
        local value, wrong = json.decode(data.stdout)
        if type(value) == "table" then
            panel, problem = value, nil
            if type(value.tasks) == "table" then
                for _, t in ipairs(value.tasks) do
                    if type(t) == "table" and t.spawn_state ~= "exited" and t.spawn_state ~= "failed" then
                        local paneId = validPaneId(t.worker_pane)
                        if paneId then
                            workerPanes[paneId] = true
                        end
                    end
                end
            end
        else
            problem = "no state of the bots: nocti printed no JSON (" .. (wrong or "no object") .. ")"
        end
    else
        problem = "no state of the bots: " .. (why or "no result")
    end
    return redraw(after or terminal, resend), problem == nil
end

-- The tasks of the panes that closed go. Only a handler that did not wait calls it: its snapshot is as new as
-- every entry. Afterglow can drop an on_pane_closed of a busy script, so that event alone is not enough.
local function prune(terminal: any)
    if type(terminal) ~= "table" then
        return
    end
    local live: { [number]: boolean } = {}
    for _, pane in ipairs(terminal.panes) do
        live[pane.id] = true
    end
    for id in pairs(taskPanes) do
        if not live[id] then
            taskPanes[id] = nil
        end
    end
    for id in pairs(workerPanes) do
        if not live[id] then
            workerPanes[id] = nil
        end
    end
end

-- After an action of the package: Agent Fleet reads its sections again, and
-- so does the package. No window of Agent Fleet is no error. The second
-- value tells whether the package read its state (see refresh).
local function changed(terminal: any): ({ any }, boolean)
    local _, _, after = run("refresh", { "aglow", "run", "agent-fleet", "refresh" }, { timeout_ms = 5000 })
    settled()
    return refresh(after or terminal)
end

-- Writes @p said to the output of the run of @p ev. A click on an area has no run, and writes nothing.
local function say(out: { any }, ev: any, said: string)
    if ev.run ~= nil then
        add(out, afterglow.output(ev, said))
    end
end

local function fail(ev: any, message: string, code: number?): { any }
    return { afterglow.output_error(ev, message .. "\n"), afterglow.exit(ev, code or 1) }
end

-- Whether the run has a client that reads its output.
local function hasClient(ev: any): boolean
    return ev.source == "shell" or ev.source == "remote"
end

-- Opens a dialog or a menu and waits for the choice. Returns the choice, or
-- nil when the owner closed it, or nil and why it did not open.
local function ask(effect: any): (any, string?)
    local data, err = afterglow.await(effect)
    if data then
        return data, nil
    end
    if err and err.code ~= "cancelled" then
        return nil, "the dialog did not open: " .. view.clean(if type(err.message) == "string" then err.message else tostring(err.code), 200)
    end
    return nil, nil
end

-- A pane that a dialog can open on, or nil.
local function dialogPane(ev: any): any
    return if type(ev.pane) == "table" and ev.pane.window ~= nil then ev.pane else nil
end

-- The largest pager popup, as a percentage of the pane's grid. A shorter or
-- narrower text gets a smaller popup.
local PagerWidth, PagerHeight = 90, 90

-- The most columns of text in a pager popup over @p pane: the largest popup
-- less its border.
local function pagerColumns(pane: any): number?
    if type(pane) ~= "table" or type(pane.cols) ~= "number" then
        return nil
    end
    -- One more cell than the border, for the rounding of the percentage.
    -- nocti takes a width from 20 to 1000.
    return math.clamp(math.floor(pane.cols * PagerWidth / 100) - 3, 20, 1000)
end

-- Shows @p text in `less -R` in a popup over @p pane, with @p title in its
-- top edge and the keys of the pager in its bottom edge. The popup takes the
-- size of the text, up to PagerWidth and PagerHeight. Waits until the
-- owner closes it. Returns why it did not open, and whether it was canceled
-- (by the host, a cancel of the run or a time limit) instead of closed.
local function pager(pane: any, text: string, title: string): (string?, boolean)
    -- -c paints from the top line: without it, less scrolls a short text up from the bottom of the popup.
    -- -~ leaves the lines after the end empty.
    -- less keeps the last row for its prompt: an empty line more gives the
    -- fit a row for it.
    local shown = if string.sub(text, -1) == "\n" then text .. "\n" else text .. "\n\n"
    local _, err = afterglow.await(afterglow.overlay(pane, { "less", "-R", "-c", "-~" }, {
        stdin = shown,
        capture = "none",
        title = title,
        footer = "q close · ↑ ↓ scroll",
        width = "fit",
        height = "fit",
        max_width = tostring(PagerWidth) .. "%",
        max_height = tostring(PagerHeight) .. "%",
        -- The options of the user's LESS can end the pager at once for a short text.
        env = { LESS = false },
    }))
    if err and err.code == "cancelled" then
        return nil, true
    end
    if err then
        return "the pager did not open: " .. view.clean(err.message, 200), false
    end
    return nil, false
end

-- The tasks of the list for @p filter (all, active or today) and the bots
-- that take a task. Nil and why when nocti gave none.
local function readTasks(filter: string): (any, string?)
    local data, why = fleet({ "tasks", "--" .. filter })
    if not data then
        return nil, why
    end
    return { tasks = view.tasks(data), bots = view.bots(data.bots) }, nil
end

-- The pane of the task @p task: of two panes, the one with the lower id.
local function paneOfTask(task: string): number?
    local found: number? = nil
    for pane, shownTask in pairs(taskPanes) do
        if shownTask == task and (not found or pane < found) then
            found = pane
        end
    end
    return found
end

-- Runs one action on @p task (a record of view.tasks): pane, messages,
-- answer (with @p argument, the answer, or a prompt for it), big, small,
-- give (with the bot), pr (with the place of the pull request, 1 by
-- default), directory and cancel. Returns the effects, and why
-- the action failed.
local function taskAction(ev: any, task: any, action: string, argument: string?): ({ any }, string?)
    local out: { any } = {}
    local pane = dialogPane(ev)
    if action == "pane" then
        local target = paneOfTask(task.id)
        if not target then
            return out, "no pane shows " .. task.id .. ": the bot sets agent_x_task when it claims the task"
        end
        -- The owner asked for this pane: the one place where the package moves the focus.
        add(out, afterglow.focus(target))
        return out, nil
    elseif action == "messages" then
        local popup = not hasClient(ev) and pane ~= nil
        local words = { "tasks", "show", task.id }
        -- In the popup: two columns as wide as its text, and the colors for less -R.
        local columns = if popup then pagerColumns(pane) else nil
        if columns then
            table.insert(words, "--width")
            table.insert(words, tostring(columns))
        end
        if popup then
            table.insert(words, "--color")
        end
        local data, why = run("show", nocti(words, true, true), { timeout_ms = NoctiMs, max_bytes = 262144 })
        if not data then
            return out, why
        end
        if not popup then
            say(out, ev, data.stdout)
            return out, nil
        end
        return out, (pager(pane, data.stdout, "nocti tasks show " .. task.id .. " | less"))
    elseif action == "pr" then
        local pr = task.prs[tonumber(argument or "1") or 1]
        if not pr then
            return out, task.id .. " has no such pull request"
        end
        local url = view.pullUrl(config.forge, pr)
        if not url then
            return out, 'the option "forge" is no https address with one path part, or ' .. pr .. " is no REPO#N"
        end
        add(out, afterglow.open_url(url))
        return out, nil
    elseif action == "directory" then
        if string.sub(task.directory, 1, 1) ~= "/" then
            return out, task.id .. " has no directory"
        end
        if not pane then
            return out, "no pane to open the tab from"
        end
        add(out, afterglow.new_tab(pane, task.directory))
        return out, nil
    end

    local words: { string }
    local argv: { string }? = nil
    if action == "answer" then
        if not task.question then
            return out, task.id .. " has no question that waits for an answer"
        end
        local answer = argument
        if not answer or answer == "" then
            if not pane then
                return out, "answer needs the answer"
            end
            local typed, why = ask(afterglow.prompt(pane, view.clean(task.id .. ": " .. task.question_text, 300)))
            if not typed then
                return out, why
            end
            answer = typed.text
        end
        answer = string.match(view.clean(answer, 2000), "^%s*(.-)%s*$") or ""
        if answer == "" then
            return out, nil
        end
        -- The options stand before the text: after "--", every word is the answer.
        argv = nocti({ "tasks", "answer" }, true, false)
        for _, word in ipairs({ task.id, "--question", tostring(task.question), "--", answer }) do
            table.insert(argv :: { string }, word)
        end
        words = {}
    elseif action == "big" or action == "small" then
        words = { "tasks", "route", task.id, action }
    elseif action == "give" then
        local bot = view.botId(argument)
        if not bot then
            return out, "give needs the id of a bot"
        end
        words = { "tasks", "give", task.id, bot }
    elseif action == "cancel" then
        words = { "tasks", "cancel", task.id }
    else
        return out, '"' .. view.clean(action, 40) .. '" is not pane, messages, answer, big, small, give, pr, directory or cancel'
    end
    local data, why, terminal = run("tasks", argv or nocti(words, true, false))
    if not data then
        return out, why
    end
    say(out, ev, data.stdout)
    -- nocti says what an answer did: "answered", or why it changed nothing (the question has an answer
    -- already, or is gone). A run with no client drops its output, so a notice tells it.
    if action == "answer" and not hasClient(ev) then
        add(out, afterglow.notify(task.id, string.match(view.clean(data.stdout, 400), "^%s*(.-)%s*$") or "", pane))
    end
    for _, effect in ipairs(changed(terminal or ev.terminal)) do
        add(out, effect)
    end
    return out, nil
end

-- Asks on @p pane whether to cancel @p task. Returns true for yes, or false
-- and why the dialog closed.
local function confirmCancel(pane: any, task: any): (boolean, string?)
    local sure, why = ask(afterglow.select(pane, "Cancel " .. task.id .. "?", {
        { id = "no", title = "No, keep " .. task.id },
        { id = "yes", title = "Yes, cancel " .. task.id, tone = "error" },
    }))
    return sure ~= nil and sure.id == "yes", why
end

-- Opens the menu of @p task on @p pane and runs the chosen action. @p at is
-- where the menu opens: "pointer" after a click, "cursor" after a dialog.
local function taskMenu(ev: any, pane: any, task: any, bots: { string }, at: string): ({ any }, string?)
    local choice, closed = ask(afterglow.menu(pane, view.taskMenu(task, bots, paneOfTask(task.id) ~= nil, config.forge), { at = at }))
    if not choice or type(choice.id) ~= "string" then
        return {}, closed
    end
    local action, argument = string.match(choice.id, "^([a-z]+):(.+)$")
    if not action then
        action = choice.id
    end
    if action == "cancel" then
        local sure, why = confirmCancel(pane, task)
        if not sure then
            return {}, why
        end
    end
    return taskAction(ev, task, action, argument)
end

-- Runs the action @p action of the actions panel of @p task: `size` and
-- `give` ask for big or small and for the bot first, and `cancel` asks
-- whether to cancel.
local function panelAction(ev: any, pane: any, task: any, bots: { string }, action: string): ({ any }, string?)
    local name, argument = string.match(action, "^([a-z]+):(.+)$")
    if not name then
        name = action
    end
    if name == "size" then
        local size, why = ask(afterglow.select(pane, task.id .. " · big or small", {
            { id = "big", title = "Big", detail = "a bot with a plan and a review" },
            { id = "small", title = "Small", detail = "one bot, no plan" },
        }))
        if not size then
            return {}, why
        end
        return taskAction(ev, task, size.id, nil)
    elseif name == "give" then
        local items = {}
        for _, bot in ipairs(bots) do
            table.insert(items, { id = bot, title = view.displayName(bot), detail = if bot == task.bot then "has it now" else nil })
        end
        local bot, why = ask(afterglow.select(pane, task.id .. " · give to bot", items))
        if not bot then
            return {}, why
        end
        return taskAction(ev, task, "give", bot.id)
    elseif name == "cancel" then
        local sure, why = confirmCancel(pane, task)
        if not sure then
            return {}, why
        end
    end
    return taskAction(ev, task, name, argument)
end

-- The task list: a dialog with one row for each task of @p filter. Enter on a
-- task opens its actions beside the list.
local function chooseTask(ev: any, filter: string): ({ any }, string?)
    local pane = dialogPane(ev)
    local list, why = readTasks(filter)
    if not list then
        return {}, why
    end
    if hasClient(ev) and ev.args[1] == "print" then
        local lines = {}
        for _, task in ipairs(list.tasks) do
            table.insert(lines, task.title)
        end
        return { afterglow.output(ev, if #lines > 0 then table.concat(lines, "\n") .. "\n" else "no tasks\n") }, nil
    end
    if not pane then
        return {}, "no pane to open the task list on"
    end
    local items = view.taskItems(list.tasks)
    if not items then
        return { afterglow.notify("Tasks", "The task list has no task for this filter.", pane) }, nil
    end
    local byId: { [string]: any } = {}
    for _, task in ipairs(list.tasks) do
        byId[task.id] = task
    end
    for _, item in ipairs(items) do
        item.actions = view.taskActions(byId[item.id], list.bots, paneOfTask(item.id) ~= nil, config.forge)
    end
    local titles = { all = "Tasks: all", active = "Tasks: active", today = "Tasks: done today" }
    local chosen, closed = ask(afterglow.select(pane, titles[filter] .. " · from nocti fleet tasks", items, {
        note = "Filters in the palette: Tasks: all, active, done today.",
        hints = {
            { keys = "↑ ↓", label = "move" },
            { keys = "enter", label = "actions" },
            { keys = "esc", label = "close" },
        },
    }))
    if not chosen or type(chosen.action) ~= "table" or type(chosen.action.id) ~= "string" then
        return {}, closed
    end
    local task = byId[chosen.id]
    if not task then
        return {}, nil
    end
    return panelAction(ev, pane, task, list.bots, chosen.action.id)
end

-- The task @p id of the list, with the bots, or nil and why. It asks
-- nocti for this one task, because the list can be long.
local function findTask(id: string): (any, { string }, string?)
    local data, why = fleet({ "tasks", "--id", id })
    if not data then
        return nil, {}, why
    end
    local list = { tasks = view.tasks(data), bots = view.bots(data.bots) }
    for _, task in ipairs(list.tasks) do
        if task.id == id then
            return task, list.bots, nil
        end
    end
    return nil, {}, id .. " is not in the task list"
end

-- Stops the run that holds a build slot, with `run-slot --free`. @p known
-- is the command of the palette: its `slot`, and the `holder` that its title
-- named. The package reads the slots again first, and stops nothing when
-- the slot has another holder or another run now. `--pid` gives run-slot the
-- pid of that run, so a run that takes the slot later keeps running. A run
-- with no client asks first.
local function freeSlot(ev: any, known: any, sure: boolean): ({ any }, string?)
    settled()
    local out, read = refresh(ev.terminal)
    -- Without a new read, the slots are those that the command came from: the check below would always pass.
    if not read then
        return out, "the slots could not be read again (" .. (problem or "another read still runs") .. "): nothing stops"
    end
    local tool = type(panel) == "table" and type(panel.tools) == "table" and panel.tools.run_slot or nil
    if type(tool) ~= "string" or string.sub(tool, 1, 1) ~= "/" then
        return out, "the folder of the repositories is not known: set the work_root option, or `nocti tasks set work-root DIR`"
    end
    local now = view.runtimeCommands(panel)["free-slot-" .. tostring(known.slot)]
    if not now then
        return out, string.format("slot %d has no run that this command can stop now", known.slot)
    elseif now.holder ~= known.holder then
        return out, string.format("slot %d has another holder now (%s): nothing stops", known.slot, if now.holder ~= "" then now.holder else "no name")
    elseif known.pid ~= nil and now.pid ~= known.pid then
        return out, string.format("slot %d has another run now: nothing stops", known.slot)
    elseif now.pid == nil then
        return out, string.format("slot %d names no pid: nothing stops", known.slot)
    end
    local holder = if known.holder ~= "" then known.holder else "no name"
    if not sure then
        local pane = dialogPane(ev)
        if not pane then
            return out, "no pane to ask on: give `yes` to stop the run"
        end
        local answer, why = ask(afterglow.select(pane, string.format("Stop the run of %s that holds slot %d?", holder, known.slot), {
            { id = "no", title = "No" },
            { id = "yes", title = string.format("Yes, free slot %d (%s)", known.slot, holder) },
        }))
        if not answer or answer.id ~= "yes" then
            return out, why
        end
    end
    local data, why, terminal = run("free", { tool, "--free", tostring(known.slot), "--pid", tostring(now.pid) }, { timeout_ms = 30000 })
    for _, effect in ipairs(changed(terminal or ev.terminal)) do
        add(out, effect)
    end
    if not data then
        return out, why
    end
    local said = view.clean(data.stdout .. " " .. data.stderr, 400)
    say(out, ev, said .. "\n")
    if not hasClient(ev) then
        add(out, afterglow.notify(string.format("Slot %d", known.slot), said, dialogPane(ev)))
    end
    return out, nil
end

-- The configuration of a bot in a pager over the pane: `nocti config BOT`,
-- with the ask rules of its preset. With no bot in @p args, a dialog asks
-- for one.
local function botConfig(ev: any): ({ any }, string?)
    local out: { any } = {}
    local pane = dialogPane(ev)
    local botId = view.botId(ev.args[1])
    if ev.args[1] and not botId then
        return out, "the argument is the id of a bot"
    end
    if not botId then
        if not pane then
            return out, "name a bot: no pane to ask on"
        end
        local data, why = fleet({ "spawn" })
        if not data then
            return out, why
        end
        local items = {}
        if type(data.bots) == "table" then
            for _, bot in ipairs(data.bots) do
                local id = type(bot) == "table" and view.botId(bot.id) or nil
                if id and #items < 32 then
                    table.insert(items, { id = id, title = view.displayName(id) })
                end
            end
        end
        if #items == 0 then
            return out, "the task list knows no bot yet"
        end
        local chosen, closed = ask(afterglow.select(pane, "Configuration of a bot", items, {
            note = "From the task list and the ask rules of the bot. The spawn steps do not change it.",
        }))
        if not chosen then
            return out, closed
        end
        botId = chosen.id
    end
    local words = { "config", botId :: string }
    local preset = view.preset(config.bots, botId :: string)
    if preset and preset.ask_rules then
        table.insert(words, "--rules")
        table.insert(words, preset.ask_rules)
    end
    local popup = not hasClient(ev) and pane ~= nil
    -- In the popup: lines as wide as its text, and the colors for less -R.
    local columns = if popup then pagerColumns(pane) else nil
    if columns then
        table.insert(words, "--width")
        table.insert(words, tostring(columns))
    end
    if popup then
        table.insert(words, "--color")
    end
    local data, why = run("config", nocti(words, true, false), { timeout_ms = NoctiMs, max_bytes = 65536 })
    if not data then
        return out, why
    end
    if not popup then
        say(out, ev, data.stdout)
        return out, nil
    end
    return out, (pager(pane, data.stdout, view.displayName(botId :: string) .. "'s configuration · env file and ask rules"))
end

-- The directory of a new bot: the worktree of a new change set, an existing
-- worktree or the workspace checkout. Nil with no reason when the owner
-- closed a dialog.
local function chooseDirectory(pane: any, data: any, step: string): (string?, string?)
    local worktrees = {}
    if type(data.worktrees) == "table" then
        for _, worktree in ipairs(data.worktrees) do
            if type(worktree) == "table" and type(worktree.path) == "string" and string.sub(worktree.path, 1, 1) == "/" and #worktrees < 400 then
                table.insert(worktrees, { id = tostring(#worktrees + 1), title = text(view.clean(worktree.title, 200), view.clean(worktree.path, 200)), path = worktree.path })
            end
        end
    end
    local items = {}
    if type(data.change) == "string" and type(data.root) == "string" and data.root ~= "" then
        table.insert(items, { id = "new", title = "New change set…" })
    end
    if #worktrees > 0 then
        table.insert(items, { id = "existing", title = string.format("Existing worktree… (%d)", #worktrees) })
    end
    if type(data.workspace) == "string" then
        table.insert(items, { id = "workspace", title = "workspace/ (work across repositories, and the tooling)" })
    end
    if #items == 0 then
        return nil, "the folder of the repositories is not known: set the work_root option, or `nocti tasks set work-root DIR`"
    end
    local kind, closed = ask(afterglow.select(pane, step, items, {
        note = "A new change set runs tools/change start before the bot starts.",
    }))
    if not kind then
        return nil, closed
    end
    if kind.id == "workspace" then
        return data.workspace, nil
    elseif kind.id == "existing" then
        local picked, why = ask(afterglow.select(pane, "Spawn a bot · Worktree", worktrees))
        local worktree = picked and worktrees[tonumber(picked.id) or 0] or nil
        return if worktree then worktree.path else nil, why
    end
    local named, unnamed = ask(afterglow.prompt(pane, "4 · Change set name and repositories", "", {
        note = "The name, then the repositories, with spaces between: fix-x PlasmaZones. It runs tools/change start NAME REPO... before the start.",
    }))
    if not named then
        return nil, unnamed
    end
    local first, rest = string.match(named.text, "^[%s,]*([^%s,]*)(.*)$")
    local set = view.setName(first)
    if not set then
        return nil, "the name of a change set has letters, digits, ., _ and -, with a letter or a digit first"
    end
    local repos = view.repoNames(rest)
    if not repos then
        return nil, "give the name of the change set, then 1 to 16 names of repositories, with spaces between them"
    end
    local argv = { data.change, "start", set }
    for _, repo in ipairs(repos) do
        table.insert(argv, repo)
    end
    local made, why = run("change", argv, { cwd = data.workspace, timeout_ms = 120000 })
    if not made then
        return nil, "tools/change start failed: " .. (why or "no result")
    end
    local repo = repos[1]
    if #repos > 1 then
        local places = {}
        for _, name in ipairs(repos) do
            table.insert(places, { id = name, title = set .. "/" .. name })
        end
        local place, unplaced = ask(afterglow.select(pane, "Spawn a bot · Worktree of " .. set, places))
        if not place then
            return nil, unplaced
        end
        repo = place.id
    end
    return data.root .. "/.worktrees/" .. set .. "/" .. repo, nil
end

-- Releases an active SQLite spawning lease on @p task owned by @p botId idempotently.
local function releaseSpawnLease(task: string?, botId: string?, state: string, reason: string, noFleetRefresh: boolean?)
    if not task then
        return
    end
    local words = { "tasks", "worker", task, "--release", "--state", state }
    if botId and botId ~= "" then
        table.insert(words, "--bot")
        table.insert(words, botId)
    end
    local cleanReason = trimClean(reason, 120)
    if cleanReason ~= "" then
        table.insert(words, "--reason")
        table.insert(words, cleanReason)
    end
    local options: any = { timeout_ms = NoctiMs, max_bytes = 4096 }
    if noFleetRefresh then
        options.env = { NOCTI_FLEET_REFRESH = "0" }
    end
    run("worker-release", nocti(words, true, false), options)
end

-- Marks a task's worker spawn as failed when no spawning lease was held (manual spawn after `give`).
local function recordWorkerFailed(task: string?, reason: string, noFleetRefresh: boolean?)
    if not task then
        return
    end
    local words = { "tasks", "worker", task, "--state", "failed" }
    local cleanReason = trimClean(reason, 120)
    if cleanReason ~= "" then
        table.insert(words, "--reason")
        table.insert(words, cleanReason)
    end
    local options: any = { timeout_ms = NoctiMs, max_bytes = 4096 }
    if noFleetRefresh then
        options.env = { NOCTI_FLEET_REFRESH = "0" }
    end
    run("worker-fail", nocti(words, true, false), options)
end

-- Records the running worker pane or detached mux session for @p task so pane close and reconciliation track it.
local function recordWorkerRunning(task: string?, paneId: number?, session: string?)
    if not task then
        return
    end
    local validPane = validPaneId(paneId)
    local words = { "tasks", "worker", task, "--state", "running" }
    if validPane then
        workerPanes[validPane] = true
        table.insert(words, "--pane")
        table.insert(words, tostring(validPane))
    elseif session and session ~= "" then
        table.insert(words, "--session")
        table.insert(words, session)
    else
        return
    end
    run("worker-record", nocti(words, true, false), { timeout_ms = NoctiMs, max_bytes = 4096, env = { NOCTI_FLEET_REFRESH = "0" } })
end

-- The spawn steps: the bot, the task, the directory, the check of the
-- directory, then the start with the preset of the bot. @p args can give
-- the bot, the task (or `none`) and the directory, and then no dialog opens
-- for them.
local function spawn(ev: any): ({ any }, string?)
    local argBot = view.botId(ev.args[1])
    local argTask = if ev.args[2] and ev.args[2] ~= "none" then view.taskId(ev.args[2]) else nil
    local pane = dialogPane(ev)
    if not pane then
        if argTask and argBot then
            releaseSpawnLease(argTask, argBot, "pending", "no pane to start the bot from")
        end
        return {}, "no pane to start the bot from"
    end
    local data, why = fleet({ "spawn" })
    if not data then
        if argTask and argBot then
            releaseSpawnLease(argTask, argBot, "pending", why or "could not read spawn state")
        end
        return {}, why
    end
    local taskById: { [string]: any } = {}
    if type(data.tasks) == "table" then
        for _, open in ipairs(data.tasks) do
            local id = type(open) == "table" and view.taskId(open.id) or nil
            if id then
                taskById[id] = open
            end
        end
    end
    local function ownsLease(taskId: string?, ownerBot: string?): boolean
        local row = if taskId then taskById[taskId] else nil
        return type(row) == "table" and row.spawn_state == "spawning" and ownerBot ~= nil and row.bot == ownerBot
    end
    local byId: { [string]: any } = {}
    local botItems = {}
    if type(data.bots) == "table" then
        for _, bot in ipairs(data.bots) do
            local id = type(bot) == "table" and view.botId(bot.id) or nil
            if id and not byId[id] and #botItems < 32 then
                byId[id] = bot
                local _, missing = view.preset(config.bots, id)
                local tone = if missing then "muted" else view.selectTone(bot.tone)
                table.insert(botItems, { id = id, title = text(view.clean(bot.title, 300), id) .. (if missing then " · no preset" else ""), tone = tone })
            end
        end
    end
    if #botItems == 0 then
        if ownsLease(argTask, argBot) then
            releaseSpawnLease(argTask, argBot, "failed", "no bot in task list")
        end
        return {}, "the task list knows no bot yet: a bot is in the list after its first session"
    end

    -- 1. The bot.
    local botId = argBot
    if ev.args[1] and not botId then
        return {}, "the first argument is the id of a bot"
    end
    if not botId then
        local stop = if type(data.usage_stop) == "number" then math.floor(data.usage_stop) else 95
        local router = if type(data.router) == "string" then view.clean(data.router, 32) else "The router"
        local chosen, closed = ask(afterglow.select(pane, "1 · Bot preset · usage read now", botItems, {
            note = string.format("Each window shows its age. %s gives no new task to a bot at %d%% of either window.", router, stop),
        }))
        if not chosen then
            return {}, closed
        end
        botId = chosen.id
    end
    local bot = byId[botId :: string]
    if not bot then
        if ownsLease(argTask, botId) then
            releaseSpawnLease(argTask, botId, "failed", (botId :: string) .. " is no bot of the task list")
        end
        return {}, botId .. " is no bot of the task list"
    end
    local preset, missing = view.preset(config.bots, botId :: string)
    if not preset then
        if ownsLease(argTask, botId) then
            releaseSpawnLease(argTask, botId, "failed", missing or "no preset")
        end
        return {}, missing
    end
    -- A second session of a bot is passive: the first one holds the lock of the bot.
    if bot.locked == true then
        if ownsLease(argTask, botId) then
            releaseSpawnLease(argTask, botId, "pending", "bot lock is held")
        end
        return {}, string.format("a session of %s runs already: its lock is held", botId :: string)
    end
    local agent = if bot.agent == "agy" then "agy" else "claude"

    -- 2. The task, or none.
    local task: string? = nil
    if ev.args[2] then
        if ev.args[2] ~= "none" then
            task = argTask
            if not task then
                return {}, "the second argument is the id of a task, or none"
            end
        end
    else
        local router = if type(data.router) == "string" then view.clean(data.router, 32) else "the router"
        local taskItems = {}
        if type(data.tasks) == "table" then
            for _, open in ipairs(data.tasks) do
                local id = type(open) == "table" and view.taskId(open.id) or nil
                if id and #taskItems < 400 then
                    table.insert(taskItems, { id = id, title = text(view.clean(open.title, 300), id) })
                end
            end
        end
        table.insert(taskItems, { id = "none", title = "none: wait for a hand-off from " .. router, tone = "muted" })
        local chosen, closed = ask(afterglow.select(pane, "2 · Task for " .. view.displayName(botId :: string), taskItems))
        if not chosen then
            return {}, closed
        end
        task = if chosen.id ~= "none" then chosen.id else nil
    end
    local hadOwnedLease = ownsLease(task, botId)

    -- 3. The directory.
    local directory: string? = ev.args[3]
    if directory then
        if string.sub(directory, 1, 1) ~= "/" then
            if hadOwnedLease then
                releaseSpawnLease(task, botId, "failed", "directory is not absolute")
            end
            return {}, "the third argument is an absolute directory"
        end
    else
        local wrong
        directory, wrong = chooseDirectory(pane, data, "3 · Directory for " .. (task or view.displayName(botId :: string)))
        if not directory then
            if hadOwnedLease then
                releaseSpawnLease(task, botId, if wrong then "failed" else "pending", wrong or "spawn canceled")
            end
            return {}, wrong
        end
    end

    -- 4. The check of the directory and of the bot, with the environment of the preset. A check that fails
    -- starts nothing. A notice shows its lines when the start goes on.
    -- With a pane, the lines also show in a popup, which the owner closes before the start.
    local popup = not hasClient(ev) and pane ~= nil
    local checkWords = { "check", directory :: string, agent, "--bot", botId :: string }
    if popup then
        table.insert(checkWords, "--color")
    end
    local passed, failed, _, printed = run("check", nocti(checkWords, true, true), { timeout_ms = 10000, env = preset.env })
    if popup then
        local place = if preset.open == "detached" then "a detached mux session" elseif preset.open == "split" then "a split" else "a new tab"
        -- A failed check shows its own colored lines when it printed some, else why it failed.
        local lines = if passed then passed.stdout
            elseif printed and type(printed.stdout) == "string" and printed.stdout ~= "" then printed.stdout
            else "\27[31m" .. (failed or "no result") .. "\27[0m\n"
        local code = if passed then 0 elseif printed and type(printed.exit_code) == "number" then printed.exit_code else nil
        local shown = string.format("\27[90m$ nocti check %s %s\27[0m\n", view.clean(directory :: string, 300), agent)
            .. lines
            .. (if passed
                then string.format("\27[90mexit 0 · opens %s in %s\27[0m\n", view.displayName(botId :: string), place)
                elseif code then string.format("\27[90mexit %d · starts nothing\27[0m\n", code)
                else "\27[90mstarts nothing\27[0m\n")
        -- A popup that does not open stops nothing: the notice after the start shows the lines too.
        local _, cancelled = pager(pane, shown, "5 · Preset check · its exit code decides")
        -- Only a close with q goes on: a popup that the host or the owner canceled stops the spawn.
        if cancelled then
            if hadOwnedLease then
                releaseSpawnLease(task, botId, "pending", "spawn canceled")
            end
            return {}, nil
        end
    end
    if not passed then
        if hadOwnedLease then
            releaseSpawnLease(task, botId, "failed", failed or "the check failed")
        end
        return {}, "the check failed: " .. (failed or "no result")
    end
    local checked = view.checkLines((string.gsub(passed.stdout, "\27%[[%d;]*m", "")))

    -- 5. The task is for this bot, which claims it at its start. Skip `give` when the task already holds an owned
    -- dispatch `spawning` lease so we preserve `spawn_state`, `spawn_attempts` and `dispatch_assigned`.
    local prompt: string? = nil
    if task then
        if not hadOwnedLease then
            local given, refused = run("give", nocti({ "tasks", "give", task, botId :: string }, true, false))
            if not given then
                return {}, refused
            end
        end
        prompt = string.format("Claim the task %s of the shared task list with task_claim, and do it.", task)
    end

    -- 6. The start. The name is the id of the bot, so that Agent Fleet shows it.
    local env = table.clone(preset.env)
    env.AFTERGLOW_AGENT_NAME = botId :: string
    local argv = view.startArgv(preset, prompt)
    local options = { cwd = directory, env = env }
    -- Afterglow applies 20 effects of a script in a second, and 3 new panes in 10 seconds. A start past a
    -- limit waits and goes again, because the task is given to the bot already.
    if preset.open == "detached" then
        -- A mux session that no window shows: `afterglow mux attach NAME` shows it. A new session takes the
        -- environment of `afterglow mux new`, so the variables of the preset go there, never on a command line.
        local command = { "afterglow", "mux", "new", "--name", botId :: string, "--detach", "--agent", "--cwd", directory :: string, "--" }
        for _, word in ipairs(argv) do
            table.insert(command, word)
        end
        local made, why, after = run("detach", command, { timeout_ms = 15000, env = env })
        if not made then
            local failWhy = why or "detached session launch failed"
            if hadOwnedLease then
                releaseSpawnLease(task, botId, "failed", failWhy, true)
            elseif task then
                recordWorkerFailed(task, failWhy, true)
            end
            local out = changed(after or ev.terminal)
            return out, "the bot did not start: " .. (why or "no result") .. (if task then string.format(". %s is given to %s already", task, botId :: string) else "")
        end
        recordWorkerRunning(task, nil, botId :: string)
        local out = changed(after or ev.terminal)
        add(out, afterglow.notify("Spawn a bot", checked .. string.format("Opens %s in a detached mux session. afterglow mux attach %s shows it.", view.displayName(botId :: string), botId :: string), pane))
        add(out, afterglow.output(ev, string.format("session=%s bot=%s directory=%s\n", botId :: string, botId :: string, directory :: string)))
        return out, nil
    end
    local created, err, event
    for attempt = 1, 5 do
        local effect = if preset.open == "split" then afterglow.split(pane, "right", argv, options) else afterglow.new_tab(pane, directory, argv, options)
        created, err, event = afterglow.await(effect)
        if created or not err or err.code ~= "rate_limited" or attempt == 5 then
            break
        end
        afterglow.sleep(2500)
    end
    local createdPane = if type(created) == "table" then validPaneId(created.pane_id) else nil
    if not createdPane then
        local reason = if type(err) == "table" and type(err.message) == "string" and err.message ~= "" then err.message elseif created then "pane id missing" else "no result"
        local nextState = if type(err) == "table" and err.code == "rate_limited" then "pending" else "failed"
        if hadOwnedLease then
            releaseSpawnLease(task, botId, nextState, reason, true)
        elseif task then
            recordWorkerFailed(task, reason, true)
        end
        local out = changed(event and event.terminal or ev.terminal)
        return out, "the bot did not start: " .. view.clean(reason, 200) .. (if task and not (hadOwnedLease and nextState == "pending") then string.format(". %s is given to %s already", task, botId :: string) else "")
    end
    recordWorkerRunning(task, createdPane, nil)
    local out = changed(event and event.terminal or ev.terminal)
    add(out, afterglow.notify("Spawn a bot", checked .. string.format("Opens %s in a %s.", view.displayName(botId :: string), if preset.open == "split" then "split" else "new tab"), pane))
    add(out, afterglow.output(ev, string.format("pane=%s bot=%s directory=%s\n", tostring(createdPane), botId :: string, directory :: string)))
    return out, nil
end

-- The effects of a command, with its error on the error output.
local function finish(ev: any, out: { any }, why: string?): { any }
    if why then
        for _, effect in ipairs(fail(ev, why)) do
            add(out, effect)
        end
    end
    return out
end

local function panelCommand(ev: any): ({ any }, string?)
    local verb = ev.args[1] or "toggle"
    if verb == "print" then
        local name = ev.args[2] or activeTab
        if not view.isTab(name) then
            return {}, "a tab is slots, board, pr_waits or notices"
        end
        settled()
        local out, read = refresh(ev.terminal)
        if not read then
            return out, problem or "another read of the state still runs: try again"
        end
        add(out, afterglow.output(ev, view.tabText(panel, name)))
        return out, nil
    elseif verb == "tab" then
        if not view.isTab(ev.args[2]) then
            return {}, "a tab is slots, board, pr_waits or notices"
        end
        activeTab = ev.args[2]
        shown = true
    elseif verb == "show" then
        shown = true
    elseif verb == "hide" then
        shown = false
    elseif verb == "toggle" then
        shown = not shown
    else
        return {}, "panel takes toggle, show, hide, tab TAB or print [TAB]"
    end
    return redraw(ev.terminal), nil
end

function script.run_command(command: string, ev: any): any
    if command == "panel" then
        return finish(ev, panelCommand(ev))
    elseif command == "refresh" then
        local out, read = changed(ev.terminal)
        if not read then
            return finish(ev, out, problem or "another read of the state still runs: try again")
        end
        add(out, afterglow.output(ev, "refreshed\n"))
        return out
    elseif command == "tasks" then
        return finish(ev, chooseTask(ev, "active"))
    elseif command == "tasks-all" then
        return finish(ev, chooseTask(ev, "all"))
    elseif command == "tasks-today" then
        return finish(ev, chooseTask(ev, "today"))
    elseif command == "task" then
        local id = view.taskId(ev.args[1])
        if not id then
            return fail(ev, "usage: task T-N [pane|messages|answer TEXT...|big|small|give BOT|pr [N]|directory|cancel]", 2)
        end
        local task, bots, why = findTask(id)
        if not task then
            return fail(ev, why or "no such task")
        end
        if ev.args[2] then
            -- The words of an answer are one text.
            local argument = if ev.args[2] == "answer" then table.concat(ev.args, " ", 3) else ev.args[3]
            return finish(ev, taskAction(ev, task, ev.args[2], argument))
        end
        local pane = dialogPane(ev)
        if not pane then
            return fail(ev, "no pane to open the menu on: give an action")
        end
        return finish(ev, taskMenu(ev, pane, task, bots, "cursor"))
    elseif command == "bot-config" then
        return finish(ev, botConfig(ev))
    elseif command == "spawn" then
        return finish(ev, spawn(ev))
    elseif command == "slot-holders" then
        activeTab, shown = "slots", true
        settled()
        local out, read = refresh(ev.terminal)
        if hasClient(ev) and read then
            add(out, afterglow.output(ev, view.tabText(panel, "slots")))
        end
        return finish(ev, out, if hasClient(ev) and not read then problem or "another read of the state still runs: try again" else nil)
    end
    local known = commands[command]
    if known and known.slot then
        return finish(ev, freeSlot(ev, known, ev.args[1] == "yes"))
    elseif known and known.setting then
        local data, why, terminal = run("set", nocti({ "tasks", "set", known.setting, known.value }, true, false))
        if not data then
            return fail(ev, why or "no result")
        end
        local out = changed(terminal or ev.terminal)
        add(out, afterglow.output(ev, data.stdout))
        return out
    end
    return fail(ev, "the command " .. view.clean(command, 64) .. " is gone: its slot or its setting changed", 1)
end

-- The effects of a click, with a notice on @p pane when the action failed: a click has no run to write to.
local function clicked(pane: any, out: { any }, why: string?): { any }
    if why then
        add(out, afterglow.notify("Bots", why, pane))
    end
    return out
end

-- The menu of the task @p id after a click on @p pane.
local function clickedTask(ev: any, id: string): { any }
    local found, bots, why = findTask(id)
    if not found then
        return clicked(ev.pane, {}, why)
    end
    return clicked(ev.pane, taskMenu(ev, ev.pane, found, bots, "pointer"))
end

function script.on_dock_click(ev: any): any
    if ev.dock == RequestDock then
        local task = ev.pane and taskPanes[ev.pane.id] or nil
        if not task then
            return nil
        end
        return clickedTask(ev, task)
    elseif ev.dock ~= PanelDock or type(ev.item) ~= "string" then
        return nil
    end
    local tab = string.match(ev.item, "^tab:(.+)$")
    local row = string.match(ev.item, "^row:(%d+)$")
    local button = string.match(ev.item, "^button:(%d+)$")
    -- A tab and a button take the left button. A row opens its menu with each button.
    if not row and ev.button ~= "left" then
        return nil
    elseif tab and view.isTab(tab) then
        activeTab = tab
        return redraw(ev.terminal)
    elseif ev.item == "hide" then
        shown = false
        return redraw(ev.terminal)
    elseif ev.item == "refresh" then
        local out = changed(ev.terminal)
        return out
    end
    local index = tonumber(row or button or "")
    local data = index and view.tab(panel, activeTab).rows[index] or nil
    if not data or not ev.pane then
        return nil
    end
    -- The button of a row does its action at once: Free slot stops the run of an idle slot, Show PR opens it.
    if button then
        if type(data.slot) == "number" then
            local free = commands["free-slot-" .. tostring(data.slot)]
            if free then
                return clicked(ev.pane, freeSlot(ev, free, false))
            end
            return clicked(ev.pane, {}, string.format("slot %d cannot be freed now", data.slot))
        elseif type(data.url) == "string" and string.match(data.url, "^https://github%.com/[%w._-]+/[%w._-]+/pull/%d+$") then
            return afterglow.open_url(data.url)
        end
        return nil
    end
    local task = view.taskId(data.task)
    if task then
        return clickedTask(ev, task)
    elseif type(data.slot) == "number" then
        local free = commands["free-slot-" .. tostring(data.slot)]
        local choice, why = ask(afterglow.menu(ev.pane, {
            { id = "free", title = string.format("Free slot %d", data.slot), enabled = free ~= nil },
        }))
        if choice and choice.id == "free" and free then
            return clicked(ev.pane, freeSlot(ev, free, false))
        end
        return clicked(ev.pane, {}, why)
    elseif type(data.url) == "string" and string.match(data.url, "^https://github%.com/[%w._-]+/[%w._-]+/pull/%d+$") then
        local choice, why = ask(afterglow.menu(ev.pane, { { id = "open", title = "Open the pull request" } }))
        if choice and choice.id == "open" then
            return afterglow.open_url(data.url)
        end
        return clicked(ev.pane, {}, why)
    end
    return nil
end

function script.on_dock_wheel(ev: any): any
    if ev.dock ~= PanelDock or (ev.direction ~= "up" and ev.direction ~= "down") then
        return nil
    end
    local count = #view.tab(panel, activeTab).rows
    local before = view.clampScroll(scrolls[activeTab] or 0, count)
    local steps = if type(ev.steps) == "number" then ev.steps else 1
    local after = view.clampScroll(before + (if ev.direction == "down" then steps else -steps), count)
    if after == before then
        return nil
    end
    scrolls[activeTab] = after
    return redraw(ev.terminal)
end

function script.on_user_var(ev: any): any
    if ev.name ~= "agent_x_task" or not ev.pane then
        return nil
    end
    -- The event can be older than its snapshot: the prune comes last, and takes the entry of a pane that closed.
    taskPanes[ev.pane.id] = view.taskId(ev.value)
    prune(ev.terminal)
    return redraw(ev.terminal)
end

function script.on_pane_created(ev: any): any
    -- A new window gets the panel.
    prune(ev.terminal)
    return redraw(ev.terminal)
end

-- Another theme, or a profile with other colors: the panel and the request blocks of the window take its colors.
function script.on_theme_changed(ev: any): any
    return redraw(ev.terminal)
end

function script.on_pane_moved(ev: any): any
    -- A tab that moves to a new window takes its panes there: that window gets the panel.
    prune(ev.terminal)
    return redraw(ev.terminal)
end

function script.on_pane_closed(ev: any): any
    local closedPane = if type(ev) == "table" and type(ev.pane) == "table" then validPaneId(ev.pane.id) else nil
    local isWorker = if closedPane then (taskPanes[closedPane] ~= nil or workerPanes[closedPane] == true) else false
    if closedPane then
        taskPanes[closedPane] = nil
        workerPanes[closedPane] = nil
        lined[closedPane] = nil
        hadLine[closedPane] = nil
    end
    prune(ev.terminal)
    if not closedPane or not isWorker then
        return redraw(ev.terminal)
    end
    -- Mark any active worker task for this pane exited so max-workers slots free at once.
    local terminal = ev.terminal
    local data, _, after = run(
        "worker-exit",
        nocti({ "tasks", "worker", "--pane", tostring(closedPane), "--state", "exited", "--reason", "worker pane closed", "--json" }, true, false),
        { timeout_ms = NoctiMs, max_bytes = 65536 }
    )
    if after then
        terminal = after
    end
    local exited = data and json.decode(data.stdout) or nil
    if type(exited) == "table" and #exited > 0 then
        settled()
        local out, read = refresh(terminal)
        return if read or #out > 0 then out else redraw(terminal)
    end
    return redraw(terminal)
end

function script.on_timer(ev: any): any
    if ev.name ~= RefreshTimer then
        return nil
    end
    -- Each tick sends every area again: an effect that Afterglow refused since the last tick goes out now.
    prune(ev.terminal)
    local out = refresh(ev.terminal, true)
    return out
end

function script.on_config_changed(ev: any): any
    local seconds = config.refresh_seconds
    local wasShown = config.panel
    local wasTab = config.panel_tab
    readConfig(ev.config)
    -- Only a change of the option moves what the owner chose in the window.
    if config.panel ~= wasShown then
        shown = config.panel
    end
    if config.panel_tab ~= wasTab then
        activeTab = config.panel_tab
    end
    local out: { any } = {}
    if config.refresh_seconds ~= seconds then
        add(out, afterglow.cancel(RefreshTimer))
        add(out, afterglow.timer(RefreshTimer, 1000, config.refresh_seconds * 1000))
    end
    settled()
    for _, effect in ipairs(refresh(ev.terminal)) do
        add(out, effect)
    end
    return out
end

function script.on_load(ev: any): any
    readConfig(ev.config)
    shown = config.panel
    activeTab = config.panel_tab
    local out: { any } = { afterglow.timer(RefreshTimer, 1000, config.refresh_seconds * 1000) }
    -- The task variables that the panes have already. Afterglow gives their values only with
    -- Control.allowReadText: without it, a pane shows its request block after the next claim of its bot.
    local listed, _, after = run("panes", { "afterglow", "ctl", "ls", "--json" }, { timeout_ms = 3000, max_bytes = 262144 })
    local panes = listed and json.decode(listed.stdout) or nil
    -- `afterglow ctl` finds the main Afterglow of the display. In another Afterglow (one with its own
    -- configuration file or class), the list is of the wrong process, and pane ids start at 1 in each
    -- process. So the list counts only when it has the panes of this process: the same count, and for each
    -- pane the same window, tab, directory and size.
    local own: { [number]: any } = {}
    local count = 0
    for _, pane in ipairs((after or ev.terminal).panes) do
        own[pane.id] = pane
        count += 1
    end
    local same = type(panes) == "table" and #panes == count
    if same then
        for _, pane in ipairs(panes) do
            local mine = type(pane) == "table" and type(pane.id) == "number" and own[pane.id] or nil
            if not mine or pane.window ~= mine.window or pane.cwd ~= mine.cwd or pane.tab_id ~= mine.tab_id or pane.cols ~= mine.cols or pane.rows ~= mine.rows then
                same = false
            end
        end
    end
    if same then
        for _, pane in ipairs(panes) do
            if type(pane.user_vars) == "table" then
                taskPanes[pane.id] = view.taskId(pane.user_vars.agent_x_task)
            end
        end
    end
    for _, effect in ipairs(refresh(ev.terminal)) do
        add(out, effect)
    end
    return out
end

return script
