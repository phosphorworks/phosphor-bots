-- SPDX-FileCopyrightText: 2026 Phosphor Works Team
-- SPDX-License-Identifier: GPL-3.0-or-later

-- What the package shows, as values: the lines of the bottom panel, the
-- request line of a pane, the rows of the dialogs, the menu of a task and
-- the commands of the palette. No function here has an effect, so each one
-- gives the same answer for the same input. `init.luau` applies the values.
local M = {}

-- The tabs of the bottom panel, in their order, with the names that
-- `nocti fleet panel` gives them.
M.Tabs = { "slots", "board", "pr_waits", "notices" }
-- A dock has at most 8 rows: 1 row of tabs, 1 header row and 6 data rows.
M.DataRows = 6
-- The most commands that the package sets at runtime. With the commands of
-- the manifest, the package stays under the 64 commands of a script.
M.MaxRuntimeCommands = 24

-- The palette colors of the row states. A state with no color has the
-- foreground of the theme.
local StateColors: { [string]: number } = { working = 4, blocked = 3, done = 2, error = 1 }
local Dim = 8

-- @p value as one line of text with no control character, cut to @p limit
-- bytes at a character. Another value than a string is an empty text.
function M.clean(value: any, limit: number?): string
    if type(value) ~= "string" then
        return ""
    end
    local text = string.gsub(value, "%c", " ")
    local most = limit or 512
    if #text <= most then
        return text
    end
    local stop = most
    -- Not in the middle of a UTF-8 character.
    while stop > 0 and bit32.band(string.byte(text, stop + 1), 0xC0) == 0x80 do
        stop -= 1
    end
    return string.sub(text, 1, stop)
end

-- Whether @p name is a tab of the panel.
function M.isTab(name: any): boolean
    return type(name) == "string" and table.find(M.Tabs, name) ~= nil
end

-- The tab @p name of @p panel, or an empty tab when the panel has none.
function M.tab(panel: any, name: string): any
    local tabs = type(panel) == "table" and type(panel.tabs) == "table" and panel.tabs or {}
    local tab = type(tabs[name]) == "table" and tabs[name] or {}
    local rows = {}
    if type(tab.rows) == "table" then
        for _, row in ipairs(tab.rows) do
            if type(row) == "table" then
                table.insert(rows, row)
            end
        end
    end
    return { label = M.clean(tab.label, 40), header = M.clean(tab.header, 240), rows = rows }
end

local DefaultLabels: { [string]: string } = { slots = "Slots", board = "Board", pr_waits = "PR waits", notices = "Notices" }

-- The first row of the scroll position @p scroll that still shows a full
-- page of the @p count rows.
function M.clampScroll(scroll: number, count: number): number
    return math.max(0, math.min(scroll, count - M.DataRows))
end

-- The lines of the bottom panel: the row of tabs, the header of the active
-- tab and 6 data rows from @p scroll. @p problem is why nocti gave no state,
-- or nil. Each tab is an item "tab:NAME", each data row an item "row:N" with
-- its place in the tab from 1, and the buttons are "refresh" and "hide".
function M.panelLines(panel: any, active: string, scroll: number, problem: string?): { { any } }
    local tabsLine: { any } = {}
    for _, name in ipairs(M.Tabs) do
        local tab = M.tab(panel, name)
        local label = if tab.label ~= "" then tab.label else DefaultLabels[name]
        if name == active then
            table.insert(tabsLine, { text = " " .. label .. " ", fg = 0, bg = 4, bold = true, item = "tab:" .. name })
        else
            table.insert(tabsLine, { text = " " .. label .. " ", item = "tab:" .. name })
        end
        table.insert(tabsLine, { text = "│", fg = Dim })
    end
    local tab = M.tab(panel, active)
    local count = #tab.rows
    local first = M.clampScroll(scroll, count)
    table.insert(tabsLine, { spacer = true })
    if count > M.DataRows then
        table.insert(tabsLine, {
            text = string.format(" %d-%d of %d ", first + 1, math.min(first + M.DataRows, count), count),
            fg = Dim,
        })
    end
    table.insert(tabsLine, { text = " ↻ ", item = "refresh" })
    table.insert(tabsLine, { text = " × ", item = "hide" })

    local lines: { { any } } = { tabsLine }
    if problem then
        table.insert(lines, { { text = " " .. M.clean(problem, 240), fg = StateColors.error } })
    else
        table.insert(lines, { { text = " " .. tab.header, fg = Dim, bold = true } })
    end
    for offset = 1, M.DataRows do
        local index = first + offset
        local row = tab.rows[index]
        if row then
            table.insert(lines, {
                { text = " " .. M.clean(row.text, 240), fg = StateColors[row.state], item = "row:" .. tostring(index) },
            })
        elseif offset == 1 and count == 0 and not problem then
            table.insert(lines, { { text = " nothing here", fg = Dim } })
        else
            table.insert(lines, {})
        end
    end
    return lines
