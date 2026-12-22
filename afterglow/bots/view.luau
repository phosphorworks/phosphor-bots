-- SPDX-FileCopyrightText: 2026 Phosphor Works Team
-- SPDX-License-Identifier: GPL-3.0-or-later

-- What the package shows, as values: the lines of the bottom panel, the
-- request block of a pane, the rows of the dialogs, the menu of a task and
-- the commands of the palette. No function here has an effect, so each one
-- gives the same answer for the same input. `init.luau` applies the values.
local theme = require("theme")

local M = {}

-- The colors of a window, from its theme (theme.luau).
export type Colors = theme.Colors

-- The tabs of the bottom panel, in their order, with the names that
-- `nocti fleet panel` gives them.
M.Tabs = { "slots", "board", "pr_waits", "notices" }
-- A dock has at most 8 rows: 1 row of tabs, 1 header row and 6 data rows.
M.DataRows = 6
-- The most commands that the package sets at runtime. With the commands of
-- the manifest, the package stays under the 64 commands of a script.
M.MaxRuntimeCommands = 24

-- The color of the state of a row: working, blocked, done or error. Another
-- state has none (nil), and the caller gives the text color of the theme.
local function stateColor(colors: Colors, state: any): string?
    if state == "working" or state == "blocked" or state == "done" or state == "error" then
        return colors.states[state].text
    end
    return nil
end

-- The color of a tone of `nocti fleet panel`, as Agent Fleet colors it. `strong` is bold, in the foreground.
local function toneColor(colors: Colors, tone: any): string?
    if tone == "muted" or tone == "idle" then
        return colors.roles.text_muted
    elseif tone == "accent" then
        return colors.roles.accent
    elseif tone == "violet" then
        return colors.roles.violet
    end
    return stateColor(colors, tone)
end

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
    local columns = {}
    if type(tab.columns) == "table" then
        for _, column in ipairs(tab.columns) do
            if type(column) == "table" and #columns < 8 then
                local width = if type(column.width) == "number" and column.width >= 0 and column.width <= 80 then math.floor(column.width) else 0
                table.insert(columns, { title = M.clean(column.title, 24), width = width })
            end
        end
    end
    return {
        label = M.clean(tab.label, 40),
        name = M.clean(tab.name, 24),
        count = M.clean(tab.count, 12),
        count_tone = if type(tab.count_tone) == "string" then tab.count_tone else nil,
        hint = M.clean(tab.hint, 120),
        header = M.clean(tab.header, 240),
        columns = columns,
        rows = rows,
    }
end

-- The cells of the character @p code in a terminal: 0 for a combining mark,
-- a variation selector or a zero-width character, 2 for a wide East Asian
-- character or an emoji, else 1.
local function codeCells(code: number): number
    if (code >= 0x0300 and code <= 0x036F) or (code >= 0x200B and code <= 0x200F) or (code >= 0xFE00 and code <= 0xFE0F) or code == 0x00AD or code == 0x2060 then
        return 0
    end
    if (code >= 0x1100 and code <= 0x115F) or (code >= 0x2E80 and code <= 0xA4CF) or (code >= 0xAC00 and code <= 0xD7A3) or (code >= 0xF900 and code <= 0xFAFF) or (code >= 0xFE30 and code <= 0xFE4F) or (code >= 0xFF00 and code <= 0xFF60) or (code >= 0xFFE0 and code <= 0xFFE6) or (code >= 0x1F300 and code <= 0x1FAFF) or (code >= 0x20000 and code <= 0x3FFFD) then
        return 2
    end
    return 1
end

-- The cells of one character of a text. A byte that is no valid UTF-8 takes one cell.
local function charCells(character: string): number
    local ok, code = pcall(utf8.codepoint, character)
    return if ok and type(code) == "number" then codeCells(code) else 1
end

