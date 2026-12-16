// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Rows.h"

#include "TestDir.h"
#include "Usage.h"

#include <gtest/gtest.h>

#include <format>

using namespace Nocti;
using Json = nlohmann::json;

namespace {

constexpr std::int64_t Now = 1'000'000;

// Characters that a view must not get, as bytes: the compiler warns of a bidirectional control in a source.
const std::string LineSeparator = "\xE2\x80\xA8";
const std::string ParagraphSeparator = "\xE2\x80\xA9";
const std::string RightToLeftOverride = "\xE2\x80\xAE";
const std::string LeftToRightIsolate = "\xE2\x81\xA6";
const std::string RightToLeftMark = "\xE2\x80\x8F";
const std::string ArabicLetterMark = "\xD8\x9C";
const std::string Replacement = "\xEF\xBF\xBD"; // U+FFFD

/// What run-slot, pr-wait and afterglow print, by the last word of the program's path.
CommandRunner fakeTools(std::vector<std::vector<std::string>>* calls = nullptr)
{
    return [calls](const std::vector<std::string>& argv) -> std::optional<std::string> {
        if (calls)
            calls->push_back(argv);
        if (argv[0].ends_with("/run-slot"))
            return Json{
                {"slots",
                 {{{"slot", 1},
                   {"state", "held"},
                   {"pid", 4242},
                   {"holder", "nocti"},
                   {"command", {"cmake", "--build", "build", "-j12"}},
                   {"cwd", "/w"},
                   {"since", Now - 720.5},
                   {"exclusive", false},
                   {"idle_seconds", 400}},
                  {{"slot", 2}, {"state", "held"}, {"holder", "bench"}, {"since", Now - 60}, {"exclusive", true}}}},
                {"waiters", {{{"pid", 4300}, {"holder", "phee"}, {"command", {"ctest"}}, {"since", Now - 100}}}}}
                .dump();
        if (argv[0].ends_with("/pr-wait"))
            return Json{{"runs",
                         {{{"pid", 5000},
                           {"merge", true},
                           {"prs",
                            {{{"pr", "workspace#70"},
                              {"owner", "phosphorworks"},
                              {"repo", "workspace"},
                              {"number", 70},
                              {"result", nullptr},
                              {"checks_passed", 5},
                              {"checks_total", 7},
                              {"waits_for_merge", true}},
                             {{"pr", "Afterglow#31"},
                              {"owner", "phosphorworks"},
                              {"repo", "Afterglow"},
                              {"number", 31},
                              {"result", "failed"},
                              {"checks_passed", 6},
                              {"checks_total", 7},
                              {"waits_for_merge", false}},
                             {{"pr", "packaging#9"},
                              {"owner", "phosphorworks"},
                              {"repo", "packaging"},
                              {"number", 9},
                              {"result", "passed"},
                              {"checks_passed", 7},
                              {"checks_total", 7},
                              {"waits_for_merge", false}},
                             {{"pr", "evil#1"},
                              {"owner", "a b"},
                              {"repo", "x;rm"},
                              {"number", 1},
                              {"result", "conflict"},
                              {"checks_passed", 0},
                              {"checks_total", 0}}}}}}}}
                .dump();
        if (argv[0] == "afterglow")
            return Json::array({{{"name", "nocti"}, {"attached", true}, {"created", Now - 11520}, {"used", Now}},
                                {{"name", "scratch"}, {"attached", true}, {"created", Now - 90000}, {"used", Now}},
                                {{"name", "noctiluca"}, {"created", Now - 80000}, {"used", Now}},
                                {{"name", "phee:fix-x"}, {"created", Now - 30000}, {"used", Now}},
                                {{"name", "7"}, {"agent", true}, {"created", Now - 20000}, {"used", Now - 600}}})
                .dump();
        return std::nullopt;
    };
}

/// A task list with a router, two worker bots and tasks in each state that the rows show.
struct World : TestDir
{
    TaskList list;
    std::vector<std::vector<std::string>> calls;

    World()
        : TestDir("rows")
        , list(file("tasks.db"), [] {
            return Now - 50;
        })
    {
        list.registerBot({"tavi", "", "router", "lead", "", dir("state/tavi"), 0, {}, 0, {}});
        list.registerBot(
            {"nocti", "claude-1", "claude", "worker,reviewer", "worker=opus", dir("state/nocti"), 0, {}, 0, {}});
        list.registerBot({"phee", "claude-2", "claude", "", "", dir("state/phee"), 0, {}, 0, {}});
        list.setCooldown("phee", Now + 3600, "a rate limit");
        write("state/tavi/router.json",
              Json{{"format", 1},
                   {"bot", "tavi"},
                   {"model", "qwen3-route:8b"},
                   {"since", Now - 3600},
                   {"updated", Now - 5},
                   {"messages", 40},
                   {"model_answers", 30},
                   {"model_seconds", 0.061},
                   {"handed", 12}}
                  .dump());
        NewTask routed;
        routed.request = "check the OBS rebuild of 3.6.2";
        routed.directory = "/pw/.worktrees/obs-check/packaging";
        routed.size = "small";
        routed.routeStep = "model";
        routed.routeProbability = 0.93;
        routed.source = "tavi";
        list.add(routed); // T-1
        list.add({"a task that waits", "", "", "", "", {}, "cli", "", false}); // T-2
        list.claim(1, "nocti", "claude-1");
        TaskChange change;
        change.state = "working";
        change.progress = "reads the build log";
        change.prs = {"packaging#70"};
        list.update(1, "nocti", change);
        list.setReason(2, "no .claude setup");
        list.notice("check", "T-2 stays open: no .claude setup", 2, {}, "wait-T-2");
        list.notice("route", "the model of the route gives no answer", 0, {}, "model-down");
        Usage usage;
        usage.fiveHour = UsageWindow{62, Now + 5000, Now - 240};
        usage.sevenDay = UsageWindow{40.4, Now + 90000, Now - 7200};
        writeUsage(usagePath(file("state/nocti")), usage);
    }
    StatusSources sources()
    {
        StatusSources out;
        out.run = fakeTools(&calls);
        out.locked = [this](const std::string& lock) {
            return lock == file("state/nocti") + "/nocti.lock" || lock == file("state/tavi") + "/tavi.lock";
        };
        out.root = "/pw";
        out.now = Now;
        return out;
    }
    FleetFacts facts()
    {
        return gatherFleet(list, sources());
    }
};

const Json* rowTitled(const Json& rows, const std::string& start)
{
    for (const auto& row : rows["rows"])
        if (row["title"].get<std::string>().starts_with(start))
            return &row;
    return nullptr;
}

} // namespace