end

-- The tab @p name of @p panel as text, one row to a line, for a shell.
function M.tabText(panel: any, name: string): string
    local tab = M.tab(panel, name)
    local out = { if tab.label ~= "" then tab.label else DefaultLabels[name], tab.header }
    for _, row in ipairs(tab.rows) do
        table.insert(out, M.clean(row.text, 240))
    end
    return table.concat(out, "\n") .. "\n"
end

-- The request of the task @p task in @p panel: its `line` and `text`, or nil
-- for a task that has no request line (an open task, a task that ended).
function M.request(panel: any, task: string): any
    local requests = type(panel) == "table" and type(panel.requests) == "table" and panel.requests or {}
    local request = requests[task]
    if type(request) ~= "table" then
        return nil
    end
    return { line = M.clean(request.line, 160), text = M.clean(request.text, 400) }
end

-- The request line of a pane, as the runs of one line: who gave the task to
-- whom, then the request. The line is the item "task".
function M.requestLine(task: string, request: any): { any }
    return {
        { text = " " .. task .. " ", fg = 0, bg = 4, bold = true, item = "task" },
        { text = " " .. request.line .. " ", fg = Dim, item = "task" },
        { text = "│ ", fg = Dim },
        { text = request.text, item = "task" },
    }
end

-- The id of a task ("T-41") in @p text, or nil when the text is none.
function M.taskId(text: any): string?
    if type(text) ~= "string" then
        return nil
    end
    local number = string.match(text, "^[Tt]%-(%d%d?%d?%d?%d?%d?%d?%d?%d?)$") or string.match(text, "^(%d%d?%d?%d?%d?%d?%d?%d?%d?)$")
    return if number then "T-" .. tostring(tonumber(number)) else nil
end

-- The id of a bot (1 to 32 lowercase letters, digits and dashes, with no dash first), or nil.
function M.botId(text: any): string?
    -- No dash first: the id is a word of a command line of nocti, and must not read as an option.
    if type(text) == "string" and #text >= 1 and #text <= 32 and string.match(text, "^[a-z0-9][a-z0-9-]*$") then
        return text
    end
    return nil
end

-- The tasks of `nocti fleet tasks`: a list of { id, title, state, active,
-- bot, directory, prs }, with only the entries that have the id of a task.
function M.tasks(data: any): { any }
    local out = {}
    if type(data) ~= "table" or type(data.tasks) ~= "table" then
        return out
    end
    for _, task in ipairs(data.tasks) do
        local id = type(task) == "table" and M.taskId(task.id) or nil
        if id and #out < 500 then
            local prs = {}
            if type(task.prs) == "table" then
                for _, pr in ipairs(task.prs) do
                    if type(pr) == "string" and #prs < 8 then
                        table.insert(prs, M.clean(pr, 100))
                    end
                end
            end
            table.insert(out, {
                id = id,
                title = if M.clean(task.title, 300) ~= "" then M.clean(task.title, 300) else id,
                state = M.clean(task.state, 16),
                active = task.active == true,
                bot = M.clean(task.bot, 64),
                directory = if type(task.directory) == "string" then task.directory else "",
                prs = prs,
                -- The number of the oldest question of the task that has no answer, and its text.
                question = if type(task.question) == "table" and type(task.question.number) == "number" then task.question.number else nil,
                question_text = if type(task.question) == "table" then M.clean(task.question.text, 200) else "",
            })
        end
    end
    return out
end

-- The ids of the bots in a list of ids, or in a list of { id, ... }.
function M.bots(list: any): { string }
    local out = {}
    if type(list) ~= "table" then
        return out
    end
    for _, entry in ipairs(list) do
        local id = M.botId(if type(entry) == "table" then entry.id else entry)
        if id and not table.find(out, id) and #out < 32 then
            table.insert(out, id)
        end
    end
    return out
end

-- The rows of a select dialog for @p tasks, or nil when there is none.
function M.taskItems(tasks: { any }): { any }?
    local items = {}
    for _, task in ipairs(tasks) do
        table.insert(items, { id = task.id, title = task.title })
    end
    return if #items > 0 then items else nil
