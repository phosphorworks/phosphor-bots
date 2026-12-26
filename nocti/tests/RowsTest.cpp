// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Rows.h"

#include "Session.h"
#include "TestDir.h"
#include "Usage.h"

#include <gtest/gtest.h>

#include <format>

using namespace Nocti;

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
                   {"score", "36/38"},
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

/// The text of a rich text of Agent Fleet: a string, or the texts of its spans.
std::string plain(const Json& rich)
{
    if (rich.is_string())
        return rich.get<std::string>();
    std::string out;
    if (rich.is_array())
        for (const auto& span : rich)
            out += span.value("text", "");
    return out;
}

const Json* rowTitled(const Json& rows, const std::string& start)
{
    for (const auto& row : rows["rows"])
        if (plain(row["title"]).starts_with(start))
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
    const FleetFacts facts = world.facts();

    // The LEAD section: the card of the router, from router.json and the list.
    const Json lead = rowsJson(leadRows(facts), {{}, "violet"});
    ASSERT_EQ(lead["rows"].size(), 1U) << lead.dump(2);
    EXPECT_EQ(lead["tone"], "violet");
    EXPECT_EQ(lead["rows"][0]["title"],
              (Json{{{"text", "Tavi"}}, {{"text", " router · local model"}, {"tone", "muted"}}}));
    EXPECT_EQ(lead["rows"][0]["icon"], "◆");
    EXPECT_EQ(lead["rows"][0]["state"], "working");
    EXPECT_EQ(lead["rows"][0]["lines"], (Json{"qwen3-route:8b · 36/38 · 0.06 s", "routed 1 today · 1 open"}));
    EXPECT_FALSE(lead["rows"][0].contains("pane_var"));

    // The BOTS section: one card for each bot that is no router, and the usage stop.
    const Json rows = rowsJson(botRows(facts), botsHead(facts));
    ASSERT_EQ(rows["rows"].size(), 2U) << rows.dump(2);
    EXPECT_EQ(rows["subtitle"], "stop at 95%");

    // A bot with a task: its roles, place and goals, its step, its directory, its usage windows with their
    // age, and the slot that it holds.
    const Json& nocti = rows["rows"][0];
    EXPECT_EQ(nocti["title"], (Json{{{"text", "Nocti"}}, {{"text", " claude-1"}, {"tone", "muted"}}}));
    EXPECT_EQ(nocti["state"], "working");
    EXPECT_EQ(nocti["badge"], "T-1");
    EXPECT_FALSE(nocti.contains("meter"));
    ASSERT_EQ(nocti["lines"].size(), 5U) << nocti.dump(2);
    EXPECT_EQ(nocti["lines"][0], "worker,reviewer · worktree · no plan");
    EXPECT_EQ(nocti["lines"][1], "on: reads the build log");
    EXPECT_EQ(nocti["lines"][2], "⎇ obs-check/packaging");
    EXPECT_EQ(plain(nocti["lines"][3]), "5h 62% 4m ago · 7d 40% 2h 0m ago");
    EXPECT_EQ(nocti["lines"][4], (Json{{{"text", "holds slot 1 · "}}, {{"text", "idle 6m"}, {"tone", "error"}}}));
    EXPECT_EQ(nocti["pane_var"], (Json{{"name", "agent_x_account"}, {"value", "claude-1"}}));
    EXPECT_TRUE(nocti["pane_details"]);

    // A bot with no session, in a cooldown, that waits for a slot. Unknown quotas are omitted.
    const Json& phee = rows["rows"][1];
    EXPECT_EQ(plain(phee["title"]), "Phee claude-2");
    EXPECT_EQ(phee["state"], "error");
    EXPECT_FALSE(phee.contains("badge"));
    EXPECT_EQ(phee["lines"][0], "no role · no session");
    EXPECT_TRUE(plain(phee["lines"][1]).starts_with("cooldown until "));
    EXPECT_TRUE(plain(phee["lines"][1]).ends_with("(a rate limit)"));
    EXPECT_EQ(phee["lines"][1][0]["tone"], "error");
    EXPECT_EQ(plain(phee["lines"][2]), "! waits for a build slot · 1m");

    // The context of the last session is the meter, and a window at 80% or more has a color.
    Usage usage;
    usage.fiveHour = UsageWindow{62, Now + 5000, Now - 240};
    usage.sevenDay = UsageWindow{88, Now + 90000, Now - 240};
    usage.context = UsageWindow{41, 0, Now - 240};
    writeUsage(usagePath(world.file("state/nocti")), usage);
    const Json fuller = rowsJson(botRows(world.facts()))["rows"][0];
    EXPECT_EQ(fuller["meter"], 41);
    EXPECT_EQ(fuller["meter_label"], "context");
    EXPECT_EQ(fuller["lines"][3][4], (Json{{"text", "88%"}, {"tone", "blocked"}}));
}

TEST(Rows, ACardSaysReportSentOnlyWhenTheTaskHasAReport)
{
    World world;
    const auto hasLine = [](const Json& row, const std::string& text) {
        for (const auto& line : row["lines"])
            if (plain(line) == text)
                return true;
        return false;
    };
    EXPECT_FALSE(hasLine(rowsJson(botRows(world.facts()))["rows"][0], "✓ report sent"));
    world.list.setReport(1, "nocti", "The rebuild is green. SECRET-REPORT-TEXT");
    const Json rows = rowsJson(botRows(world.facts()));
    EXPECT_TRUE(hasLine(rows["rows"][0], "✓ report sent")) << rows.dump(2);
    // The text of the report stays in the list.
    EXPECT_EQ(rows.dump().find("SECRET-REPORT-TEXT"), std::string::npos);
    EXPECT_EQ(panelJson(world.facts()).dump().find("SECRET-REPORT-TEXT"), std::string::npos);
    EXPECT_EQ(rowsJson(needsRows(world.facts())).dump().find("SECRET-REPORT-TEXT"), std::string::npos);
}

TEST(Rows, ARouterWithNoStateFileHasAnEmptyCard)
{
    World world;
    std::filesystem::remove(world.path / "state/tavi/router.json");
    const Json rows = rowsJson(leadRows(world.facts()));
    EXPECT_EQ(plain(rows["rows"][0]["title"]), "Tavi router · local model");
    EXPECT_EQ(rows["rows"][0]["lines"], (Json{"no state yet"}));
    // A file that is no JSON object is no state either.
    world.write("state/tavi/router.json", "[1, 2");
    EXPECT_EQ(rowsJson(leadRows(world.facts()))["rows"][0]["lines"], (Json{"no state yet"}));
}

TEST(Rows, TheTopBarCountsTheSlotsAndGivesTheAgeOfTheOldestBotSession)
{
    World world;
    const Json rows = rowsJson(topbarRows(world.facts()));
    ASSERT_EQ(rows["rows"].size(), 2U);
    EXPECT_EQ(rows["rows"][0]["title"],
              (Json{{{"text", "slots "}, {"tone", "muted"}},
                    {{"text", "2/2 held"}, {"tone", "error"}},
                    {{"text", " · 1 waits"}, {"tone", "muted"}}}));
    EXPECT_EQ(rows["rows"][0]["state"], "blocked");
    // "scratch" and "noctiluca" are older, and are no sessions of a bot. "phee:fix-x" is the session of a
    // bot by its name, and "7" by its kind: the first one is the oldest.
    EXPECT_EQ(plain(rows["rows"][1]["title"]), "● bot sessions up 8h 20m");

    // With no answer of run-slot and of afterglow.
    StatusSources none = world.sources();
    none.run = [](const std::vector<std::string>&) -> std::optional<std::string> {
        return std::nullopt;
    };
    const Json unknown = rowsJson(topbarRows(gatherFleet(world.list, none)));
    ASSERT_EQ(unknown["rows"].size(), 1U);
    EXPECT_EQ(plain(unknown["rows"][0]["title"]), "slots unknown");
    EXPECT_EQ(unknown["rows"][0]["state"], "error");
}