TEST(Rows, ACleanTextHasNoControlCharacterAndFitsItsBytes)
{
    EXPECT_EQ(cleanText("a\tb\nc\x1b[31m\x7f", 100), "a b c [31m ");
    // A line separator, a paragraph separator and a bidirectional control: the palette refuses them.
    EXPECT_EQ(cleanText("a" + LineSeparator + "b" + ParagraphSeparator + "c" + RightToLeftOverride + "d"
                            + LeftToRightIsolate + "e" + RightToLeftMark + "f" + ArabicLetterMark + "g",
                        100),
              "a b c d e f g");
    // A C1 control character.
    EXPECT_EQ(cleanText("a\xC2\x9B"
                        "b",
                        100),
              "a b");
    // Bytes that are not UTF-8: a lone continuation byte, a cut character, an overlong form, a surrogate.
    EXPECT_EQ(cleanText("a\x80"
                        "b",
                        100),
              "a" + Replacement + "b");
    EXPECT_EQ(cleanText("a\xE2\x82", 100), "a" + Replacement + Replacement);
    EXPECT_EQ(cleanText("\xC0\xAF", 100), Replacement + Replacement);
    EXPECT_EQ(cleanText("\xED\xA0\x80", 100), Replacement + Replacement + Replacement);
    // A cut is at a character, and the ellipsis is inside the limit.
    EXPECT_EQ(cleanText("abcdefgh", 8), "abcdefgh");
    EXPECT_EQ(cleanText("abcdefghi", 8), "abcde…");
    EXPECT_EQ(cleanText("ääääää", 8), "ää…");
    EXPECT_LE(cleanText(std::string(1000, 'x'), 128).size(), 128U);
    EXPECT_EQ(cleanText("", 8), "");
    EXPECT_EQ(cleanText("abc", 2), "");
}

TEST(Rows, TheBotsSectionHasTheRouterTheBotsAndTheTasks)
{
    World world;
    const Json rows = rowsJson(botRows(world.facts()));
    ASSERT_EQ(rows["rows"].size(), 4U) << rows.dump(2);

    // The lead card of the router, from router.json and the list.
    const Json& lead = rows["rows"][0];
    EXPECT_EQ(lead["title"], "tavi · router");
    EXPECT_EQ(lead["state"], "working");
    EXPECT_EQ(lead["lines"],
              (Json{"model qwen3-route:8b · 0.06 s per message", "handed 12 · open 1 · 40 messages", "up 1h 0m"}));
    EXPECT_FALSE(lead.contains("pane_var"));

    // A bot with a task: account, task, roles, agent, directory, usage windows with their age, the slot.
    const Json& nocti = rows["rows"][1];
    EXPECT_EQ(nocti["title"], "nocti · claude-1");
    EXPECT_EQ(nocti["state"], "working");
    EXPECT_EQ(nocti["meter"], 62);
    EXPECT_EQ(nocti["lines"][0], "T-1 working · small · check the OBS rebuild of 3.6.2");
    EXPECT_EQ(nocti["lines"][1], "worker,reviewer · claude (worker=opus) · in obs-check/packaging");
    EXPECT_EQ(nocti["lines"][2], "5h 62% (4m old) · 7d 40% (2h 0m old)");
    EXPECT_EQ(nocti["lines"][3], "holds slot 1 for 12m · reads the build log");
    EXPECT_EQ(nocti["pane_var"], (Json{{"name", "agent_x_account"}, {"value", "claude-1"}}));

    // A bot with no session, in a cooldown, that waits for a slot.
    const Json& phee = rows["rows"][2];
    EXPECT_EQ(phee["title"], "phee · claude-2");
    EXPECT_EQ(phee["state"], "error");
    EXPECT_FALSE(phee.contains("meter"));
    EXPECT_EQ(phee["lines"][0], "no session");
    EXPECT_EQ(phee["lines"][1], "no role · claude");
    EXPECT_TRUE(phee["lines"][2].get<std::string>().starts_with("5h unknown · 7d unknown · cooldown until "));
    EXPECT_TRUE(phee["lines"][2].get<std::string>().ends_with("(a rate limit)"));
    EXPECT_EQ(phee["lines"][3], "waits for a build slot 1m");

    // The count of the tasks, with the open ones.
    const Json& tasks = rows["rows"][3];
    EXPECT_EQ(tasks["title"], "tasks · 1 open · 0 done today");
    EXPECT_EQ(tasks["lines"], (Json{"T-2 open · no bot · a task that waits [no .claude setup]"}));
}