end

-- "https://github.com/OWNER/REPO/pull/N" for the pull request @p pr
-- ("REPO#N") under @p forge, or nil when one of them is no such text.
function M.pullUrl(forge: any, pr: any): string?
    if type(forge) ~= "string" or type(pr) ~= "string" then
        return nil
    end
    local repo, number = string.match(pr, "^([%w._-]+)#(%d+)$")
    if not repo or repo == "." or repo == ".." or #number > 9 then
        return nil
    end
    if not string.match(forge, "^https://[%w.-]+/[%w._-]+$") then
        return nil
    end
    return forge .. "/" .. repo .. "/pull/" .. number
end

-- The menu of the task @p task. @p bots are the bots that take a task, and
-- @p hasPane tells whether a pane shows the task. The ids are the actions of
-- the `task` command: pane, messages, answer, big, small, give:BOT, pr:N,
-- directory and cancel.
function M.taskMenu(task: any, bots: { string }, hasPane: boolean, forge: any): { any }
    local items: { any } = {
        { id = "pane", title = "Open pane", enabled = hasPane },
        { id = "messages", title = "Messages" },
        { id = "answer", title = "Answer the question…", enabled = task.question ~= nil },
        { separator = true },
        { title = "Route", enabled = task.active, items = {
            { id = "big", title = "Big" },
            { id = "small", title = "Small" },
        } },
    }
    local give = {}
    for _, bot in ipairs(bots) do
        table.insert(give, { id = "give:" .. bot, title = bot, checked = if bot == task.bot then true else nil })
    end
    if #give > 0 then
        table.insert(items, { title = "Give to bot", enabled = task.active, items = give })
    end
    table.insert(items, { separator = true })
    for index, pr in ipairs(task.prs) do
        if M.pullUrl(forge, pr) then
            table.insert(items, { id = "pr:" .. tostring(index), title = "Open the pull request " .. pr })
        end
    end
    table.insert(items, { id = "directory", title = "Open the directory in a tab", enabled = string.sub(task.directory, 1, 1) == "/" })
    table.insert(items, { separator = true })
    table.insert(items, { id = "cancel", title = "Cancel the task", enabled = task.active })
    return items
end

-- The titles of the settings of the task list that the palette changes.
local SettingTitles: { [string]: string } = {
    ["slot-ask"] = "Ask me before a build slot is held over 15 minutes",
}

-- The commands that the package sets at runtime, by name, each with its
-- `summary` and `palette` title and with what it does: `slot` for
-- "free-slot-N", `setting` and `value` for "set-KEY". The title of a setting
-- says its state now. At most 24 commands: the settings first, then the
-- slots in their order.
function M.runtimeCommands(panel: any): { [string]: any }
    local commands: { [string]: any } = {}
    local count = 0
    if type(panel) ~= "table" then
        return commands
    end
    local held, total = 0, 0
    local slots = type(panel.slots) == "table" and panel.slots or {}
    for _, slot in ipairs(slots) do
        if type(slot) == "table" then
            total += 1
            if slot.state ~= "free" then
                held += 1
            end
        end
    end
    commands["slot-holders"] = {
        summary = "Show the Slots tab of the bottom panel, or print it",
        palette = string.format("Show who holds the build slots (%d/%d held)", held, total),
    }
    count += 1
    local keys = {}
    if type(panel.settings) == "table" then
        for key, value in pairs(panel.settings) do
            if type(key) == "string" and string.match(key, "^[a-z][a-z0-9-]*$") and #key <= 40 and (value == "on" or value == "off") then
                table.insert(keys, key)
            end
        end
    end
    table.sort(keys)
    for _, key in ipairs(keys) do
        if count < M.MaxRuntimeCommands then
            local now = panel.settings[key]
            local turned = if now == "on" then "off" else "on"
            commands["set-" .. key] = {
                summary = string.format("Turn the setting %s of the task list %s", key, turned),
                palette = string.format("%s: %s (turn %s)", SettingTitles[key] or ("Setting " .. key), now, turned),
                setting = key,
                value = turned,
            }
            count += 1
        end
    end
    for _, slot in ipairs(slots) do
        if type(slot) == "table" and slot.free == true and type(slot.slot) == "number" and slot.slot == math.floor(slot.slot) and slot.slot >= 1 and slot.slot <= 64 and count < M.MaxRuntimeCommands then
            local holder = M.clean(slot.holder, 40)
            commands["free-slot-" .. tostring(slot.slot)] = {
                summary = string.format("Stop the run that holds build slot %d", slot.slot),
                palette = string.format("Free slot %d (%s)", slot.slot, if holder ~= "" then holder else "no name"),
                slot = slot.slot,
                holder = holder,
            }
            count += 1
        end
    end
    return commands