TEST(Rows, TheNeedsYouTabGetsTheTasksThePullRequestsAndTheNotices)
{
    // The tab has what only the owner can do. An open task, a pull request and a notice are in the TASKS
    // section and the tabs of the bottom panel.
    World world;
    const Json rows = rowsJson(needsRows(world.facts()), needsHead());
    EXPECT_EQ(rows["subtitle"], "work goes on");
    EXPECT_TRUE(rows["rows"].empty()) << rows.dump(2);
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
    EXPECT_EQ(cards["rows"][0]["state"], "blocked");
    EXPECT_NE(cards["rows"][0]["lines"].dump().find("▲ waits for you"), std::string::npos) << cards.dump(2);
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
    EXPECT_TRUE(plain((*met)["lines"][1]).starts_with("verifier · on the account of phee · "));
    EXPECT_EQ((*met)["pane_var"], (Json{{"name", "agent_x_task"}, {"value", "T-1"}}));
    Json cards = rowsJson(botRows(facts));
    EXPECT_EQ(cards["rows"][0]["lines"][0], "worker,reviewer · worktree · 2/2 done");
    EXPECT_NE(cards["rows"][0]["lines"].dump().find("✓ report sent"), std::string::npos) << cards.dump(2);
    EXPECT_NE(cards["rows"][0]["lines"].dump().find("2/2 goals met"), std::string::npos) << cards.dump(2);
    EXPECT_NE(panelJson(facts)["tabs"]["board"].dump().find("2/2 goals met · nocti did the work"), std::string::npos);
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
        forTask += plain(row["title"]).starts_with("T-1");
    EXPECT_EQ(forTask, 1) << "one row for the task";
    cards = rowsJson(botRows(facts));
    EXPECT_NE(cards["rows"][0]["lines"].dump().find("1/2 goals met"), std::string::npos);
    EXPECT_EQ(all(facts).find("SECRET-REPORT-TEXT"), std::string::npos);
    // A check that fails for the next report of that task adds no second row for the task.
    world.list.failVerification(1, "run-5", "the verifier ended with the exit status 1", "phee");
    rows = rowsJson(needsRows(world.facts()));
    forTask = 0;
    for (const auto& row : rows["rows"])
        forTask += plain(row["title"]).starts_with("T-1");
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
    EXPECT_NE(rowsJson(botRows(facts))["rows"][0]["lines"].dump().find("✕ check failed"), std::string::npos);
    // The row of the task in the Board tab has the state of an error, and the line in its report cell.
    const Json board = panelJson(facts)["tabs"]["board"];
    ASSERT_EQ(board["rows"].size(), 1U);
    EXPECT_EQ(board["rows"][0]["state"], "error");
    EXPECT_NE(board["rows"][0]["text"].get<std::string>().find("check failed"), std::string::npos);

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
    EXPECT_EQ(needsSources().size(), 3U);
}

TEST(Rows, TheRowsStayInsideTheLimitsOfAgentFleet)
{
    // More than 32 rows: 31 stay, and one row counts the others.
    std::vector<Row> many;
    for (int i = 0; i < 40; ++i) {
        Row row;
        row.title = std::format("row {}", i);
        row.state = "idle";
        many.push_back(std::move(row));
    }
    const Json cut = rowsJson(many);
    ASSERT_EQ(cut["rows"].size(), RowLimits::Rows);
    EXPECT_EQ(cut["rows"][30]["title"], "row 30");
    EXPECT_EQ(cut["rows"][31]["title"], "and 9 more");

    // Each text is cut to its limit, and a row keeps 8 lines and 4 actions.
    Row big;
    big.title = std::string(500, 't');
    big.state = "no state";
    big.meter = 250;
    big.meterLabel = std::string(40, 'm');
    big.badge = std::string(40, 'b');
    big.icon = "ab";
    big.footer = std::string(400, 'f');
    big.lines = {std::string(1000, 'l'), "", "two", "three", "four", "five", "six", "seven", "eight", "nine"};
    big.varName = "agent_x_account";
    big.varValue = std::string(65, 'v');
    big.paneDetails = true;
    for (int i = 0; i < 6; ++i)
        big.actions.push_back({std::string(40, 'a'), {"xdg-open", "https://example.org/"}, std::string(200, 'p')});
    big.actions.push_back({"", {"true"}, {}});
    big.options = true;
    const Json one = rowsJson({big})["rows"][0];
    EXPECT_EQ(one["title"].get<std::string>().size(), RowLimits::Title);
    EXPECT_FALSE(one.contains("state"));
    EXPECT_FALSE(one.contains("icon"));
    EXPECT_EQ(one["meter"], 100);
    EXPECT_LE(one["meter_label"].get<std::string>().size(), RowLimits::MeterLabel);
    EXPECT_LE(one["badge"].get<std::string>().size(), RowLimits::Badge);
    EXPECT_LE(one["footer"].get<std::string>().size(), RowLimits::Footer);
    ASSERT_EQ(one["lines"].size(), RowLimits::Lines);
    EXPECT_EQ(one["lines"][0].get<std::string>().size(), RowLimits::Line);
    EXPECT_EQ(one["lines"][3], "four");
    // A value that a cut would change links no pane, and asks for no details.
    EXPECT_FALSE(one.contains("pane_var"));
    EXPECT_FALSE(one.contains("pane_details"));
    ASSERT_EQ(one["actions"].size(), RowLimits::Actions);
    EXPECT_LE(one["actions"][0]["title"].get<std::string>().size(), RowLimits::ActionTitle);
    EXPECT_LE(one["actions"][0]["prompt"].get<std::string>().size(), RowLimits::Prompt);
    EXPECT_EQ(one["layout"], "options");

    // A rich text keeps 16 spans, and a tone that Agent Fleet does not know goes.
    Row rich;
    for (int i = 0; i < 20; ++i)
        rich.title.spans.push_back({std::format("{} ", i), i == 0 ? "loud" : "accent"});
    rich.icon = "◆";
    const Json spans = rowsJson({rich})["rows"][0];
    ASSERT_EQ(spans["title"].size(), RowLimits::Spans);
    EXPECT_EQ(spans["title"][0], (Json{{"text", "0 "}}));
    EXPECT_EQ(spans["title"][1], (Json{{"text", "1 "}, {"tone", "accent"}}));
    EXPECT_EQ(spans["icon"], "◆");
    // Layout "options" needs actions.
    Row noActions;
    noActions.title = "a question";
    noActions.options = true;
    EXPECT_FALSE(rowsJson({noActions})["rows"][0].contains("layout"));

    // A row with no title, and an action with no command, would refuse the whole output.
    Row empty;
    empty.title = " \n ";
    empty.actions.push_back({"Run", {}, {}});
    empty.actions.push_back({"Long", {std::string(5000, 'x')}, {}});
    const Json bare = rowsJson({empty})["rows"][0];
    EXPECT_EQ(bare["title"], "-");
    EXPECT_FALSE(bare.contains("actions"));

    // The subtitle and the tone of the whole output.
    const Json head = rowsJson({}, {std::string(100, 's'), "violet"});
    EXPECT_LE(head["subtitle"].get<std::string>().size(), RowLimits::Subtitle);
    EXPECT_EQ(head["tone"], "violet");
    EXPECT_FALSE(rowsJson({}, {"", "loud"}).contains("tone"));

    // The whole output stays under 64 KiB: the last rows go.
    std::vector<Row> heavy;
    for (int i = 0; i < 32; ++i) {
        Row row;
        // A quote takes two bytes in JSON.
        row.title = std::string(128, '"');
        for (int j = 0; j < 8; ++j)
            row.lines.push_back(std::string(256, '"'));
        for (int j = 0; j < 4; ++j)
            row.actions.push_back({"Show", {"xdg-open", std::string(4000, 'u')}, {}});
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
         {rowsText(leadRows(facts)), rowsText(botRows(facts)), rowsText(openTaskRows(facts)),
          rowsText(needsRows(facts)), rowsText(topbarRows(facts)), panelJson(facts).dump(),
          taskListJson(world.list.list("all"), world.list.bots()).dump(), spawnJson(facts).dump()}) {
        EXPECT_TRUE(clean(text)) << text;
        // nlohmann writes a control character of a text as \u00XX: none is left to write.
        EXPECT_EQ(text.find("\\u00"), std::string::npos) << text;
        EXPECT_FALSE(Json::parse(text, nullptr, false).is_discarded());
    }
    // An account with a control character links no pane: the variable of the pane could not match.
    const Json rows = rowsJson(botRows(facts));
    const Json* aster = rowTitled(rows, "Aster");
    ASSERT_TRUE(aster);
    EXPECT_FALSE(aster->contains("pane_var"));
}