TEST(Rows, ACardSaysReportSentOnlyWhenTheTaskHasAReport)
{
    World world;
    EXPECT_EQ(rowsJson(botRows(world.facts()))["rows"][1]["lines"][3], "holds slot 1 for 12m · reads the build log");
    world.list.setReport(1, "nocti", "The rebuild is green. SECRET-REPORT-TEXT");
    const Json rows = rowsJson(botRows(world.facts()));
    EXPECT_EQ(rows["rows"][1]["lines"][3], "holds slot 1 for 12m · report sent · reads the build log");
    // The text of the report stays in the list.
    EXPECT_EQ(rows.dump().find("SECRET-REPORT-TEXT"), std::string::npos);
    EXPECT_EQ(panelJson(world.facts()).dump().find("SECRET-REPORT-TEXT"), std::string::npos);
    EXPECT_EQ(rowsJson(needsRows(world.facts())).dump().find("SECRET-REPORT-TEXT"), std::string::npos);
}

TEST(Rows, ARouterWithNoStateFileHasAnEmptyCard)
{
    World world;
    std::filesystem::remove(world.path / "state/tavi/router.json");
    const Json rows = rowsJson(botRows(world.facts()));
    EXPECT_EQ(rows["rows"][0]["title"], "tavi · router");
    EXPECT_EQ(rows["rows"][0]["lines"], (Json{"no state yet"}));
    // A file that is no JSON object is no state either.
    world.write("state/tavi/router.json", "[1, 2");
    EXPECT_EQ(rowsJson(botRows(world.facts()))["rows"][0]["lines"], (Json{"no state yet"}));
}

TEST(Rows, TheTopBarCountsTheSlotsAndGivesTheAgeOfTheOldestBotSession)
{
    World world;
    const Json rows = rowsJson(topbarRows(world.facts()));
    ASSERT_EQ(rows["rows"].size(), 2U);
    EXPECT_EQ(rows["rows"][0]["title"], "slots 2/2 held · 1 waits");
    EXPECT_EQ(rows["rows"][0]["state"], "blocked");
    // "scratch" and "noctiluca" are older, and are no sessions of a bot. "phee:fix-x" is the session of a
    // bot by its name, and "7" by its kind: the first one is the oldest.
    EXPECT_EQ(rows["rows"][1]["title"], "bots up 8h 20m");

    // With no answer of run-slot and of afterglow.
    StatusSources none = world.sources();
    none.run = [](const std::vector<std::string>&) -> std::optional<std::string> {
        return std::nullopt;
    };
    const Json unknown = rowsJson(topbarRows(gatherFleet(world.list, none)));
    ASSERT_EQ(unknown["rows"].size(), 1U);
    EXPECT_EQ(unknown["rows"][0]["title"], "slots unknown");
    EXPECT_EQ(unknown["rows"][0]["state"], "error");
}

TEST(Rows, TheNeedsYouTabGetsTheTasksThePullRequestsAndTheNotices)
{
    World world;
    const Json rows = rowsJson(needsRows(world.facts()));

    // An open task with a reason.
    const Json* open = rowTitled(rows, "T-2 stays open");
    ASSERT_TRUE(open) << rows.dump(2);
    EXPECT_EQ((*open)["title"], "T-2 stays open: no .claude setup");
    EXPECT_EQ((*open)["state"], "blocked");
    EXPECT_EQ((*open)["lines"], (Json{"a task that waits"}));

    // A pull request that ended badly, with its link as an argument list and no shell.
    const Json* failed = rowTitled(rows, "Afterglow#31");
    ASSERT_TRUE(failed);
    EXPECT_EQ((*failed)["title"], "Afterglow#31: failed");
    EXPECT_EQ((*failed)["state"], "error");
    EXPECT_EQ(
        (*failed)["actions"],
        (Json{{{"title", "Show PR"}, {"argv", {"xdg-open", "https://github.com/phosphorworks/Afterglow/pull/31"}}}}));
    const Json* passed = rowTitled(rows, "packaging#9");
    ASSERT_TRUE(passed);
    EXPECT_EQ((*passed)["title"], "packaging#9: checks passed 7/7");
    EXPECT_EQ((*passed)["state"], "done");
    // A pull request that still waits is no row.
    EXPECT_FALSE(rowTitled(rows, "workspace#70"));
    // An owner or a repository that is no name makes no link.
    const Json* evil = rowTitled(rows, "evil#1");
    ASSERT_TRUE(evil);
    EXPECT_FALSE(evil->contains("actions"));

    // A notice of no task shows. The notice of T-2 shows with its task only.
    const Json* notice = rowTitled(rows, "the model of the route");
    ASSERT_TRUE(notice);
    EXPECT_EQ((*notice)["state"], "blocked");
    int forTask = 0;
    for (const auto& row : rows["rows"])
        forTask += row["title"].get<std::string>().find("T-2") != std::string::npos;
    EXPECT_EQ(forTask, 1);
}

TEST(Rows, ATaskThatWaitsForTheOwnerLinksItsPane)
{
    World world;
    world.list.setGoals(1, {"the rebuild is green"});
    for (const char* run : {"run-1", "run-2", "run-3"})
        world.list.setVerdicts(1, run, {{1, "", "not met", ""}});
    ASSERT_TRUE(world.list.get(1)->needsOwner);
    const FleetFacts facts = world.facts();
    const Json rows = rowsJson(needsRows(facts));
    const Json* waits = rowTitled(rows, "T-1 waits for you");
    ASSERT_TRUE(waits) << rows.dump(2);
    EXPECT_EQ((*waits)["state"], "blocked");
    EXPECT_EQ((*waits)["lines"][0], "check the OBS rebuild of 3.6.2");
    EXPECT_EQ((*waits)["pane_var"], (Json{{"name", "agent_x_task"}, {"value", "T-1"}}));
    // The card of the bot says so too.
    const Json cards = rowsJson(botRows(facts));
    EXPECT_EQ(cards["rows"][1]["state"], "blocked");
    EXPECT_NE(cards["rows"][1]["lines"][3].get<std::string>().find("waits for you"), std::string::npos);
}