-- The number of cells of @p text in a terminal. A byte that utf8.charpattern
-- skips (a stray continuation byte, or 0xF5 to 0xFF) takes one cell too.
local function cells(text: string): number
    local count, matched = 0, 0
    for character in string.gmatch(text, utf8.charpattern) do
        count += charCells(character)
        matched += #character
    end
    return count + (#text - matched)
end
M.cells = cells

-- @p text cut to @p width cells, with "…" at the end when it was longer.
function M.fit(text: string, width: number): string
    if width <= 0 then
        return ""
    end
    if cells(text) <= width then
        return text
    end
    local out, count = {}, 0
    for character in string.gmatch(text, utf8.charpattern) do
        local size = charCells(character)
        if count + size > width - 1 then
            break
        end
        table.insert(out, character)
        count += size
    end
    return table.concat(out) .. "…"
end

-- The widths of @p columns in @p cols cells: the columns of width 0 share
-- what the fixed columns and @p reserve cells (for a button at the end of a
-- row) leave, 8 cells each at least.
function M.columnWidths(columns: { any }, cols: number, reserve: number?): { number }
    local fixed, shared = 0, 0
    for _, column in ipairs(columns) do
        if column.width > 0 then
            fixed += column.width + 1
        else
            shared += 1
        end
    end
    local room = math.max(0, cols - 2 - fixed - shared - (reserve or 0))
    local each = if shared > 0 then math.max(8, math.floor(room / shared)) else 0
    local widths = {}
    for _, column in ipairs(columns) do
        table.insert(widths, if column.width > 0 then column.width else each)
    end
    return widths
end

-- The runs of one cell: its spans with their tones, cut and padded to @p width.
local function cellRuns(colors: Colors, cell: any, width: number, rowColor: string?, item: string?): { any }
    local runs = {}
    local used = 0
    if type(cell) == "table" then
        for _, span in ipairs(cell) do
            if type(span) == "table" and used < width then
                local text = M.fit(M.clean(span.text, 200), width - used)
                if text ~= "" then
                    used += cells(text)
                    local tone = if type(span.tone) == "string" then span.tone else nil
                    table.insert(runs, { text = text, fg = toneColor(colors, tone) or rowColor, bold = if tone == "strong" then true else nil, item = item })
                end
            end
        end
    end
    if used < width then
        table.insert(runs, { text = string.rep(" ", width - used), item = item })
    end
    return runs
end

local DefaultLabels: { [string]: string } = { slots = "Slots", board = "Board", pr_waits = "PR waits", notices = "Notices" }

-- The first row of the scroll position @p scroll that still shows a full
-- page of the @p count rows.
function M.clampScroll(scroll: number, count: number): number
    return math.max(0, math.min(scroll, count - M.DataRows))
end

-- The lines of the bottom panel: the row of tabs with the hint of the active
-- tab, the column titles of the active tab and 6 data rows from @p scroll, in
-- @p cols cells. @p problem is why nocti gave no state, or nil. Each tab is an
-- item "tab:NAME", each data row an item "row:N" with its place in the tab
-- from 1, the button of a row "button:N", and the buttons of the panel are
-- "refresh" and "hide". @p colors are those of the window (theme.derive).
function M.panelLines(panel: any, active: string, scroll: number, problem: string?, cols: number?, colors: Colors): { { any } }
    local roles = colors.roles
    local muted = roles.text_muted
    local width = if type(cols) == "number" and cols >= 40 then math.floor(cols) else 160
    local tabsLine: { any } = {}
    for _, name in ipairs(M.Tabs) do
        local tab = M.tab(panel, name)
        local label = if tab.name ~= "" then tab.name elseif tab.label ~= "" then tab.label else DefaultLabels[name]
        local countColor = toneColor(colors, tab.count_tone) or muted
        if name == active then
            local lit = colors.states.working
            table.insert(tabsLine, { text = " " .. label, fg = lit.solid_fg, bg = lit.solid_bg, bold = true, item = "tab:" .. name })
            table.insert(tabsLine, { text = if tab.count ~= "" then " " .. tab.count .. " " else " ", fg = lit.solid_fg, bg = lit.solid_bg, item = "tab:" .. name })
        else
            table.insert(tabsLine, { text = " " .. label, fg = roles.text, item = "tab:" .. name })
            table.insert(tabsLine, { text = if tab.count ~= "" then " " .. tab.count .. " " else " ", fg = countColor, item = "tab:" .. name })
        end
        table.insert(tabsLine, { text = "│", fg = roles.border })
    end
    local tab = M.tab(panel, active)
    local count = #tab.rows
    local first = M.clampScroll(scroll, count)
    table.insert(tabsLine, { spacer = true })
    local tail: { any } = {}
    if count > M.DataRows then
        table.insert(tail, {
            text = string.format(" %d-%d of %d ", first + 1, math.min(first + M.DataRows, count), count),
            fg = muted,
        })
    end
    table.insert(tail, { text = " ↻ ", fg = roles.text, item = "refresh" })
    table.insert(tail, { text = " × ", fg = roles.text, item = "hide" })
    -- The hint takes what the tabs and the buttons leave, so the buttons always show. A hint with fewer
    -- than 10 cells left does not show.
    if tab.hint ~= "" then
        local used = 0
        for _, run in ipairs(tabsLine) do
            used += if run.text then cells(run.text) else 0
        end
        for _, run in ipairs(tail) do
            used += cells(run.text)
        end
        local room = width - used - 2
        if room >= 10 then
            table.insert(tabsLine, { text = M.fit(tab.hint, room) .. "  ", fg = muted, italic = true })
        end
    end
    for _, run in ipairs(tail) do
        table.insert(tabsLine, run)
    end

    -- The widest button of the rows, with its padding, is kept free at the end of each row.
    local reserve = 0
    for _, row in ipairs(tab.rows) do
        local button = M.clean(row.button, 24)
        if button ~= "" then
            reserve = math.max(reserve, cells(button) + 3)
        end
    end
    local widths = M.columnWidths(tab.columns, width, reserve)
    local lines: { { any } } = { tabsLine }
    if problem then
        table.insert(lines, { { text = " " .. M.clean(problem, 240), fg = colors.states.error.text } })
    elseif #tab.columns > 0 then
        local header: { any } = { { text = " " } }
        for index, column in ipairs(tab.columns) do
            table.insert(header, { text = M.fit(column.title, widths[index]) .. string.rep(" ", math.max(0, widths[index] - cells(M.fit(column.title, widths[index]))) + 1), fg = muted, bold = true })
        end
        table.insert(lines, header)
    else
        table.insert(lines, { { text = " " .. tab.header, fg = muted, bold = true } })
    end
    for offset = 1, M.DataRows do
        local index = first + offset
        local row = tab.rows[index]
        if row then
            local item = "row:" .. tostring(index)
            local rowColor = toneColor(colors, row.tone) or roles.text
            if type(row.cells) == "table" and #tab.columns > 0 then
                local runs: { any } = { { text = " ", item = item } }
                for column = 1, #tab.columns do
                    for _, run in ipairs(cellRuns(colors, row.cells[column], widths[column], rowColor, item)) do
                        table.insert(runs, run)
                    end
                    table.insert(runs, { text = " ", item = item })
                end
                table.insert(runs, { spacer = true })
                local button = M.clean(row.button, 24)
                if button ~= "" then
                    table.insert(runs, { text = " " .. button .. " ", fg = roles.accent, bold = true, underline = true, item = "button:" .. tostring(index) })
                    table.insert(runs, { text = " " })
                end
                table.insert(lines, runs)
            else
                table.insert(lines, {
                    { text = " " .. M.clean(row.text, 240), fg = stateColor(colors, row.state) or roles.text, item = item },
                })
            end
        elseif offset == 1 and count == 0 and not problem then
            table.insert(lines, { { text = " nothing here", fg = muted } })
        else
            table.insert(lines, {})
        end
    end
    return lines
end

-- The tab @p name of @p panel as text, one row to a line, for a shell.
function M.tabText(panel: any, name: string): string
    local tab = M.tab(panel, name)
    local out = { if tab.label ~= "" then tab.label else DefaultLabels[name] }
    if tab.hint ~= "" then
        table.insert(out, tab.hint)
    end
    table.insert(out, tab.header)
    for _, row in ipairs(tab.rows) do
        table.insert(out, M.clean(row.text, 240))
    end
    return table.concat(out, "\n") .. "\n"
end

-- The request of the task @p task in @p panel: its `line` and `text`, or nil
-- for a task that has no request block (an open task, a task that ended).
function M.request(panel: any, task: string): any
    local requests = type(panel) == "table" and type(panel.requests) == "table" and panel.requests or {}
    local request = requests[task]
    if type(request) ~= "table" then
        return nil
    end
    return { line = M.clean(request.line, 160), text = M.clean(request.text, 400), state = M.clean(request.state, 24) }
end

-- The color of the state words of a request ("needs you", "asks", "working").
local function requestColor(colors: Colors, state: string): string
    if state == "needs you" or state == "asks" then
        return colors.states.blocked.text
    elseif state == "review" then
        return colors.roles.violet
    elseif state == "done" then
        return colors.states.done.text
    elseif state == "failed" then
        return colors.states.error.text
    end
    return colors.states.working.text
end

-- The request block of a pane, as two lines: a stripe in the color of the
-- state of the task, who gave the task to whom, its size and id, then the
-- request itself. Each line is the item "task". @p colors are those of the
-- window of the pane.
function M.requestLines(task: string, request: any, colors: Colors): { { any } }
    local color = requestColor(colors, request.state)
    return {
        {
            { text = "▌", fg = color, item = "task" },
            { text = " " .. request.line .. " ", fg = colors.roles.text_muted, item = "task" },
            { spacer = true },
            { text = if request.state ~= "" then " " .. request.state .. " " else "", fg = color, bold = true, item = "task" },
        },
        {
            { text = "▌", fg = color, item = "task" },
            { text = " " .. request.text, fg = colors.roles.text, item = "task" },
        },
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

-- The tones that a row of a select dialog of Afterglow takes.
local SelectTones: { [string]: boolean } = { muted = true, accent = true, blocked = true, error = true, done = true }

-- @p tone when a dialog of Afterglow takes it, else nil.
function M.selectTone(tone: any): string?
    return if type(tone) == "string" and SelectTones[tone] then tone else nil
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
                tone = M.selectTone(task.tone),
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
        table.insert(items, { id = task.id, title = task.title, tone = task.tone })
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

-- The actions panel of the task @p task in the task list: a title, the
-- actions and a note. @p hasPane tells whether a pane shows the task. The ids
-- are the actions of the `task` command, and `size` and `give`, which ask
-- for big or small and for the bot next. An action that cannot run now is
-- not in the list.
function M.taskActions(task: any, bots: { string }, hasPane: boolean, forge: any): any
    local items: { any } = {}
    if hasPane then
        table.insert(items, { id = "pane", title = "Open pane" })
    end
    if task.question ~= nil then
        table.insert(items, { id = "answer", title = "Answer the question…", tone = "blocked" })
    end
    if task.active then
        table.insert(items, { id = "size", title = "Big or small" })
        if #bots > 0 then
            table.insert(items, { id = "give", title = "Give to bot…" })
        end
    end
    for index, pr in ipairs(task.prs) do
        if M.pullUrl(forge, pr) then
            table.insert(items, { id = "pr:" .. tostring(index), title = "Open PR", detail = M.clean(pr, 60) })
        end
    end
    if string.sub(task.directory, 1, 1) == "/" then
        table.insert(items, { id = "directory", title = "Worktree", detail = "(a new tab)" })
    end
    table.insert(items, { id = "messages", title = "Messages", detail = "(nocti tasks show)" })
    if task.active then
        table.insert(items, { id = "cancel", title = "Cancel the task", tone = "error" })
    end
    return {
        title = task.id .. " · actions",
        note = "The actions change the task only through nocti tasks. Open pane focuses the pane whose agent_x_task is " .. task.id .. ".",
        items = items,
    }
end

-- The menu of the task @p task. @p bots are the bots that take a task, and
-- @p hasPane tells whether a pane shows the task. The ids are the actions of
-- the `task` command: pane, messages, answer, big, small, give:BOT, pr:N,
-- directory and cancel.
function M.taskMenu(task: any, bots: { string }, hasPane: boolean, forge: any): { any }
    local items: { any } = {
        { id = "pane", title = "Open pane", enabled = hasPane },
        { id = "answer", title = "Answer the question…", enabled = task.question ~= nil },
        { title = "Big or small", enabled = task.active, items = {
            { id = "big", title = "Big" },
            { id = "small", title = "Small" },
        } },
    }
    local give = {}
    for _, bot in ipairs(bots) do
        table.insert(give, { id = "give:" .. bot, title = M.displayName(bot), checked = if bot == task.bot then true else nil })
    end
    if #give > 0 then
        table.insert(items, { title = "Give to bot", enabled = task.active, items = give })
    end
    table.insert(items, { separator = true })
    for index, pr in ipairs(task.prs) do
        if M.pullUrl(forge, pr) then
            table.insert(items, { id = "pr:" .. tostring(index), title = "Open PR " .. pr })
        end
    end
    table.insert(items, { id = "directory", title = "Worktree in a tab", enabled = string.sub(task.directory, 1, 1) == "/" })
    table.insert(items, { id = "messages", title = "Messages (nocti tasks show)" })
    table.insert(items, { separator = true })
    table.insert(items, { id = "cancel", title = "Cancel the task", enabled = task.active })
    return items
end

-- The titles of the settings of the task list that the palette changes.
local SettingTitles: { [string]: string } = {
    ["slot-ask"] = "Ask me before a slot over 15 min",
    ["auto-spawn"] = "Auto-spawn workers for open tasks",
}

-- "Aster" for the id "aster".
function M.displayName(id: string): string
    return string.upper(string.sub(id, 1, 1)) .. string.sub(id, 2)
end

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
    local waiting = if type(panel.waiting) == "number" and panel.waiting >= 0 then math.floor(panel.waiting) else 0
    commands["slot-holders"] = {
        summary = "Show the Slots tab of the bottom panel, or print it",
        palette = string.format("Show who holds the slots · %d/%d held%s", held, total, if waiting > 0 then string.format(" · %d %s", waiting, if waiting == 1 then "waits" else "wait") else ""),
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
                palette = string.format("%s: %s", SettingTitles[key] or ("Setting " .. key), now),
                setting = key,
                value = turned,
            }
            count += 1
        end
    end
    for _, slot in ipairs(slots) do
        if type(slot) == "table" and slot.free == true and type(slot.slot) == "number" and slot.slot == math.floor(slot.slot) and slot.slot >= 1 and slot.slot <= 64 and count < M.MaxRuntimeCommands then
            local holder = M.clean(slot.holder, 40)
            local idle = if type(slot.idle_minutes) == "number" and slot.idle_minutes >= 6 then string.format(" · idle %dm", math.floor(slot.idle_minutes)) else ""
            commands["free-slot-" .. tostring(slot.slot)] = {
                summary = string.format("Stop the run that holds build slot %d. It stops only the scope of the slot, after its lock, unit and pid match, and refuses an --exclusive run", slot.slot),
                palette = string.format("Free slot %d · %s%s", slot.slot, if holder ~= "" then M.displayName(holder) else "no name", idle),
                -- An idle slot is the one to free: red, as its row in the Slots tab.
                tone = if idle ~= "" then "error" else nil,
                slot = slot.slot,
                holder = holder,
                pid = if type(slot.pid) == "number" and slot.pid >= 1 and slot.pid == math.floor(slot.pid) then slot.pid else nil,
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
        specs[name] = { summary = command.summary, palette = command.palette, tone = command.tone }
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
        table.insert(parts, name .. "\1" .. commands[name].palette .. "\1" .. (commands[name].tone or ""))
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
    if open ~= "tab" and open ~= "split" and open ~= "detached" then
        return nil, string.format('"open" of the bot %s is not "tab", "split" or "detached"', bot)
    end
    if entry.prompt_flag ~= nil and type(entry.prompt_flag) ~= "string" then
        return nil, string.format('"prompt_flag" of the bot %s is no text', bot)
    end
    if entry.ask_rules ~= nil and (type(entry.ask_rules) ~= "string" or string.sub(entry.ask_rules, 1, 1) ~= "/" or #entry.ask_rules > 4096) then
        return nil, string.format('"ask_rules" of the bot %s is no absolute path', bot)
    end
    return { argv = argv, env = env, prompt_flag = entry.prompt_flag, open = open, ask_rules = entry.ask_rules }, nil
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

-- The lines of `nocti check` that a notice shows: the ✓, ✕ and ▲ lines,
-- each on its own line, 8 at most. An empty text for none.
function M.checkLines(stdout: any): string
    if type(stdout) ~= "string" then
        return ""
    end
    local lines = {}
    for line in string.gmatch(stdout, "[^\n]+") do
        local first = string.sub(line, 1, 3)
        if (first == "✓" or first == "✕" or first == "▲") and #lines < 8 then
            table.insert(lines, M.clean(line, 160))
        end
    end
    return if #lines > 0 then table.concat(lines, "\n") .. "\n" else ""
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