TEST(Rows, OnlyTheRequestOfATaskGoesOut)
{
    // The list holds questions, answers, reports, goals and notes of the verifier. A view of Afterglow
    // shows the request, the open questions and "report sent", and nothing else of them.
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
    const std::string all = rowsText(leadRows(facts)) + rowsText(botRows(facts)) + rowsText(openTaskRows(facts))
        + rowsText(needsRows(facts)) + rowsText(topbarRows(facts)) + panelJson(facts).dump()
        + taskListJson(world.list.list("all"), world.list.bots()).dump() + spawnJson(facts).dump();
    for (const char* secret : {"GOAL-TEXT", "VERDICT-NOTE", "FIRST-QUESTION", "OPTION-ONE", "OPTION-TWO", "ANSWER-TEXT",
                               "REPORT-TEXT", "SECRET-COMMAND", "SESSION-ID", "CALL-ID"})
        EXPECT_EQ(all.find(secret), std::string::npos) << secret;
    // The answers of the open question are the actions of its row, and a stopped call shows its reason.
    EXPECT_NE(rowsText(needsRows(facts)).find("OPTION-THREE"), std::string::npos);
    EXPECT_NE(rowsText(needsRows(facts)).find("a tag asks first"), std::string::npos);
    EXPECT_NE(rowsText(botRows(facts)).find("▲ asks before a call · a tag asks first"), std::string::npos);
    // No path of a state folder, and no command line of another tool than the slots.
    EXPECT_EQ(all.find(world.path.string()), std::string::npos);
    // The Board tab shows the question that waits.
    EXPECT_NE(panelJson(facts)["tabs"]["board"].dump().find("which branch is the base?"), std::string::npos);
}

TEST(Rows, ThePanelHasTheFourTabsTheRequestLinesTheSlotsAndTheSettings)
{
    World world;
    world.list.setReport(1, "nocti", "done");
    const Json panel = panelJson(world.facts());
    const Json& tabs = panel["tabs"];
    const auto cellText = [](const Json& row, std::size_t cell) {
        return plain(row["cells"][cell]);
    };

    // Slots: one row for each slot, then the runs that wait.
    const Json& slots = tabs["slots"];
    EXPECT_EQ(slots["label"], "Slots 2/2");
    EXPECT_EQ(slots["count_tone"], "error");
    EXPECT_EQ(slots["hint"], "tools/run-slot · 15G cap each · a held slot names its holder");
    ASSERT_EQ(slots["columns"].size(), 5U);
    EXPECT_EQ(slots["columns"][1], (Json{{"title", "HELD BY"}, {"width", 10}}));
    EXPECT_TRUE(slots["header"].get<std::string>().starts_with("SLOT  HELD BY"));
    ASSERT_EQ(slots["rows"].size(), 3U);
    const Json& idle = slots["rows"][0];
    EXPECT_EQ(cellText(idle, 0), "1");
    EXPECT_EQ(cellText(idle, 1), "Nocti");
    EXPECT_EQ(cellText(idle, 2), "cmake --build build -j12 · idle 6m");
    EXPECT_EQ(cellText(idle, 4), "12m 01s");
    EXPECT_EQ(idle["state"], "blocked");
    EXPECT_EQ(idle["tone"], "error");
    EXPECT_EQ(idle["button"], "Free slot");
    EXPECT_EQ(idle["slot"], 1);
    EXPECT_TRUE(idle["text"].get<std::string>().starts_with("1     Nocti     "));
    // run-slot --free refuses an exclusive run: no button.
    EXPECT_NE(cellText(slots["rows"][1], 2).find("exclusive"), std::string::npos);
    EXPECT_FALSE(slots["rows"][1].contains("button"));
    EXPECT_EQ(cellText(slots["rows"][2], 0), "waits");
    EXPECT_EQ(cellText(slots["rows"][2], 1), "Phee");

    // Board: one row for each task that a bot has. The open tasks are in the TASKS section.
    const Json& board = tabs["board"];
    EXPECT_EQ(board["label"], "Board 1");
    ASSERT_EQ(board["rows"].size(), 1U) << board.dump(2);
    EXPECT_EQ(board["rows"][0]["task"], "T-1");
    EXPECT_EQ(board["rows"][0]["state"], "working");
    EXPECT_EQ(board["rows"][0]["cells"][2], (Json{{{"text", "● working"}, {"tone", "working"}}}));
    EXPECT_EQ(cellText(board["rows"][0], 3), "check the OBS rebuild of 3.6.2");
    EXPECT_EQ(cellText(board["rows"][0], 4), "none");
    EXPECT_EQ(cellText(board["rows"][0], 5), "report sent");

    // PR waits: the bot and the task from the task list, the checks, the state and a button.
    const Json& pulls = tabs["pr_waits"];
    EXPECT_EQ(pulls["label"], "PR waits 4");
    EXPECT_EQ(pulls["rows"][0]["state"], "working");
    EXPECT_EQ(pulls["rows"][0]["url"], "https://github.com/phosphorworks/workspace/pull/70");
    EXPECT_EQ(pulls["rows"][0]["button"], "Show PR");
    EXPECT_EQ(cellText(pulls["rows"][0], 3), "5/7 passed");
    EXPECT_EQ(cellText(pulls["rows"][0], 4), "● checks run");
    EXPECT_EQ(pulls["rows"][1]["state"], "error");
    EXPECT_EQ(cellText(pulls["rows"][1], 4), "✕ failed");
    EXPECT_EQ(pulls["rows"][2]["cells"][3], (Json{{{"text", "7/7 passed"}, {"tone", "done"}}}));
    EXPECT_FALSE(pulls["rows"][3].contains("url"));
    EXPECT_FALSE(pulls["rows"][3].contains("button"));

    // Notices: the time, the kind as a word with its color, and the text.
    const Json& notices = tabs["notices"];
    EXPECT_EQ(notices["label"], std::format("Notices {}", notices["rows"].size()));
    bool ofTask = false;
    for (const auto& row : notices["rows"])
        if (row.value("task", "") == "T-2") {
            ofTask = true;
            EXPECT_EQ(row["cells"][1], (Json{{{"text", "failed check"}, {"tone", "error"}}}));
        }
    EXPECT_TRUE(ofTask) << notices.dump(2);

    // The request block of a pane: who gave the task to whom, what decided the route, and the state.
    EXPECT_EQ(panel["requests"],
              (Json{{"T-1",
                     {{"line", "tavi → nocti · small request · by model 0.93 · T-1"},
                      {"text", "check the OBS rebuild of 3.6.2"},
                      {"state", "working"}}}}));
    // What the palette commands are made of.
    EXPECT_EQ(panel["slots"],
              (Json{{{"slot", 1},
                     {"state", "held"},
                     {"holder", "nocti"},
                     {"bot", "nocti"},
                     {"pid", 4242},
                     {"idle_minutes", 6},
                     {"free", true}},
                    {{"slot", 2},
                     {"state", "held"},
                     {"holder", "bench"},
                     {"bot", "bench"},
                     {"pid", 0},
                     {"idle_minutes", 0},
                     {"free", false}}}));
    EXPECT_EQ(panel["waiting"], 1);
    ASSERT_EQ(panel["waiters"].size(), 1U);
    EXPECT_EQ(panel["waiters"][0]["bot"], "phee");
    EXPECT_EQ(panel["settings"], (Json{{"auto-spawn", "on"}, {"slot-ask", "on"}}));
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
    for (int i = 0; i < 80; ++i) {
        const Task task = world.list.add({std::format("task {}", i), "", "", "", "", {}, "cli", "", false});
        world.list.claim(task.id, "phee", "claude-2");
    }
    const Json panel = panelJson(world.facts());
    EXPECT_EQ(panel["tabs"]["board"]["label"], "Board 81");
    EXPECT_EQ(panel["tabs"]["board"]["rows"].size(), 32U);
    // The package reads at most 256 KiB. The panel stays far below.
    EXPECT_LT(panel.dump().size(), 64U * 1024);
    // The rows of the sections stay inside the limits with many tasks too.
    EXPECT_LE(rowsText(botRows(world.facts())).size(), RowLimits::Bytes);
    EXPECT_LE(rowsText(openTaskRows(world.facts())).size(), RowLimits::Bytes);
    EXPECT_LE(rowsJson(needsRows(world.facts()))["rows"].size(), RowLimits::Rows);
}