TEST(Rows, TheVerifierRunsShowOnTheCardAndInTheNeedsYouTab)
{
    World world;
    world.list.setGoals(1, {"the rebuild is green", "the log has no warning"}, true);
    world.list.setReport(1, "nocti", "SECRET-REPORT-TEXT");
    // Every goal met: a row that is done, and the count on the card.
    world.list.setVerdicts(1, "run-1", {{1, "", "met", ""}, {2, "", "met", ""}}, "phee");
    FleetFacts facts = world.facts();
    Json rows = rowsJson(needsRows(facts));
    const Json* met = rowTitled(rows, "T-1: 2/2 goals met · nocti did the work");
    ASSERT_TRUE(met) << rows.dump(2);
    EXPECT_EQ((*met)["state"], "done");
    EXPECT_EQ((*met)["lines"][0], "check the OBS rebuild of 3.6.2");
    EXPECT_TRUE((*met)["lines"][1].get<std::string>().starts_with("verifier · on the account of phee · "));
    EXPECT_EQ((*met)["pane_var"], (Json{{"name", "agent_x_task"}, {"value", "T-1"}}));
    Json cards = rowsJson(botRows(facts));
    EXPECT_NE(cards["rows"][1]["lines"][3].get<std::string>().find("report sent · 2/2 goals met"), std::string::npos)
        << cards.dump(2);
    EXPECT_NE(panelJson(facts).dump().find("verifier: 2/2 goals met"), std::string::npos);
    const auto all = [](const FleetFacts& read) {
        return rowsText(needsRows(read)) + rowsText(botRows(read)) + panelJson(read).dump();
    };
    // No row, no card and no tab has the text of the report.
    EXPECT_EQ(all(facts).find("SECRET-REPORT-TEXT"), std::string::npos);

    // A goal not met is the bot's to correct: no row. After three runs in a row the task waits for the owner,
    // with the goal and the note of the verifier.
    const std::vector<Goal> bad = {{1, "", "met", ""}, {2, "", "not met", "a warning at line 40"}};
    world.list.setVerdicts(1, "run-2", bad, "phee");
    rows = rowsJson(needsRows(world.facts()));
    EXPECT_FALSE(rowTitled(rows, "T-1:")) << rows.dump(2);
    EXPECT_FALSE(rowTitled(rows, "T-1 waits for you"));
    world.list.setVerdicts(1, "run-3", bad, "phee");
    world.list.setVerdicts(1, "run-4", bad, "phee");
    facts = world.facts();
    rows = rowsJson(needsRows(facts));
    const Json* waits = rowTitled(rows, "T-1 waits for you");
    ASSERT_TRUE(waits) << rows.dump(2);
    EXPECT_EQ((*waits)["state"], "blocked");
    EXPECT_EQ((*waits)["lines"][0], "check the OBS rebuild of 3.6.2");
    EXPECT_EQ((*waits)["lines"][1], "3 verifier runs in a row with a goal not met: goal 2: a warning at line 40");
    EXPECT_EQ((*waits)["pane_var"], (Json{{"name", "agent_x_task"}, {"value", "T-1"}}));
    int forTask = 0;
    for (const auto& row : rows["rows"])
        forTask += row["title"].get<std::string>().starts_with("T-1");
    EXPECT_EQ(forTask, 1) << "one row for the task";
    cards = rowsJson(botRows(facts));
    EXPECT_NE(cards["rows"][1]["lines"][3].get<std::string>().find("1/2 goals met"), std::string::npos);
    EXPECT_EQ(all(facts).find("SECRET-REPORT-TEXT"), std::string::npos);
    // A check that fails for the next report of that task adds no second row for the task.
    world.list.failVerification(1, "run-5", "the verifier ended with the exit status 1", "phee");
    rows = rowsJson(needsRows(world.facts()));
    forTask = 0;
    for (const auto& row : rows["rows"])
        forTask += row["title"].get<std::string>().starts_with("T-1");
    EXPECT_EQ(forTask, 1) << rows.dump(2);
    EXPECT_TRUE(rowTitled(rows, "T-1 waits for you"));

    // A task that its bot ended as done still waits, and has its row.
    world.list.finish(1, "nocti", "done");
    rows = rowsJson(needsRows(world.facts()));
    waits = rowTitled(rows, "T-1 waits for you");
    ASSERT_TRUE(waits) << rows.dump(2);
    EXPECT_EQ((*waits)["lines"][0], "check the OBS rebuild of 3.6.2");
    EXPECT_NE((*waits)["lines"].dump().find("goal 2: a warning at line 40"), std::string::npos);

    // A check that failed is a row with the reason, and the card says so.
    World other;
    other.list.setGoals(1, {"the rebuild is green"}, true);
    other.list.failVerification(1, "run-1", "the verifier ended with the exit status 1", "phee");
    facts = other.facts();
    rows = rowsJson(needsRows(facts));
    const Json* failed = rowTitled(rows, "T-1: check failed: the verifier ended with the exit status 1");
    ASSERT_TRUE(failed) << rows.dump(2);
    EXPECT_EQ((*failed)["state"], "error");
    EXPECT_NE(rowsJson(botRows(facts))["rows"][1]["lines"][3].get<std::string>().find("check failed"),
              std::string::npos);
    // The Board tab has the line with the state of an error.
    bool boardLine = false;
    const Json panel = panelJson(facts);
    for (const auto& row : panel["tabs"]["board"]["rows"])
        if (row["text"].get<std::string>().find("verifier: check failed") != std::string::npos) {
            boardLine = true;
            EXPECT_EQ(row["state"], "error");
        }
    EXPECT_TRUE(boardLine);

    // The owner gives a task with a met run to another bot: the verdict was of the work of the bot before,
    // so no row says that the new bot did the work.
    World given;
    given.list.setGoals(1, {"the rebuild is green"}, true);
    given.list.setVerdicts(1, "run-1", {{1, "", "met", ""}}, "phee");
    ASSERT_TRUE(rowTitled(rowsJson(needsRows(given.facts())), "T-1: 1/1 goals met"));
    given.list.give(1, "phee");
    EXPECT_FALSE(rowTitled(rowsJson(needsRows(given.facts())), "T-1:"));
    EXPECT_EQ(given.list.get(1)->verifyState, "");
    EXPECT_EQ(given.list.goals(1)[0].verdict, "");
}