end

-- The fields of @p commands that `set_commands` takes.
function M.commandSpecs(commands: { [string]: any }): { [string]: any }
    local specs = {}
    for name, command in pairs(commands) do
        specs[name] = { summary = command.summary, palette = command.palette }
    end
    return specs
end

-- A text that is the same for the same commands, so that the package sets
-- them only when they change.
function M.commandsKey(commands: { [string]: any }): string
    local names = {}
    for name in pairs(commands) do
        table.insert(names, name)
    end
    table.sort(names)
    local parts = {}
    for _, name in ipairs(names) do
        table.insert(parts, name .. "\1" .. commands[name].palette)
    end
    return table.concat(parts, "\2")
end

-- The preset of the bot @p bot in the `bots` option: { argv, env,
-- prompt_flag, open }, or nil and why the bot cannot start.
function M.preset(option: any, bot: string): (any, string?)
    local entry = type(option) == "table" and option[bot] or nil
    if type(entry) ~= "table" then
        return nil, string.format('the option "bots" has no entry for %s', bot)
    end
    local argv = {}
    if type(entry.argv) ~= "table" or #entry.argv < 1 or #entry.argv > 32 then
        return nil, string.format('"argv" of the bot %s is no list of 1 to 32 arguments', bot)
    end
    for _, argument in ipairs(entry.argv) do
        if type(argument) ~= "string" or argument == "" or #argument > 4096 then
            return nil, string.format('"argv" of the bot %s has an argument that is no text of 1 to 4,096 bytes', bot)
        end
        table.insert(argv, argument)
    end
    local env: { [string]: string } = {}
    local count = 0
    if entry.env ~= nil then
        if type(entry.env) ~= "table" then
            return nil, string.format('"env" of the bot %s is no map of names to texts', bot)
        end
        for name, value in pairs(entry.env) do
            count += 1
            if type(name) ~= "string" or not string.match(name, "^[A-Za-z_][A-Za-z0-9_]*$") or #name > 64 or type(value) ~= "string" or #value > 4096 or count > 16 then
                return nil, string.format('"env" of the bot %s breaks a rule: at most 16 names of letters, digits and _, each with a text', bot)
            end
            env[name] = value
        end
    end
    local open = if entry.open == nil then "tab" else entry.open
    if open ~= "tab" and open ~= "split" then
        return nil, string.format('"open" of the bot %s is not "tab" or "split"', bot)
    end
    if entry.prompt_flag ~= nil and type(entry.prompt_flag) ~= "string" then
        return nil, string.format('"prompt_flag" of the bot %s is no text', bot)
    end
    return { argv = argv, env = env, prompt_flag = entry.prompt_flag, open = open }, nil
end

-- The command of a bot with its first prompt: @p prompt after the option of
-- the preset, or as one more argument for an empty option. A preset with no
-- `prompt_flag` takes no prompt.
function M.startArgv(preset: any, prompt: string?): { string }
    local argv = table.clone(preset.argv)
    if prompt and preset.prompt_flag ~= nil then
        if preset.prompt_flag ~= "" then
            table.insert(argv, preset.prompt_flag)
        end
        table.insert(argv, prompt)
    end
    return argv
end

-- The name of a change set, or nil: letters, digits, ".", "_" and "-", with a
-- letter or a digit first, 64 bytes at most.
function M.setName(text: any): string?
    if type(text) ~= "string" then
        return nil
    end
    local name = string.match(text, "^%s*(.-)%s*$") or ""
    if #name >= 1 and #name <= 64 and string.match(name, "^[%w][%w._-]*$") then
        return name
    end
    return nil
end

-- The repository names in @p text, with spaces or commas between them, each
-- once: 1 to 16 names of letters, digits, ".", "_" and "-". Nil for a text
-- that has none, or a word that is no name.
function M.repoNames(text: any): { string }?
    if type(text) ~= "string" then
        return nil
    end
    local names = {}
    for word in string.gmatch(text, "[^%s,]+") do
        if not string.match(word, "^[%w][%w._-]*$") or #word > 64 then
            return nil
        end
        if not table.find(names, word) then
            table.insert(names, word)
        end
    end
    return if #names >= 1 and #names <= 16 then names else nil
end

return M