TEST(Rows, TheItemsOfTheOwnerAreRowsWithTheirActions)
{
    World world;
    world.list.ask(1, "nocti", "which branch is the base?", {"main", "v3.6"});
    world.list.ask(1, "nocti", "one of many?", {"a", "b", "c", "d", "e"});
    world.list.recordAsk("nocti", "session-1", "/pw", "git tag v1.0.0", "a tag asks the owner first", "call-1");
    world.list.notice("slot", "slot 1: nocti holds it for 20m", 0, "nocti", "slot:1:4242:1");
    world.list.notice("slot", "a slot notice with no key of a run", 0, "nocti");
    FleetFacts facts = world.facts();
    facts.program = "/opt/bin/nocti";
    const Json rows = rowsJson(needsRows(facts));

    // A question: one action for each answer, as the command line of the answer with the path of this
    // program, then "Other…", which asks for a text.
    const Json* question = nullptr;
    const Json* many = nullptr;
    for (const auto& row : rows["rows"])
        if (plain(row["title"]) == "Nocti asks · T-1 · task_ask")
            (row["lines"][0][0]["text"] == "which branch is the base?" ? question : many) = &row;
    ASSERT_TRUE(question) << rows.dump(2);
    EXPECT_EQ((*question)["state"], "blocked");
    EXPECT_EQ((*question)["icon"], "?");
    EXPECT_EQ((*question)["layout"], "options");
    EXPECT_EQ((*question)["footer"], "Nocti asks, it does not guess.");
    EXPECT_FALSE((*question).contains("merge"));
    EXPECT_EQ((*question)["lines"][0], (Json{{{"text", "which branch is the base?"}, {"tone", "strong"}}}));
    EXPECT_EQ((*question)["pane_var"], (Json{{"name", "agent_x_task"}, {"value", "T-1"}}));
    ASSERT_EQ((*question)["actions"].size(), 3U);
    EXPECT_EQ((*question)["actions"][0],
              (Json{{"title", "main"},
                    {"argv", {"/opt/bin/nocti", "tasks", "answer", "T-1", "--question", "1", "--", "main"}}}));
    EXPECT_EQ((*question)["actions"][2],
              (Json{{"title", "Other…"},
                    {"argv", {"/opt/bin/nocti", "tasks", "answer", "T-1", "--question", "1", "--"}},
                    {"prompt", "Answer of T-1"}}));
    EXPECT_EQ((*question)["lines"].size(), 1U);
    // A row has 4 actions: 3 answers and Other…. With more answers, a line names the command of another one.
    ASSERT_TRUE(many);
    EXPECT_EQ((*many)["actions"].size(), 4U);
    EXPECT_EQ((*many)["actions"][3]["title"], "Other…");
    EXPECT_EQ((*many)["lines"][1], "another answer: nocti tasks answer T-1 --question 2 TEXT");

    // An answer with a control character is no action, and the row names the command of another answer.
    world.list.ask(1, "nocti", "a third question?", {"fine", "bad\x1b[31m"});
    FleetFacts dirty = world.facts();
    const Json dirtyRows = rowsJson(needsRows(dirty));
    const Json* third = nullptr;
    for (const auto& row : dirtyRows["rows"])
        if (plain(row["title"]) == "Nocti asks · T-1 · task_ask" && plain(row["lines"][0]) == "a third question?")
            third = &row;
    ASSERT_TRUE(third);
    EXPECT_EQ((*third)["actions"].size(), 2U);
    EXPECT_EQ((*third)["lines"][1], "another answer: nocti tasks answer T-1 --question 3 TEXT");
    EXPECT_EQ(rowsText(needsRows(dirty)).find("\\u001b"), std::string::npos);

    // A path of the program with such a character makes no action at all.
    dirty.program = "/opt/b\x1b/nocti";
    const Json noActions = rowsJson(needsRows(dirty));
    for (const auto& row : noActions["rows"])
        if (plain(row["title"]) == "Nocti asks · T-1 · task_ask") {
            EXPECT_FALSE(row.contains("actions"));
            EXPECT_FALSE(row.contains("layout"));
            EXPECT_TRUE(row["lines"][1].get<std::string>().starts_with("another answer: "));
        }
    EXPECT_EQ(noActions.dump().find("\\u001b"), std::string::npos);

    // A task that also waits after three verifier runs with a goal not met keeps its own row.
    EXPECT_FALSE(rowTitled(dirtyRows, "T-1 waits for you"));
    world.list.setGoals(1, {"the rebuild is green"});
    for (const char* run : {"run-1", "run-2", "run-3"})
        world.list.setVerdicts(1, run, {{1, "", "not met", ""}});
    EXPECT_TRUE(rowTitled(rowsJson(needsRows(world.facts())), "T-1 waits for you"));

    // A stopped call: the reason of the rule, and never the command. Its pane is the pane of the task.
    const Json* ask = rowTitled(rows, "Nocti wants to run · T-1");
    ASSERT_TRUE(ask);
    EXPECT_EQ(plain((*ask)["lines"][0]), "Ask rule: a tag asks the owner first.");
    EXPECT_EQ((*ask)["footer"], "Also in the terminal and on Discord. The first answer counts.");
    // Only the row of a stopped call joins the permission card of its pane. A question is a card of its own.
    EXPECT_EQ((*ask)["merge"], "request");
    EXPECT_EQ((*ask)["pane_var"], (Json{{"name", "agent_x_task"}, {"value", "T-1"}}));
    EXPECT_EQ(rows.dump().find("git tag"), std::string::npos);

    // The task of a question has the row of the question, and no second row that says "waits for you".
    EXPECT_FALSE(rowTitled(rows, "T-1 waits for you"));

    // A held slot is one row, with Free slot while the same run holds it. A notice with no key of a run is
    // in the Notices tab only.
    const Json* slot = rowTitled(rows, "slot 1: nocti holds it for 20m");
    ASSERT_TRUE(slot);
    EXPECT_EQ((*slot)["lines"], (Json{"build slot 1 · Nocti"}));
    EXPECT_EQ(
        (*slot)["actions"],
        (Json{{{"title", "Free slot"}, {"argv", {"/pw/workspace/tools/run-slot", "--free", "1", "--pid", "4242"}}}}));
    EXPECT_FALSE(rowTitled(rows, "a slot notice with no key"));
    // Another run holds the slot now: no button.
    world.list.notice("slot", "slot 1: an old run", 0, "nocti", "slot:1:999:1");
    const Json* old = rowTitled(rowsJson(needsRows(world.facts())), "slot 1: an old run");
    ASSERT_TRUE(old);
    EXPECT_FALSE(old->contains("actions"));
}

TEST(Rows, ANoticeWithNoKeyLeavesTheNeedsYouTabAfterADay)
{
    // The tab has no notices: the Notices tab of the panel keeps them all, old or new.
    World world;
    {
        TaskList old(world.file("tasks.db"), [] {
            return Now - 2 * 86400;
        });
        old.notice("route", "an old notice with a key", 0, {}, "old-key");
        old.notice("route", "an old notice with no key");
    }
    world.list.notice("route", "a new notice with no key");
    const Json rows = rowsJson(needsRows(world.facts()));
    EXPECT_FALSE(rowTitled(rows, "an old notice with a key"));
    EXPECT_FALSE(rowTitled(rows, "a new notice with no key"));
    const std::string tab = panelJson(world.facts())["tabs"]["notices"].dump();
    EXPECT_NE(tab.find("an old notice with no key"), std::string::npos);
    EXPECT_NE(tab.find("a new notice with no key"), std::string::npos);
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
    world.list.setGoals(1, {"one", "two"});
    world.list.setVerdicts(1, "run-1", {{1, "", "met", ""}, {2, "", "not met", ""}});
    const Json all = taskListJson(world.list.list("all"), world.list.bots(), {}, {{1, {1, 2}}});
    ASSERT_EQ(all["tasks"].size(), 2U);
    EXPECT_EQ(all["tasks"][0]["id"], "T-1");
    EXPECT_EQ(all["tasks"][0]["title"],
              "T-1 working · Nocti · small · check the OBS rebuild of 3.6.2 · packaging#70 · 1/2");
    EXPECT_FALSE(all["tasks"][0].contains("tone"));
    EXPECT_EQ(all["tasks"][0]["prs"], (Json{"packaging#70"}));
    EXPECT_EQ(all["tasks"][0]["directory"], "/pw/.worktrees/obs-check/packaging");
    EXPECT_TRUE(all["tasks"][0]["active"]);
    EXPECT_FALSE(all["tasks"][1]["active"]);
    EXPECT_EQ(all["tasks"][1]["title"], "T-2 failed · no bot · a task that waits · canceled");
    EXPECT_EQ(all["tasks"][1]["tone"], "error");
    // A task with a question that waits is yellow, and an open one is gray.
    world.list.ask(1, "nocti", "which base?", {});
    world.list.add({"an open task", "", "", "", "", {}, "cli", "", false});
    const Json asks = taskListJson(world.list.list("all"), world.list.bots(), world.list.openQuestions());
    EXPECT_TRUE(asks["tasks"][0]["title"].get<std::string>().starts_with("T-1 asks · Nocti"));
    EXPECT_EQ(asks["tasks"][0]["tone"], "blocked");
    EXPECT_EQ(asks["tasks"][2]["tone"], "muted");
    // The router takes no task, and is named apart.
    EXPECT_EQ(all["bots"], (Json{"nocti", "phee"}));
    EXPECT_EQ(all["router"], "tavi");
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
    EXPECT_EQ(spawn["bots"][0]["name"], "Nocti");
    EXPECT_EQ(spawn["bots"][0]["agent"], "claude");
    EXPECT_TRUE(spawn["bots"][0]["locked"]);
    EXPECT_EQ(spawn["bots"][0]["title"], "Nocti · claude-1 · lock held · 5h 62% 4m ago · 7d 40% 2h 0m ago");
    EXPECT_EQ(spawn["bots"][0]["tone"], "muted");
    EXPECT_FALSE(spawn["bots"][1]["locked"]);
    EXPECT_TRUE(spawn["bots"][1]["title"].get<std::string>().starts_with("Phee · claude-2 · free · cooldown until"));
    EXPECT_NE(spawn["bots"][1]["title"].get<std::string>().find("cooldown until"), std::string::npos);
    EXPECT_EQ(spawn["bots"][1]["tone"], "error");
    EXPECT_EQ(spawn["tasks"],
              (Json{{{"id", "T-2"},
                     {"bot", ""},
                     {"spawn_state", ""},
                     {"title", "T-2 · a task that waits · no .claude setup"}}}));
    EXPECT_EQ(spawn["router"], "Tavi");
    EXPECT_EQ(spawn["usage_stop"], 95);
    EXPECT_EQ(spawn["root"], world.file("pw"));
    EXPECT_EQ(spawn["workspace"], world.file("pw/workspace"));
    EXPECT_EQ(spawn["change"], world.file("pw/workspace/tools/change"));
    ASSERT_EQ(spawn["worktrees"].size(), 3U);
    EXPECT_EQ(spawn["worktrees"][0],
              (Json{{"path", world.file("pw/.worktrees/fix-x/Afterglow")}, {"title", "fix-x/Afterglow"}}));
    EXPECT_EQ(spawn["worktrees"][2]["title"], "obs-check/workspace");
}