TEST(Rows, EverySourceOfTheNeedsYouTabIsInOneList)
{
    // A later kind of row is one more source in needsSources().
    World world;
    const FleetFacts facts = world.facts();
    std::vector<Row> fromSources;
    for (const RowSource source : needsSources())
        source(facts, fromSources);
    EXPECT_EQ(rowsJson(fromSources), rowsJson(needsRows(facts)));
    EXPECT_GE(needsSources().size(), 4U);
}

TEST(Rows, TheRowsStayInsideTheLimitsOfAgentFleet)
{
    // More than 32 rows: 31 stay, and one row counts the others.
    std::vector<Row> many;
    for (int i = 0; i < 40; ++i)
        many.push_back({std::format("row {}", i), "idle", {}, {}, {}, {}, {}});
    const Json cut = rowsJson(many);
    ASSERT_EQ(cut["rows"].size(), RowLimits::Rows);
    EXPECT_EQ(cut["rows"][30]["title"], "row 30");
    EXPECT_EQ(cut["rows"][31]["title"], "and 9 more");

    // Each text is cut to its limit, and a row keeps 4 lines and 4 actions.
    Row big;
    big.title = std::string(500, 't');
    big.state = "no state";
    big.meter = 250;
    big.lines = {std::string(1000, 'l'), "", "two", "three", "four", "five"};
    big.varName = "agent_x_account";
    big.varValue = std::string(65, 'v');
    for (int i = 0; i < 6; ++i)
        big.actions.push_back({std::string(40, 'a'), {"xdg-open", "https://example.org/"}});
    big.actions.push_back({"", {"true"}});
    const Json one = rowsJson({big})["rows"][0];
    EXPECT_EQ(one["title"].get<std::string>().size(), RowLimits::Title);
    EXPECT_FALSE(one.contains("state"));
    EXPECT_EQ(one["meter"], 100);
    ASSERT_EQ(one["lines"].size(), RowLimits::Lines);
    EXPECT_EQ(one["lines"][0].get<std::string>().size(), RowLimits::Line);
    EXPECT_EQ(one["lines"][3], "four");
    // A value that a cut would change links no pane.
    EXPECT_FALSE(one.contains("pane_var"));
    ASSERT_EQ(one["actions"].size(), RowLimits::Actions);
    EXPECT_LE(one["actions"][0]["title"].get<std::string>().size(), RowLimits::ActionTitle);

    // A row with no title, and an action with no command, would refuse the whole output.
    Row empty;
    empty.title = " \n ";
    empty.actions.push_back({"Run", {}});
    empty.actions.push_back({"Long", {std::string(5000, 'x')}});
    const Json bare = rowsJson({empty})["rows"][0];
    EXPECT_EQ(bare["title"], "-");
    EXPECT_FALSE(bare.contains("actions"));

    // The whole output stays under 64 KiB: the last rows go.
    std::vector<Row> heavy;
    for (int i = 0; i < 32; ++i) {
        Row row;
        // A quote takes two bytes in JSON.
        row.title = std::string(128, '"');
        row.lines = {std::string(256, '"'), std::string(256, '"'), std::string(256, '"'), std::string(256, '"')};
        for (int j = 0; j < 4; ++j)
            row.actions.push_back({"Show", {"xdg-open", std::string(4000, 'u')}});
        heavy.push_back(std::move(row));
    }
    const std::string text = rowsText(heavy);
    EXPECT_LE(text.size(), RowLimits::Bytes);
    const Json parsed = Json::parse(text);
    EXPECT_LT(parsed["rows"].size(), 32U);
    EXPECT_TRUE(parsed["rows"].back()["title"].get<std::string>().starts_with("and "));
    EXPECT_EQ(text.back(), '\n');
    EXPECT_EQ(text.find('\n'), text.size() - 1);
}

TEST(Rows, ControlCharactersAndBrokenTextOfTheListNeverReachARow)
{
    World world;
    NewTask task;
    task.request = "fix \x1b]0;title\x07 the\nbuild \xff\xfe " + RightToLeftOverride + " now";
    task.source = "cli";
    const Task made = world.list.add(task);
    world.list.setReason(made.id, "bad\treason\x01");
    world.list.registerBot({"aster", "agy\n1", "agy", "worker\x1b", "", world.dir("state/aster"), 0, {}, 0, {}});
    const FleetFacts facts = world.facts();
    const auto clean = [](const std::string& text) {
        for (const unsigned char c : text)
            if (c < 0x20 && c != '\n')
                return false;
        return text.find(RightToLeftOverride) == std::string::npos && text.find('\x7f') == std::string::npos;
    };
    for (const std::string& text :
         {rowsText(botRows(facts)), rowsText(needsRows(facts)), rowsText(topbarRows(facts)), panelJson(facts).dump(),
          taskListJson(world.list.list("all"), world.list.bots()).dump(), spawnJson(facts).dump()}) {
        EXPECT_TRUE(clean(text)) << text;
        // nlohmann writes a control character of a text as \u00XX: none is left to write.
        EXPECT_EQ(text.find("\\u00"), std::string::npos) << text;
        EXPECT_FALSE(Json::parse(text, nullptr, false).is_discarded());
    }
    // An account with a control character links no pane: the variable of the pane could not match.
    const Json rows = rowsJson(botRows(facts));
    const Json* aster = rowTitled(rows, "aster");
    ASSERT_TRUE(aster);
    EXPECT_FALSE(aster->contains("pane_var"));
}

