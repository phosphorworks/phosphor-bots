// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Needs.h"

#include "SlotWatch.h"
#include "Status.h"
#include "Verifier.h"

#include <algorithm>
#include <format>
#include <map>

namespace Nocti {

using Json = nlohmann::json;

Json needsOwner(TaskList& list, const std::string& program)
{
    // The task that each bot has now: a slot and a stopped call are the bot's, and so its task's.
    std::map<std::string, std::int64_t> taskOf;
    for (const auto& task : list.list("active"))
        if (!task.bot.empty() && task.state != "open" && !taskOf.contains(task.bot))
            taskOf[task.bot] = task.id;
    const auto taskName = [&](const std::string& bot) -> Json {
        const auto it = taskOf.find(bot);
        return it == taskOf.end() ? Json(nullptr) : Json(std::format("T-{}", it->second));
    };
    std::map<std::int64_t, std::string> botOf;
    for (const auto& task : list.list("active"))
        botOf[task.id] = task.bot;
    std::vector<Json> items;
    for (const auto& question : list.openQuestions()) {
        const std::string task = std::format("T-{}", question.task);
        // The bot that has the task now gets the answer. A task with no bot keeps the bot that asked.
        const std::string bot = botOf[question.task].empty() ? question.bot : botOf[question.task];
        // After "--" every word is the text of the answer, also an option that starts with "--".
        const Json answer = {program, "tasks", "answer", task, "--question", std::to_string(question.id), "--"};
        Json actions = Json::array();
        for (const auto& option : question.options) {
            Json argv = answer;
            argv.push_back(option);
            actions.push_back({{"label", option}, {"argv", std::move(argv)}});
        }
        items.push_back({{"kind", "question"},
                         {"bot", bot},
                         {"task", task},
                         {"text", cutLine(question.question, 200)},
                         {"since", question.asked},
                         {"question", question.id},
                         {"options", question.options},
                         {"answer_argv", answer},
                         {"actions", std::move(actions)}});
    }
    for (const auto& notice : list.notices(200)) {
        if (notice.kind != "slot")
            continue;
        const auto key = parseSlotKey(notice.key);
        items.push_back({{"kind", "slot"},
                         {"bot", notice.bot},
                         {"task", taskName(notice.bot)},
                         {"text", notice.text},
                         {"since", notice.created},
                         {"slot", key ? Json(key->slot) : Json(nullptr)},
                         {"key", notice.key},
                         {"actions", Json::array()}});
    }
    for (const auto& ask : list.asks())
        items.push_back({{"kind", "ask"},
                         {"bot", ask.bot},
                         {"task", taskName(ask.bot)},
                         {"text", ask.reason},
                         {"since", ask.created},
                         {"reason", ask.reason},
                         {"command", ask.command},
                         {"session", ask.session},
                         {"call", ask.call},
                         {"agent", ask.agent},
                         {"directory", ask.directory},
                         {"actions", Json::array()}});
    // The third verifier run in a row with a goal not met: the bot did not get there, and the owner decides.
    for (const auto& task : list.notMetTasks()) {
        Json notMet = Json::array();
        std::string reason;
        for (const auto& goal : list.goals(task.id)) {
            if (goal.verdict != "not met")
                continue;
            notMet.push_back({{"goal", goal.position}, {"text", goal.text}, {"note", goal.note}});
            reason += std::format("{}goal {}{}", reason.empty() ? "" : ", ", goal.position,
                                  goal.note.empty() ? "" : ": " + goal.note);
        }
        items.push_back(
            {{"kind", "verify"},
             {"bot", task.bot},
             {"task", task.name()},
             {"request", cutLine(task.request, 200)},
             {"text",
              cutLine(std::format("{} verifier runs in a row with a goal not met: {}", task.notMetStreak, reason),
                      300)},
             {"since", task.verifyAt},
             {"streak", task.notMetStreak},
             {"reason", reason},
             {"not_met", std::move(notMet)},
             {"actions", Json::array({{{"label", "Show"}, {"argv", {program, "tasks", "show", task.name()}}}})}});
    }
    std::stable_sort(items.begin(), items.end(), [](const Json& a, const Json& b) {
        return a["since"].get<std::int64_t>() < b["since"].get<std::int64_t>();
    });
    return Json(std::move(items));
}

Json taskCard(TaskList& list, const Task& task)
{
    Json card = toJson(task);
    const auto goals = list.goals(task.id);
    const auto report = list.report(task.id);
    int met = 0;
    for (const auto& goal : goals)
        met += goal.verdict == "met";
    card["report_sent"] = report.has_value();
    card["report_at"] = report ? report->updated : 0;
    card["goals_total"] = goals.size();
    card["goals_met"] = met;
    card["verify_line"] = verifyLine(task, goals);
    return card;
}

std::string needsText(const Json& needs)
{
    if (!needs.is_array() || needs.empty())
        return "nothing waits for the owner\n";
    std::string out;
    for (const auto& item : needs) {
        const std::string kind = item["kind"].get<std::string>();
        const std::string bot = item["bot"].get<std::string>();
        out += std::format("{} {}{}{}: {}", clockText(item["since"].get<std::int64_t>()), kind,
                           bot.empty() ? "" : " " + bot,
                           item["task"].is_string() ? " " + item["task"].get<std::string>() : std::string(),
                           item["text"].get<std::string>());
        if (kind == "question" && !item["options"].empty()) {
            out += " [";
            for (std::size_t i = 0; i < item["options"].size(); ++i)
                out += (i ? " | " : "") + item["options"][i].get<std::string>();
            out += "]";
        } else if (kind == "ask" && !item["command"].get<std::string>().empty()) {
            out += std::format(" ({})", item["command"].get<std::string>());
        }
        out += "\n";
    }
    return out;
}

} // namespace Nocti