TEST(Rows, TheTasksSectionHasTheOpenTasks)
{
    World world;
    world.list.add({"plan the screen API", "", "", "", "", {}, "cli", "", false}); // T-3
    world.list.give(3, "phee");
    const FleetFacts facts = world.facts();
    const Json rows = rowsJson(openTaskRows(facts), openTasksHead(facts));
    ASSERT_EQ(rows["rows"].size(), 2U) << rows.dump(2);
    EXPECT_EQ(rows["subtitle"], "2 open · 0 done today");
    EXPECT_EQ(rows["rows"][0]["title"],
              (Json{{{"text", "T-2"}},
                    {{"text", " · "}, {"tone", "muted"}},
                    {{"text", "no .claude setup"}, {"tone", "error"}}}));
    EXPECT_EQ(rows["rows"][0]["state"], "idle");
    EXPECT_EQ(plain(rows["rows"][1]["title"]), "T-3 · waits for Phee");
}

TEST(Rows, ACutSpanEndsTheTitleAndATitleOfSpacesIsBlank)
{
    Row cut;
    cut.state = "idle";
    cut.title.spans = {Span{std::string(200, 'a'), ""}, Span{"tail", "muted"}};
    Row spaces;
    spaces.state = "idle";
    spaces.title.spans = {Span{"   ", ""}, Span{" ", "muted"}};
    const Json rows = rowsJson({cut, spaces})["rows"];
    ASSERT_EQ(rows[0]["title"].size(), 1U);
    EXPECT_TRUE(rows[0]["title"][0]["text"].get<std::string>().ends_with("…"));
    EXPECT_EQ(rows[1]["title"], "-");
    // A span that finds no room for "…" ends the title too: no later short span shows after the gap.
    Row tight;
    tight.state = "idle";
    tight.title.spans = {Span{std::string(RowLimits::Title - 2, 'a'), ""}, Span{"xyz", "muted"}, Span{"ab", "muted"}};
    const Json title = rowsJson({tight})["rows"][0]["title"];
    ASSERT_EQ(title.size(), 1U) << title.dump();
}

TEST(Rows, BotCardOmitsUnknownQuotaWindowsAndShowsMultipleActiveTasks)
{
    World world;
    // Give nocti a second active task so it holds T-1 and T-3 simultaneously.
    NewTask second;
    second.request = "implement proposal A mission control";
    second.directory = "/pw/workspace";
    second.source = "cli";
    const Task t3 = world.list.add(second);
    world.list.claim(t3.id, "nocti", "claude-1");
    // Only seven_day is known for phee (five_hour stays unknown).
    Usage partial;
    partial.sevenDay = UsageWindow{85, Now + 90000, Now - 120};
    writeUsage(usagePath(world.file("state/phee")), partial);

    const Json rows = rowsJson(botRows(world.facts()))["rows"];
    ASSERT_EQ(rows.size(), 2U);
    EXPECT_EQ(rows[0]["badge"], "2 tasks");
    EXPECT_NE(rows[0]["lines"].dump().find("T-1 "), std::string::npos);
    EXPECT_NE(rows[0]["lines"].dump().find("T-3 "), std::string::npos);
    // Phee shows only 7d (never "5h unknown").
    const std::string pheeDump = rows[1]["lines"].dump();
    EXPECT_EQ(pheeDump.find("unknown"), std::string::npos) << pheeDump;
    EXPECT_NE(pheeDump.find("7d "), std::string::npos) << pheeDump;
}

TEST(Rows, ACooldownSaysTheDayOfItsEnd)
{
    World world;
    const std::int64_t end = Now + 3 * 86400;
    world.list.setCooldown("phee", end, "a rate limit");
    const std::string until = "cooldown until " + dayClockText(end, Now);
    EXPECT_NE(until, "cooldown until " + clockText(end));
    const FleetFacts facts = world.facts();
    EXPECT_EQ(plain(rowsJson(botRows(facts))["rows"][1]["lines"][1]), until + " (a rate limit)");
    EXPECT_NE(spawnJson(facts)["bots"][1]["title"].get<std::string>().find(until), std::string::npos);
    EXPECT_NE(statusText(facts.status, Now).find(until + " (a rate limit)"), std::string::npos);
}

TEST(Rows, ACardShowsTheAgeOfTheOnlyWindow)
{
    World world;
    Usage usage;
    usage.sevenDay = UsageWindow{18, Now + 90000, Now - 120};
    writeUsage(usagePath(world.file("state/nocti")), usage);
    const Json card = rowsJson(botRows(world.facts()))["rows"][0];
    EXPECT_EQ(plain(card["lines"][3]), "7d 18% 2m ago") << card.dump(2);
}

TEST(Rows, ATaskInReviewWaitsAndIsNotDone)
{
    World world;
    TaskChange review;
    review.state = "review";
    world.list.update(1, "nocti", review);
    Json card = rowsJson(botRows(world.facts()))["rows"][0];
    EXPECT_EQ(card["state"], "idle") << card.dump(2);
    EXPECT_EQ(card["icon"], "◔");
    const Json board = panelJson(world.facts())["tabs"]["board"];
    EXPECT_EQ(board["rows"][0]["state"], "idle") << board.dump(2);
    EXPECT_EQ(board["rows"][0]["cells"][2], (Json{{{"text", "◔ review"}, {"tone", "violet"}}})) << board.dump(2);
    // With a second task at work, the bot works, and each task has its own mark.
    world.list.add({"a second task", "", "", "", "", {}, "cli", "", false});
    world.list.claim(3, "nocti", "claude-1");
    card = rowsJson(botRows(world.facts()))["rows"][0];
    EXPECT_EQ(card["state"], "working");
    EXPECT_FALSE(card.contains("icon"));
    EXPECT_EQ(card["lines"][0][0], (Json{{"text", "◔ "}, {"tone", "violet"}})) << card.dump(2);
    EXPECT_EQ(card["lines"][1][0], (Json{{"text", "● "}, {"tone", "working"}}));
}