TEST(Rows, OnlyTheRequestOfATaskGoesOut)
{
    // The list holds questions, answers, reports, goals and notes of the verifier. A view of Afterglow
    // shows the request, the oldest open question and "report sent", and nothing else of them.
    World world;
    world.list.setGoals(1, {"GOAL-TEXT is met"});
    world.list.setVerdicts(1, "run-1", {{1, "", "not met", "VERDICT-NOTE"}});
    world.list.ask(1, "nocti", "FIRST-QUESTION?", {"OPTION-ONE", "OPTION-TWO"});
    world.list.answer(1, "ANSWER-TEXT");
    world.list.ask(1, "nocti", "which branch is the base?", {"OPTION-THREE"});
    world.list.setReport(1, "nocti", "REPORT-TEXT");
    world.list.recordAsk("nocti", "SESSION-ID", world.file("pw"), "git tag SECRET-COMMAND", "a tag asks first",
                         "CALL-ID");
    const FleetFacts facts = world.facts();
    const std::string all = rowsText(botRows(facts)) + rowsText(needsRows(facts)) + rowsText(topbarRows(facts))
        + panelJson(facts).dump() + taskListJson(world.list.list("all"), world.list.bots()).dump()
        + spawnJson(facts).dump();
    for (const char* secret : {"GOAL-TEXT", "VERDICT-NOTE", "FIRST-QUESTION", "OPTION-ONE", "OPTION-TWO", "ANSWER-TEXT",
                               "REPORT-TEXT", "SECRET-COMMAND", "SESSION-ID", "CALL-ID"})
        EXPECT_EQ(all.find(secret), std::string::npos) << secret;
    // The answers of the open question are the actions of its row, and a stopped call shows its reason.
    EXPECT_NE(rowsText(needsRows(facts)).find("OPTION-THREE"), std::string::npos);
    EXPECT_NE(rowsText(needsRows(facts)).find("a tag asks first"), std::string::npos);
    // No path of a state folder, and no command line of another tool than the slots.
    EXPECT_EQ(all.find(world.path.string()), std::string::npos);
    // The Board tab shows the question that waits.
    EXPECT_NE(panelJson(facts)["tabs"]["board"].dump().find("asks: which branch is the base?"), std::string::npos);
}

TEST(Rows, ThePanelHasTheFourTabsTheRequestLinesTheSlotsAndTheSettings)
{
    World world;
    world.list.setReport(1, "nocti", "done");
    const Json panel = panelJson(world.facts());
    const Json& tabs = panel["tabs"];

    EXPECT_EQ(tabs["slots"]["label"], "Slots 2/2");
    ASSERT_EQ(tabs["slots"]["rows"].size(), 3U);
    EXPECT_EQ(tabs["slots"]["rows"][0]["text"],
              "1     nocti                12m      idle 6m    cmake --build build -j12");
    EXPECT_EQ(tabs["slots"]["rows"][0]["state"], "blocked");
    EXPECT_EQ(tabs["slots"]["rows"][0]["slot"], 1);
    EXPECT_NE(tabs["slots"]["rows"][1]["text"].get<std::string>().find("exclusive"), std::string::npos);
    EXPECT_NE(tabs["slots"]["rows"][2]["text"].get<std::string>().find("waits"), std::string::npos);
    EXPECT_TRUE(tabs["slots"]["header"].get<std::string>().starts_with("Slot  Holder"));

    EXPECT_EQ(tabs["board"]["label"], "Board 2");
    ASSERT_EQ(tabs["board"]["rows"].size(), 4U) << tabs["board"].dump(2);
    EXPECT_EQ(tabs["board"]["rows"][0]["text"], "T-1    working  nocti      check the OBS rebuild of 3.6.2");
    EXPECT_EQ(tabs["board"]["rows"][0]["task"], "T-1");
    EXPECT_EQ(tabs["board"]["rows"][1]["text"], "       report sent");
    EXPECT_EQ(tabs["board"]["rows"][2]["state"], "blocked");
    EXPECT_EQ(tabs["board"]["rows"][3]["text"], "       stays open: no .claude setup");

    EXPECT_EQ(tabs["pr_waits"]["label"], "PR waits 4");
    EXPECT_EQ(tabs["pr_waits"]["rows"][0]["state"], "working");
    EXPECT_EQ(tabs["pr_waits"]["rows"][0]["url"], "https://github.com/phosphorworks/workspace/pull/70");
    EXPECT_NE(tabs["pr_waits"]["rows"][0]["text"].get<std::string>().find("5/7     merges when green"),
              std::string::npos);
    EXPECT_EQ(tabs["pr_waits"]["rows"][1]["state"], "error");
    EXPECT_FALSE(tabs["pr_waits"]["rows"][3].contains("url"));

    EXPECT_EQ(tabs["notices"]["label"], "Notices 3");
    EXPECT_EQ(tabs["notices"]["rows"][1]["task"], "T-2");

    // The request line of a pane: who gave the task to whom, and what decided the route.
    EXPECT_EQ(panel["requests"],
              (Json{{"T-1",
                     {{"line", "tavi → nocti · small request · by model 0.93"},
                      {"text", "check the OBS rebuild of 3.6.2"}}}}));
    // What the palette commands are made of.
    EXPECT_EQ(panel["slots"],
              (Json{{{"slot", 1}, {"state", "held"}, {"holder", "nocti"}, {"free", true}},
                    {{"slot", 2}, {"state", "held"}, {"holder", "bench"}, {"free", false}}}));
    EXPECT_EQ(panel["settings"], (Json{{"slot-ask", "on"}}));
    EXPECT_EQ(panel["tools"],
              (Json{{"run_slot", "/pw/workspace/tools/run-slot"}, {"change", "/pw/workspace/tools/change"}}));
}

TEST(Rows, APanelWithNoToolsSaysSo)
{
    World world;
    StatusSources none = world.sources();
    none.root.clear();
    const Json panel = panelJson(gatherFleet(world.list, none));
    EXPECT_EQ(panel["tabs"]["slots"]["label"], "Slots ?");
    EXPECT_EQ(panel["tabs"]["slots"]["rows"][0]["state"], "error");
    EXPECT_EQ(panel["tabs"]["pr_waits"]["label"], "PR waits ?");
    EXPECT_TRUE(panel["tools"].is_null());
    EXPECT_TRUE(panel["slots"].empty());
}

TEST(Rows, ATabOfThePanelKeepsFewRows)
{
    World world;
    for (int i = 0; i < 80; ++i)
        world.list.add({std::format("task {}", i), "", "", "", "", {}, "cli", "", false});
    const Json panel = panelJson(world.facts());
    EXPECT_EQ(panel["tabs"]["board"]["label"], "Board 82");
    EXPECT_EQ(panel["tabs"]["board"]["rows"].size(), 32U);
    // The package reads at most 256 KiB. The panel stays far below.
    EXPECT_LT(panel.dump().size(), 64U * 1024);
    // The rows of the section stay inside the limits with many open tasks too.
    EXPECT_LE(rowsText(botRows(world.facts())).size(), RowLimits::Bytes);
    EXPECT_LE(rowsJson(needsRows(world.facts()))["rows"].size(), RowLimits::Rows);
}

TEST(Rows, TheItemsOfTheOwnerAreRowsWithTheirActions)
{
    World world;
    world.list.ask(1, "nocti", "which branch is the base?", {"main", "v3.6"});
    world.list.ask(1, "nocti", "one of many?", {"a", "b", "c", "d", "e"});
    world.list.recordAsk("nocti", "session-1", "/pw", "git tag v1.0.0", "a tag asks the owner first", "call-1");
    world.list.notice("slot", "slot 1: nocti holds it for 20m", 0, "nocti", "slot-1-4242-1");
    FleetFacts facts = world.facts();
    facts.program = "/opt/bin/nocti";
    const Json rows = rowsJson(needsRows(facts));

    // A question: one action for each answer, as the command line of the answer with the path of this program.
    const Json* question = nullptr;
    const Json* many = nullptr;
    for (const auto& row : rows["rows"])
        if (row["title"] == "T-1 · nocti asks")
            (row["lines"][0] == "which branch is the base?" ? question : many) = &row;
    ASSERT_TRUE(question) << rows.dump(2);
    EXPECT_EQ((*question)["state"], "blocked");
    EXPECT_EQ((*question)["pane_var"], (Json{{"name", "agent_x_task"}, {"value", "T-1"}}));
    ASSERT_EQ((*question)["actions"].size(), 2U);
    EXPECT_EQ((*question)["actions"][0],
              (Json{{"title", "main"},
                    {"argv", {"/opt/bin/nocti", "tasks", "answer", "T-1", "--question", "1", "--", "main"}}}));
    EXPECT_EQ((*question)["lines"].size(), 1U);
    // A row has 4 actions. With more answers, a line names the command of another answer.
    ASSERT_TRUE(many);
    EXPECT_EQ((*many)["actions"].size(), 4U);
    EXPECT_EQ((*many)["lines"][1], "another answer: nocti tasks answer T-1 --question 2 TEXT");

    // An answer with a control character is no action, and the row names the command of another answer.
    world.list.ask(1, "nocti", "a third question?", {"fine", "bad\x1b[31m"});
    FleetFacts dirty = world.facts();
    const Json dirtyRows = rowsJson(needsRows(dirty));
    const Json* third = nullptr;
    for (const auto& row : dirtyRows["rows"])
        if (row["title"] == "T-1 · nocti asks" && row["lines"][0] == "a third question?")
            third = &row;
    ASSERT_TRUE(third);
    EXPECT_EQ((*third)["actions"].size(), 1U);
    EXPECT_EQ((*third)["lines"][1], "another answer: nocti tasks answer T-1 --question 3 TEXT");
    EXPECT_EQ(rowsText(needsRows(dirty)).find("\\u001b"), std::string::npos);

    // A path of the program with such a character makes no action at all.
    dirty.program = "/opt/b\x1b/nocti";
    const Json noActions = rowsJson(needsRows(dirty));
    for (const auto& row : noActions["rows"])
        if (row["title"] == "T-1 · nocti asks") {
            EXPECT_FALSE(row.contains("actions"));
            EXPECT_TRUE(row["lines"][1].get<std::string>().starts_with("another answer: "));
        }
    EXPECT_EQ(noActions.dump().find("\\u001b"), std::string::npos);

    // A task that also waits after three verifier runs with a goal not met keeps its own row.
    EXPECT_FALSE(rowTitled(dirtyRows, "T-1 waits for you"));
    world.list.setGoals(1, {"the rebuild is green"});
    for (const char* run : {"run-1", "run-2", "run-3"})
        world.list.setVerdicts(1, run, {{1, "", "not met", ""}});
    EXPECT_TRUE(rowTitled(rowsJson(needsRows(world.facts())), "T-1 waits for you"));

    // A stopped call: the reason of the rule, and never the command.
    const Json* ask = rowTitled(rows, "T-1 · nocti asks before a call");
    ASSERT_TRUE(ask);
    EXPECT_EQ((*ask)["lines"], (Json{"a tag asks the owner first"}));
    EXPECT_EQ(rows.dump().find("git tag"), std::string::npos);

    // The task of a question has the row of the question, and no second row that says "waits for you".
    EXPECT_FALSE(rowTitled(rows, "T-1 waits for you"));

    // A held slot is one row, not a second one as a notice.
    int slots = 0;
    for (const auto& row : rows["rows"])
        slots += row["title"] == "slot 1: nocti holds it for 20m";
    EXPECT_EQ(slots, 1);
}