TEST(Rows, DispatchReadyLeasesOpenTasksRespectingQuotaSlotsAndUmbrella)
{
    const TestDir dir("dispatch");
    dir.write("root/.claude/settings.json", "{}");
    dir.dir("root/.agents");
    dir.write("root/example-org/.nocti-umbrella.json",
              R"({"name":"example-org","work_policy":"git-repo","forge":"https://github.com/example-org"})");
    dir.dir("root/example-org/example-app/.git");

    TaskList list(dir.file("tasks.db"), [] {
        return Now;
    });
    list.registerBot({"aster", "agy-1", "agy", "worker,reviewer", "", dir.dir("state/aster"), 0, {}, 0, {}});
    list.registerBot({"nocti", "claude-1", "claude", "worker", "", dir.dir("state/nocti"), 0, {}, 0, {}});
    // Nocti is at 100% 7d quota -> must not be picked.
    Usage full;
    full.sevenDay = UsageWindow{100, Now + 3600, Now - 60};
    writeUsage(usagePath(dir.file("state/nocti")), full);

    NewTask t;
    t.request = "fix example-app shader hot-reload";
    t.directory = dir.file("root/example-org/example-app");
    t.source = "cli";
    const Task opened = list.add(t);

    StatusSources sources;
    sources.now = Now;
    sources.root = dir.file("root/phosphor-works");
    sources.run = [](const std::vector<std::string>& argv) -> std::optional<std::string> {
        if (argv[0].ends_with("/run-slot"))
            return R"({"slots":[{"slot":1,"state":"free"},{"slot":2,"state":"free"}],"waiters":[]})";
        return std::nullopt;
    };
    const FleetFacts facts = gatherFleet(list, sources);
    const Json first = dispatchReadyJson(list, facts);
    ASSERT_EQ(first["spawn"].size(), 1U) << first.dump(2);
    EXPECT_EQ(first["spawn"][0]["task"], opened.name());
    EXPECT_EQ(first["spawn"][0]["bot"], "aster");
    EXPECT_EQ(first["spawn"][0]["umbrella"], "example-org");
    EXPECT_EQ(list.get(opened.id)->spawnState, "spawning");

    // Second call while lease is fresh must NOT double-spawn!
    const Json second = dispatchReadyJson(list, gatherFleet(list, sources));
    EXPECT_TRUE(second["spawn"].empty()) << second.dump(2);

    // Full build slots block open tasks with blocked_slots.
    NewTask t2;
    t2.request = "another example-app task";
    t2.directory = dir.file("root/example-org/example-app");
    t2.source = "cli";
    const Task opened2 = list.add(t2);
    sources.run = [](const std::vector<std::string>& argv) -> std::optional<std::string> {
        if (argv[0].ends_with("/run-slot"))
            return R"({"slots":[{"slot":1,"state":"held","holder":"a"},{"slot":2,"state":"held","holder":"b"}],"waiters":[]})";
        return std::nullopt;
    };
    const Json busy = dispatchReadyJson(list, gatherFleet(list, sources));
    EXPECT_TRUE(busy["slots_busy"]);
    EXPECT_TRUE(busy["spawn"].empty());
    EXPECT_EQ(list.get(opened2.id)->spawnState, "blocked_slots");
    // Already-spawning task T-1 must NOT be clobbered to blocked_slots.
    EXPECT_EQ(list.get(opened.id)->spawnState, "spawning");
}

TEST(Rows, BotCardSecondTaskQuestionDoesNotCrashAndAggregatesNeedsOwner)
{
    World world;
    // Task 1 (T-1) is already claimed by nocti with no question. Add T-3 and ask a question on T-3 ONLY.
    NewTask second;
    second.request = "second task with question";
    second.directory = "/pw/workspace";
    second.source = "cli";
    const Task t3 = world.list.add(second);
    world.list.claim(t3.id, "nocti", "claude-1");
    world.list.ask(t3.id, "nocti", "Which preset?", {"dev", "release"});

    // Must not throw std::out_of_range from questionCounts.at(T-1).
    const Json rows = rowsJson(botRows(world.facts()))["rows"];
    ASSERT_EQ(rows.size(), 2U);
    EXPECT_EQ(rows[0]["state"], "blocked");
    EXPECT_NE(rows[0]["lines"].dump().find("1 question"), std::string::npos) << rows[0].dump(2);
}

TEST(Rows, DispatchReadyFailsOverAcrossAgentsAndIgnoresExitedWorkers)
{
    const TestDir dir("dispatch-failover");
    // Only .claude exists (no .agents), so agy candidate fails checkDirectory and claude candidate succeeds.
    dir.write("root/.claude/settings.json", "{}");
    dir.write("root/example-org/.nocti-umbrella.json", R"({"name":"example-org","work_policy":"git-repo"})");
    dir.dir("root/example-org/app/.git");

    TaskList list(dir.file("tasks.db"), [] {
        return Now;
    });
    list.setSetting("max-workers", "1");
    list.registerBot({"aster", "agy-1", "agy", "worker", "", dir.dir("state/aster"), 0, {}, 0, {}});
    list.registerBot({"nocti", "claude-1", "claude", "worker", "", dir.dir("state/nocti"), 0, {}, 0, {}});

    // An exited worker task with an old pane must not consume the max-workers slot.
    NewTask prev;
    prev.request = "previous exited task";
    prev.directory = dir.file("root/example-org/app");
    prev.source = "cli";
    const Task oldTask = list.add(prev);
    list.recordWorker(oldTask.id, 77, "", "running");
    list.recordWorker(oldTask.id, 0, "", "exited");
    EXPECT_EQ(list.get(oldTask.id)->workerPane, 0);

    NewTask next;
    next.request = "new task needs failover to claude";
    next.directory = dir.file("root/example-org/app");
    next.source = "cli";
    const Task t = list.add(next);

    StatusSources sources;
    sources.now = Now;
    const Json resp = dispatchReadyJson(list, gatherFleet(list, sources));
    ASSERT_EQ(resp["spawn"].size(), 1U) << resp.dump(2);
    EXPECT_EQ(resp["spawn"][0]["task"], t.name());
    EXPECT_EQ(resp["spawn"][0]["bot"], "nocti");
    EXPECT_EQ(resp["spawn"][0]["agent"], "claude");
}

TEST(Rows, DispatchReadyReconcilesDeadWorkersAndExpiresStaleLeases)
{
    const TestDir dir("dispatch-reconcile");
    dir.write("root/.claude/settings.json", "{}");
    dir.write("root/example-org/.nocti-umbrella.json", R"({"name":"example-org","work_policy":"git-repo"})");
    dir.dir("root/example-org/app/.git");

    std::int64_t clock = Now;
    TaskList list(dir.file("tasks.db"), [&clock] {
        return clock;
    });
    list.setSetting("max-workers", "2");
    list.registerBot({"nocti", "claude-1", "claude", "worker", "", dir.dir("state/nocti"), 0, {}, 0, {}});

    NewTask nt;
    nt.directory = dir.file("root/example-org/app");
    nt.source = "cli";

    // T-1: dead worker pane past grace window -> should be reaped.
    nt.request = "dead pane worker";
    const Task deadPane = list.add(nt);
    list.recordWorker(deadPane.id, 42, "", "running");

    // T-2: detached live mux session worker -> must stay intact.
    nt.request = "live detached session worker";
    const Task liveDetached = list.add(nt);
    list.recordWorker(liveDetached.id, 0, "worker-T-2", "running");

    // T-3: crashed spawning lease past TTL -> should expire and be re-dispatched.
    nt.request = "crashed lease task";
    const Task staleLease = list.add(nt);
    ASSERT_TRUE(list.leaseForDispatch(staleLease.id, "nocti", "example-org", nt.directory, 60, 4));

    clock += 65;

    // T-4: fresh worker recorded inside 30s grace window -> must NOT be reaped yet and occupies 1 slot.
    nt.request = "fresh grace worker";
    const Task inGrace = list.add(nt);
    list.recordWorker(inGrace.id, 88, "", "running");

    // T-5: queued task.
    nt.request = "queued task";
    const Task queued = list.add(nt);

    list.setSetting("max-workers", "3");

    StatusSources sources;
    sources.now = clock;
    sources.slots = false;
    sources.prWaits = false;
    sources.sessions = false;

    LiveInventory live;
    live.panesKnown = true;
    live.panes = {99}; // pane 42 and 88 are absent; 42 is past grace, 88 is inside grace
    live.sessionsKnown = true;
    live.sessions = {"worker-T-2"}; // detached worker-T-2 is alive

    const Json resp = dispatchReadyJson(list, gatherFleet(list, sources), {}, &live);
    EXPECT_EQ(resp["expired_leases"], 1) << resp.dump(2);
    ASSERT_EQ(resp["reconciled"].size(), 1U) << resp.dump(2);
    EXPECT_EQ(resp["reconciled"][0], deadPane.name());
    EXPECT_EQ(list.get(deadPane.id)->spawnState, "exited");
    EXPECT_EQ(list.get(liveDetached.id)->spawnState, "running");
    EXPECT_EQ(list.get(inGrace.id)->spawnState, "running");
    // max-workers=3, liveDetached + inGrace hold 2 slots -> exactly 1 more task (staleLease) dispatches!
    ASSERT_EQ(resp["spawn"].size(), 1U) << resp.dump(2);
    EXPECT_EQ(resp["spawn"][0]["task"], staleLease.name());
    EXPECT_EQ(resp["active_workers"], 3);
    EXPECT_EQ(list.get(queued.id)->spawnState, "");

    // Malformed facts.status["sessions"] array must NOT reap active detached workers.
    FleetFacts malformedFacts = gatherFleet(list, sources);
    malformedFacts.status["sessions"] = Json::array({"not-an-object"});
    const Json safeResp = dispatchReadyJson(list, malformedFacts);
    EXPECT_TRUE(safeResp["reconciled"].empty()) << safeResp.dump(2);
    EXPECT_EQ(list.get(liveDetached.id)->spawnState, "running");
}

TEST(Rows, PanelAndBotRowsExposeGroundTruthLivenessAndEnded)
{
    World world;
    // Write session.json for nocti (active, discord_next armed -> quiet when no working task, works with working task).
    SessionState noctiSess;
    noctiSess.bot = "nocti";
    noctiSess.active = true;
    noctiSess.nextArmed = true;
    noctiSess.updatedAt = Now - 15;
    ASSERT_TRUE(writeSessionState(sessionPath(world.file("state/nocti")), noctiSess));

    const Json lead = rowsJson(leadRows(world.facts()))["rows"];
    ASSERT_EQ(lead.size(), 1U);
    EXPECT_EQ(lead[0]["liveness"], "works");
    EXPECT_FALSE(lead[0]["ended"]);

    const Json panel = panelJson(world.facts());
    ASSERT_EQ(panel["bots"].size(), 2U) << panel.dump(2);
    // Nocti: locked + working task T-1 -> works, ended=false, session=true.
    EXPECT_EQ(panel["bots"][0]["bot"], "nocti");
    EXPECT_TRUE(panel["bots"][0]["session"]);
    EXPECT_EQ(panel["bots"][0]["liveness"], "works");
    EXPECT_FALSE(panel["bots"][0]["ended"]);
    EXPECT_TRUE(panel["bots"][0]["next_armed"]);
    EXPECT_EQ(panel["bots"][0]["owed"], 0);
    EXPECT_EQ(panel["bots"][0]["updated_at"], Now - 15);
    // Phee: unlocked -> gone, ended=true, session=false.
    EXPECT_EQ(panel["bots"][1]["bot"], "phee");
    EXPECT_FALSE(panel["bots"][1]["session"]);
    EXPECT_EQ(panel["bots"][1]["liveness"], "gone");
    EXPECT_TRUE(panel["bots"][1]["ended"]);

    // spawnJson exposes bot and spawn_state on open tasks.
    const Json spawned = spawnJson(world.facts());
    ASSERT_EQ(spawned["tasks"].size(), 1U);
    EXPECT_EQ(spawned["tasks"][0]["id"], "T-2");
    EXPECT_TRUE(spawned["tasks"][0].contains("bot"));
    EXPECT_TRUE(spawned["tasks"][0].contains("spawn_state"));

    const Json bots = rowsJson(botRows(world.facts()))["rows"];
    ASSERT_EQ(bots.size(), 2U);
    EXPECT_EQ(bots[0]["liveness"], "works");
    EXPECT_FALSE(bots[0]["ended"]);
    EXPECT_EQ(bots[1]["liveness"], "gone");
    EXPECT_TRUE(bots[1]["ended"]);

    // When nocti's session.json flips to active=false (shutting down), panel emits session=false and ended=true.
    noctiSess.active = false;
    noctiSess.nextArmed = false;
    ASSERT_TRUE(writeSessionState(sessionPath(world.file("state/nocti")), noctiSess));
    const Json panelEnded = panelJson(world.facts());
    EXPECT_FALSE(panelEnded["bots"][0]["session"]);
    EXPECT_EQ(panelEnded["bots"][0]["liveness"], "gone");
    EXPECT_TRUE(panelEnded["bots"][0]["ended"]);
    const Json rowsEnded = rowsJson(botRows(world.facts()))["rows"];
    EXPECT_EQ(rowsEnded[0]["liveness"], "gone");
    EXPECT_TRUE(rowsEnded[0]["ended"]);
    EXPECT_EQ(rowsEnded[0]["state"], "idle");

    // Fallback when status JSON lacks liveness/ended on an unlocked bot resolves to gone/ended=true.
    FleetFacts synthetic = world.facts();
    synthetic.status["bots"][2].erase("liveness");
    synthetic.status["bots"][2].erase("ended");
    synthetic.status["bots"][2]["session"] = false;
    const Json panelFallback = panelJson(synthetic);
    EXPECT_EQ(panelFallback["bots"][1]["liveness"], "gone");
    EXPECT_TRUE(panelFallback["bots"][1]["ended"]);
    EXPECT_FALSE(panelFallback["bots"][1]["session"]);
}

TEST(Rows, AttributesWorktreeSlotHoldersAndSurfacesSanitizedSystemsInPanel)
{
    World world;
    world.list.registerSystem(
        {"gpu-1", "gpu1.lan", "gpu-builder", "x86_64", "RTX 4090", 4, {"cuda", "nix"}, "online", "ready"});

    StatusSources sources = world.sources();
    sources.run = [](const std::vector<std::string>& argv) -> std::optional<std::string> {
        if (argv[0].ends_with("/run-slot"))
            return Json{{"slots",
                         {{{"slot", 1},
                           {"state", "held"},
                           {"pid", 4242},
                           {"holder", "nocti: harden-ipc-systems-244"},
                           {"command", {"cmake", "--build", "build"}},
                           {"cwd", "/pw/.worktrees/harden-ipc-systems-244/phosphor-bots"},
                           {"since", Now - 300},
                           {"exclusive", false},
                           {"idle_seconds", 0}}}},
                        {"waiters",
                         {{{"pid", 4300},
                           {"holder", "phee: task-7"},
                           {"command", {"ctest"}},
                           {"cwd", "/pw"},
                           {"since", Now - 90}}}}}
                .dump();
        return std::nullopt;
    };

    FleetFacts facts = gatherFleet(world.list, sources);
    // Inject a control character into synthetic status systems notes to confirm panelJson sanitizes it.
    facts.status["systems"][0]["notes"] = "ready\x1b[31m\nnow";

    const Json botList = rowsJson(botRows(facts))["rows"];
    ASSERT_EQ(botList.size(), 2U);
    bool noctiHasSlot = false;
    for (const auto& line : botList[0]["lines"])
        if (plain(line).find("holds slot 1") != std::string::npos)
            noctiHasSlot = true;
    EXPECT_TRUE(noctiHasSlot) << botList[0].dump(2);

    bool pheeWaitsSlot = false;
    for (const auto& line : botList[1]["lines"])
        if (plain(line).find("waits for a build slot") != std::string::npos)
            pheeWaitsSlot = true;
    EXPECT_TRUE(pheeWaitsSlot) << botList[1].dump(2);

    const Json panel = panelJson(facts);
    ASSERT_EQ(panel["slots"].size(), 1U);
    EXPECT_EQ(panel["slots"][0]["holder"], "nocti: harden-ipc-systems-244");
    EXPECT_EQ(panel["slots"][0]["bot"], "nocti");
    EXPECT_EQ(plain(panel["tabs"]["slots"]["rows"][0]["cells"][1]), "Nocti");
    ASSERT_EQ(panel["waiters"].size(), 1U);
    EXPECT_EQ(panel["waiters"][0]["holder"], "phee: task-7");
    EXPECT_EQ(panel["waiters"][0]["bot"], "phee");

    ASSERT_EQ(panel["systems"].size(), 1U);
    EXPECT_EQ(panel["systems"][0]["name"], "gpu-1");
    EXPECT_EQ(panel["systems"][0]["host"], "gpu1.lan");
    EXPECT_EQ(panel["systems"][0]["kind"], "gpu-builder");
    EXPECT_EQ(panel["systems"][0]["slots"], 4);
    EXPECT_EQ(panel["systems"][0]["tags"], (Json{"cuda", "nix"}));
    EXPECT_EQ(panel["systems"][0]["notes"].get<std::string>().find('\x1b'), std::string::npos);
    EXPECT_EQ(panel["systems"][0]["notes"].get<std::string>().find('\n'), std::string::npos);
}

TEST(Rows, PanelExposesSanitizedPacingAndDispatchHonorsSlowAndPause)
{
    const TestDir dir("dispatch-pacing");
    dir.write("root/.claude/settings.json", "{}");
    dir.write("root/example-org/.nocti-umbrella.json", R"({"name":"example-org","work_policy":"git-repo"})");
    dir.dir("root/example-org/app/.git");
    const std::string appDir = dir.file("root/example-org/app");

    TaskList list(dir.file("tasks.db"), [] {
        return Now;
    });
    list.setSetting("max-workers", "4");
    const std::string slowDir = dir.dir("state/nocti");
    const std::string pauseDir = dir.dir("state/phee");
    list.registerBot({"nocti", "claude-1", "claude", "worker", "", slowDir, 0, {}, 0, {}});
    list.registerBot({"phee", "claude-2", "claude", "worker", "", pauseDir, 0, {}, 0, {}});

    // nocti: 5h at 80% -> slow (max 1 spawn per pass).
    Usage slowUsage;
    slowUsage.fiveHour = UsageWindow{80.0, Now + 3600, Now - 60};
    ASSERT_TRUE(writeUsage(usagePath(slowDir), slowUsage));

    // phee: context at 90% -> pause (ineligible for dispatch).
    Usage pauseUsage;
    pauseUsage.context = UsageWindow{90.0, 0, Now - 30};
    ASSERT_TRUE(writeUsage(usagePath(pauseDir), pauseUsage));

    // Open two unassigned tasks and one task pinned to paused phee.
    const Task t1 = list.add({"first slow task", appDir, "", "", "", {}, "cli", "", false});
    const Task t2 = list.add({"second slow task", appDir, "", "", "", {}, "cli", "", false});
    const Task t3 = list.add({"pinned to paused phee", appDir, "phee", "", "", {}, "cli", "", false});

    StatusSources sources;
    sources.now = Now;
    sources.slots = false;
    sources.prWaits = false;
    sources.sessions = false;
    FleetFacts facts = gatherFleet(list, sources);

    // panelJson exposes sanitized pacing on each bot entry, enforcing level ceilings and 64-bit clamping.
    FleetFacts dirtyFacts = facts;
    dirtyFacts.status["bots"][0]["pacing"]["reason"] = "5h quota\x1b[31m\nat 80%";
    dirtyFacts.status["bots"][0]["pacing"]["max_subagents"] = 1000000000000LL; // 64-bit overflow -> clamped to 1
    dirtyFacts.status["bots"][1]["pacing"]["max_subagents"] = 3; // pause ceiling -> clamped to 0
    const Json panel = panelJson(dirtyFacts);
    ASSERT_EQ(panel["bots"].size(), 2U);
    EXPECT_EQ(panel["bots"][0]["pacing"]["level"], "slow");
    EXPECT_EQ(panel["bots"][0]["pacing"]["max_subagents"], 1);
    EXPECT_EQ(panel["bots"][0]["pacing"]["reason"].get<std::string>().find('\x1b'), std::string::npos);
    EXPECT_EQ(panel["bots"][0]["pacing"]["reason"].get<std::string>().find('\n'), std::string::npos);
    EXPECT_EQ(panel["bots"][1]["pacing"]["level"], "pause");
    EXPECT_EQ(panel["bots"][1]["pacing"]["max_subagents"], 0);

    // dispatchReadyJson: slow nocti takes at most 1 spawn in this pass; paused phee is ineligible (blocked_quota).
    const Json dispatched = dispatchReadyJson(list, facts);
    ASSERT_EQ(dispatched["spawn"].size(), 1U) << dispatched.dump(2);
    EXPECT_EQ(dispatched["spawn"][0]["task"], t1.name());
    EXPECT_EQ(dispatched["spawn"][0]["bot"], "nocti");
    EXPECT_EQ(dispatched["spawn"][0]["pacing"]["level"], "slow");
    EXPECT_EQ(dispatched["spawn"][0]["pacing"]["max_subagents"], 1);
    EXPECT_FALSE(dispatched["spawn"][0]["pacing"]["reason"].get<std::string>().empty());

    // t2 was skipped due to slow cap (not marked blocked_quota); t3 was marked blocked_quota because phee is paused.
    EXPECT_EQ(list.get(t2.id)->spawnState, "");
    EXPECT_EQ(list.get(t3.id)->spawnState, "blocked_quota");
    bool sawSlowSkip = false;
    for (const auto& skip : dispatched["skipped"])
        if (skip["task"] == t2.name() && skip["reason"] == "pacing slow cap reached")
            sawSlowSkip = true;
    EXPECT_TRUE(sawSlowSkip) << dispatched.dump(2);

    // Across consecutive passes, slow nocti already has 1 running/spawning worker and stays capped at 1.
    const Json secondPass = dispatchReadyJson(list, gatherFleet(list, sources));
    EXPECT_TRUE(secondPass["spawn"].empty()) << secondPass.dump(2);
    EXPECT_EQ(list.get(t2.id)->spawnState, "");
}

TEST(Rows, DispatchReadyFailsOverFromPausedPrefersNormalAndPreservesSlowSkippedTasks)
{
    const TestDir dir("dispatch-pacing-edge");
    // Only .claude setup exists (no .agents), so agy fails checkDirectory while claude passes.
    dir.write("root/.claude/settings.json", "{}");
    dir.write("root/example-org/.nocti-umbrella.json", R"({"name":"example-org","work_policy":"git-repo"})");
    dir.dir("root/example-org/app/.git");
    const std::string appDir = dir.file("root/example-org/app");

    TaskList list(dir.file("tasks.db"), [] {
        return Now;
    });
    list.setSetting("max-workers", "4");
    const std::string pausedDir = dir.dir("state/alpha");
    const std::string slowDir = dir.dir("state/beta");
    const std::string normalDir = dir.dir("state/gamma");
    const std::string agyDir = dir.dir("state/delta");
    list.registerBot({"alpha", "claude-1", "claude", "worker", "", pausedDir, 0, {}, 0, {}});
    list.registerBot({"beta", "claude-2", "claude", "worker", "", slowDir, 0, {}, 0, {}});
    list.registerBot({"gamma", "claude-3", "claude", "worker", "", normalDir, 0, {}, 0, {}});

    Usage pausedUsage;
    pausedUsage.fiveHour = UsageWindow{92.0, Now + 3600, Now - 60};
    ASSERT_TRUE(writeUsage(usagePath(pausedDir), pausedUsage));

    Usage slowUsage;
    slowUsage.fiveHour = UsageWindow{80.0, Now + 3600, Now - 60};
    ASSERT_TRUE(writeUsage(usagePath(slowDir), slowUsage));

    // Pause failover + healthy-bot tie-break: alpha is paused, beta is slow, gamma is normal -> gamma wins!
    const Task t1 = list.add({"prefer healthy normal bot", appDir, "", "", "", {}, "cli", "", false});
    StatusSources sources;
    sources.now = Now;
    sources.slots = false;
    sources.prWaits = false;
    sources.sessions = false;
    const Json first = dispatchReadyJson(list, gatherFleet(list, sources));
    ASSERT_EQ(first["spawn"].size(), 1U) << first.dump(2);
    EXPECT_EQ(first["spawn"][0]["task"], t1.name());
    EXPECT_EQ(first["spawn"][0]["bot"], "gamma");
    EXPECT_EQ(first["spawn"][0]["pacing"]["level"], "normal");

    // Now test: slow claude bot already has a running worker (skipped by slow cap), while an agy bot fails
    // checkDirectory -> task must be skipped ("pacing slow cap reached"), NOT permanently marked "failed".
    TaskList list2(dir.file("tasks2.db"), [] {
        return Now;
    });
    list2.setSetting("max-workers", "4");
    list2.registerBot({"beta", "claude-2", "claude", "worker", "", slowDir, 0, {}, 0, {}});
    list2.registerBot({"delta", "agy-1", "agy", "worker", "", agyDir, 0, {}, 0, {}});
    const Task active = list2.add({"existing slow worker", appDir, "beta", "", "", {}, "cli", "", false});
    list2.recordWorker(active.id, 11, "", "running");
    const Task queued = list2.add({"must not fail permanently", appDir, "", "", "", {}, "cli", "", false});

    const Json second = dispatchReadyJson(list2, gatherFleet(list2, sources));
    EXPECT_TRUE(second["spawn"].empty()) << second.dump(2);
    EXPECT_EQ(list2.get(queued.id)->spawnState, "");
    ASSERT_EQ(second["skipped"].size(), 1U) << second.dump(2);
    EXPECT_EQ(second["skipped"][0]["reason"], "pacing slow cap reached");
}