TEST(Rows, ANoticeWithNoKeyLeavesTheNeedsYouTabAfterADay)
{
    World world;
    {
        // Two notices of two days ago: one with a key, which stays until it closes, and one with none.
        TaskList old(world.file("tasks.db"), [] {
            return Now - 2 * 86400;
        });
        old.notice("route", "an old notice with a key", 0, {}, "old-key");
        old.notice("route", "an old notice with no key");
    }
    world.list.notice("route", "a new notice with no key");
    const Json rows = rowsJson(needsRows(world.facts()));
    EXPECT_TRUE(rowTitled(rows, "an old notice with a key"));
    EXPECT_FALSE(rowTitled(rows, "an old notice with no key"));
    EXPECT_TRUE(rowTitled(rows, "a new notice with no key"));
    // The Notices tab of the panel keeps all of them.
    EXPECT_NE(panelJson(world.facts())["tabs"]["notices"].dump().find("an old notice with no key"), std::string::npos);
}

TEST(Rows, TheTaskListOfThePackageKeepsTheNewestTasksAndNamesTheOpenQuestion)
{
    World world;
    world.list.ask(1, "nocti", "which branch is the base?", {});
    std::vector<Task> many;
    for (int i = 1; i <= 620; ++i) {
        Task task;
        task.id = i;
        task.request = std::format("task {}", i);
        task.directory = i == 620 ? std::string(2000, 'd') : "/pw/workspace";
        task.prs = std::vector<std::string>(20, "packaging#70");
        many.push_back(task);
    }
    const Json list = taskListJson(many, world.list.bots(), world.list.openQuestions());
    ASSERT_EQ(list["tasks"].size(), 500U);
    EXPECT_EQ(list["tasks"][0]["id"], "T-121");
    EXPECT_EQ(list["tasks"][499]["id"], "T-620");
    EXPECT_EQ(list["tasks"][499]["directory"], "");
    EXPECT_EQ(list["tasks"][0]["prs"].size(), 8U);
    EXPECT_LT(list.dump().size(), 256U * 1024);
    // The oldest open question of a task, with its number.
    const Json one =
        taskListJson({*world.list.get(1), *world.list.get(2)}, world.list.bots(), world.list.openQuestions());
    EXPECT_EQ(one["tasks"][0]["question"], (Json{{"number", 1}, {"text", "which branch is the base?"}}));
    EXPECT_TRUE(one["tasks"][1]["question"].is_null());
}

TEST(Rows, TheTaskListOfThePackageHasOneTitleForEachTask)
{
    World world;
    world.list.cancel(2);
    const Json all = taskListJson(world.list.list("all"), world.list.bots());
    ASSERT_EQ(all["tasks"].size(), 2U);
    EXPECT_EQ(all["tasks"][0]["id"], "T-1");
    EXPECT_EQ(all["tasks"][0]["title"], "T-1 working · nocti · check the OBS rebuild of 3.6.2");
    EXPECT_EQ(all["tasks"][0]["prs"], (Json{"packaging#70"}));
    EXPECT_EQ(all["tasks"][0]["directory"], "/pw/.worktrees/obs-check/packaging");
    EXPECT_TRUE(all["tasks"][0]["active"]);
    EXPECT_FALSE(all["tasks"][1]["active"]);
    EXPECT_EQ(all["tasks"][1]["title"], "T-2 failed · no bot · a task that waits [canceled]");
    // The router takes no task.
    EXPECT_EQ(all["bots"], (Json{"nocti", "phee"}));
}

TEST(Rows, TheSpawnStepsGetTheBotsTheOpenTasksAndTheWorktrees)
{
    World world;
    world.write("pw/workspace/workspace.repos", "");
    world.dir("pw/.worktrees/obs-check/packaging");
    world.dir("pw/.worktrees/obs-check/workspace");
    world.dir("pw/.worktrees/fix-x/Afterglow");
    world.write("pw/.worktrees/a-file", "");
    StatusSources sources = world.sources();
    sources.root = world.file("pw");
    const Json spawn = spawnJson(gatherFleet(world.list, sources));
    ASSERT_EQ(spawn["bots"].size(), 2U);
    EXPECT_EQ(spawn["bots"][0]["id"], "nocti");
    EXPECT_EQ(spawn["bots"][0]["agent"], "claude");
    EXPECT_TRUE(spawn["bots"][0]["locked"]);
    EXPECT_EQ(spawn["bots"][0]["title"],
              "nocti · claude · claude-1 · 5h 62% (4m old) · 7d 40% (2h 0m old) · lock held: a session runs");
    EXPECT_FALSE(spawn["bots"][1]["locked"]);
    EXPECT_TRUE(spawn["bots"][1]["title"].get<std::string>().ends_with(" · free"));
    EXPECT_NE(spawn["bots"][1]["title"].get<std::string>().find("cooldown until"), std::string::npos);
    EXPECT_EQ(
        spawn["tasks"],
        (Json{{{"id", "T-2"}, {"bot", ""}, {"title", "T-2 open · no bot · a task that waits [no .claude setup]"}}}));
    EXPECT_EQ(spawn["root"], world.file("pw"));
    EXPECT_EQ(spawn["workspace"], world.file("pw/workspace"));
    EXPECT_EQ(spawn["change"], world.file("pw/workspace/tools/change"));
    ASSERT_EQ(spawn["worktrees"].size(), 3U);
    EXPECT_EQ(spawn["worktrees"][0],
              (Json{{"path", world.file("pw/.worktrees/fix-x/Afterglow")}, {"title", "fix-x/Afterglow"}}));
    EXPECT_EQ(spawn["worktrees"][2]["title"], "obs-check/workspace");
}
