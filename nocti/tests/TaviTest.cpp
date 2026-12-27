// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Tavi.h"

#include "JsonFile.h"
#include "TestDir.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <format>
#include <functional>
#include <set>

using namespace Nocti;
using Bots::HttpRequest;
using Bots::HttpResponse;
using Bots::Snowflake;

namespace {

constexpr Snowflake Me = 900;
constexpr Snowflake Owner = 100;
constexpr Snowflake Someone = 300;
constexpr Snowflake Guild = 1;
constexpr Snowflake Dev = 50; ///< a channel that the router watches
constexpr Snowflake Thread = 55; ///< a thread of Dev
constexpr Snowflake Agents = 60; ///< the agent channel
constexpr Snowflake Other = 70; ///< a channel that it does not watch
constexpr Snowflake NoctiUser = 501;
constexpr Snowflake PheeUser = 502;
constexpr Snowflake AsterUser = 503;
constexpr Snowflake PheeRole = 810;

struct World
{
    TestDir dir{"tavi"};
    std::shared_ptr<TaskList> tasks;
    std::vector<std::pair<Snowflake, Json>> posted; ///< channel, body
    std::vector<Json> interactionAnswers;
    std::vector<std::vector<std::string>> commands;
    std::set<std::string> sessions; ///< the bots whose lock is held
    std::map<Snowflake, Json> history; ///< what GET /channels/N/messages?after= answers
    std::set<Snowflake> failingHistory; ///< the channels whose messages cannot be read
    bool endlessHistory = false; ///< each page of a channel is full of messages of another person
    std::vector<std::string> gets;
    std::string label = "small";
    bool modelAnswers = true;
    bool changeWorks = true;
    bool postsWork = true;
    std::function<HttpResponse(const HttpRequest&)> bridgeHandler;
    int modelCalls = 0;
    std::string modelParent;
    std::int64_t clock = 1'800'000'000; ///< after every message id of the tests, which are of 2015
    Snowflake nextId = 10'000;
    Config config;
    std::unique_ptr<Tavi> tavi;

    explicit World(const std::function<void(Config&)>& tune = {})
    {
        for (const char* repo : {"workspace", "Afterglow", "PlasmaZones"})
            dir.dir(std::string("root/") + repo + "/.git");
        tasks = std::make_shared<TaskList>(dir.file("tasks.db"), [this] {
            return clock;
        });
        config.bot = "tavi";
        config.name = "Tavi";
        config.command = "tavi";
        config.token = "t";
        config.owner = Owner;
        config.channels = {Dev};
        config.agentChannels = {Agents};
        config.firstAgentChannel = Agents;
        config.routeBots = {{"nocti", NoctiUser, "claude"}, {"phee", PheeUser, "claude"}, {"aster", AsterUser, "agy"}};
        config.stateDir = dir.dir("state/tavi");
        if (tune)
            tune(config);
        for (const auto& worker : config.routeBots) {
            tasks->registerBot({worker.bot,
                                worker.bot + "-account",
                                worker.agent,
                                {},
                                {},
                                dir.dir("state/" + worker.bot),
                                0,
                                {},
                                0,
                                {}});
            sessions.insert(worker.bot);
        }
        make();
    }

    void make()
    {
        tavi.reset();
        Tavi::Sources sources;
        sources.discord = [this](const HttpRequest& request) {
            return discord(request);
        };
        sources.model = [this](const std::string& parent, const std::string&) -> std::optional<RouteAnswer> {
            ++modelCalls;
            modelParent = parent;
            if (!modelAnswers)
                return std::nullopt;
            RouteAnswer answer;
            answer.label = label;
            answer.probability = 0.9;
            return answer;
        };
        sources.tasks = tasks;
        sources.run = [this](const std::vector<std::string>& argv) -> std::optional<std::string> {
            // The slot watcher asks run-slot at a tick. Here it gets no answer, and its test has its own runner.
            if (argv.at(0).ends_with("/run-slot"))
                return std::nullopt;
            commands.push_back(argv);
            if (!changeWorks || argv.size() != 4)
                return std::nullopt;
            dir.dir("root/.worktrees/" + argv[2] + "/" + argv[3]);
            return std::string();
        };
        sources.locked = [this](const std::string& path) {
            for (const auto& bot : sessions)
                if (path == dir.file("state/" + bot + "/" + bot + ".lock"))
                    return true;
            return false;
        };
        sources.now = [this] {
            return clock;
        };
        sources.root = dir.file("root");
        tavi = std::make_unique<Tavi>(config, std::move(sources));
        // As Discord sends them: READY names the servers, and each server comes after it.
        tavi->handle({"READY",
                      {{"user", {{"id", std::to_string(Me)}}},
                       {"application", {{"id", std::to_string(Me)}}},
                       {"guilds", Json::array({{{"id", std::to_string(Guild)}, {"unavailable", true}}})}}});
        tavi->handle(
            {"GUILD_CREATE",
             {{"id", std::to_string(Guild)},
              {"channels",
               Json::array({{{"id", std::to_string(Dev)}, {"type", 0}},
                            {{"id", std::to_string(Agents)}, {"type", 0}},
                            {{"id", std::to_string(Other)}, {"type", 0}}})},
              {"threads",
               Json::array({{{"id", std::to_string(Thread)}, {"type", 11}, {"parent_id", std::to_string(Dev)}}})},
              {"roles",
               Json::array({{{"id", std::to_string(PheeRole)}, {"tags", {{"bot_id", std::to_string(PheeUser)}}}}})}}});
    }

    HttpResponse discord(const HttpRequest& request)
    {
        if (bridgeHandler && request.url.find("/bridged/") != std::string::npos)
            return bridgeHandler(request);
        const std::string path = request.url.substr(request.url.find("/api/v10") + 8);
        const Json body = request.body.empty() ? Json() : Json::parse(request.body);
        if (request.method == "POST" && path.starts_with("/channels/") && path.ends_with("/messages")) {
            const auto channel = Bots::parseSnowflake(path.substr(10, path.size() - 19));
            if (!channel)
                return {404, {}, "{}", {}};
            if (!postsWork)
                return {403, {}, "{}", {}};
            posted.emplace_back(*channel, body);
            return {200, {}, Json{{"id", std::to_string(nextId++)}}.dump(), {}};
        }
        if (request.method == "POST" && path.starts_with("/interactions/")) {
            interactionAnswers.push_back(body);
            return {204, {}, "", {}};
        }
        if (request.method == "GET" && path.find("/messages?after=") != std::string::npos) {
            gets.push_back(path);
            const auto channel = Bots::parseSnowflake(path.substr(10, path.find('/', 10) - 10));
            if (!channel || failingHistory.contains(*channel))
                return {403, {}, "{}", {}};
            if (endlessHistory) {
                const Snowflake after =
                    Bots::parseSnowflake(path.substr(path.find("after=") + 6, path.find('&') - path.find("after=") - 6))
                        .value_or(0);
                Json page = Json::array();
                for (Snowflake i = 1; i <= 100; ++i)
                    page.push_back({{"id", std::to_string(after + i)},
                                    {"author", {{"id", std::to_string(Someone)}}},
                                    {"content", "x"}});
                return {200, {}, page.dump(), {}};
            }
            return {200, {}, (history.contains(*channel) ? history[*channel] : Json::array()).dump(), {}};
        }
        if (request.method == "PUT")
            return {200, {}, "[]", {}};
        return {404, {}, "{}", {}};
    }

    Json message(const std::string& text, Snowflake channel = Dev, Snowflake author = Owner)
    {
        return {{"id", std::to_string(nextId++)},
                {"channel_id", std::to_string(channel)},
                {"guild_id", std::to_string(Guild)},
                {"author", {{"id", std::to_string(author)}}},
                {"content", text},
                {"mentions", Json::array()},
                {"mention_roles", Json::array()}};
    }
    Snowflake say(const std::string& text, Snowflake channel = Dev, Snowflake author = Owner)
    {
        const Json data = message(text, channel, author);
        tavi->handle({"MESSAGE_CREATE", data});
        return Bots::idOf(data, "id");
    }
    void react(Snowflake messageId, const std::string& emoji, Snowflake user = Owner)
    {
        tavi->handle({"MESSAGE_REACTION_ADD",
                      {{"user_id", std::to_string(user)},
                       {"message_id", std::to_string(messageId)},
                       {"channel_id", std::to_string(Thread)},
                       {"emoji", {{"name", emoji}}}}});
    }
    void usage(const std::string& bot, std::optional<double> fiveHour, std::optional<double> sevenDay)
    {
        Usage readings;
        if (fiveHour)
            readings.fiveHour = UsageWindow{*fiveHour, 0, clock};
        if (sevenDay)
            readings.sevenDay = UsageWindow{*sevenDay, 0, clock};
        ASSERT_TRUE(writeUsage(usagePath(dir.file("state/" + bot)), readings));
    }
    std::vector<Task> all()
    {
        return tasks->list("all");
    }
    std::string content(std::size_t index) const
    {
        return posted.at(index).second.value("content", "");
    }
};

} // namespace

TEST(Tavi, ARequestBecomesATaskAndAHandOff)
{
    World world;
    const Snowflake id = world.say("is the nightly green?");
    const auto tasks = world.all();
    ASSERT_EQ(tasks.size(), 1U);
    EXPECT_EQ(tasks[0].request, "is the nightly green?");
    EXPECT_EQ(tasks[0].state, "open");
    EXPECT_EQ(tasks[0].bot, "nocti");
    EXPECT_EQ(tasks[0].size, "small");
    EXPECT_EQ(tasks[0].routeStep, "model");
    EXPECT_DOUBLE_EQ(*tasks[0].routeProbability, 0.9);
    EXPECT_EQ(tasks[0].source, "tavi");
    EXPECT_EQ(tasks[0].origin, std::format("{}/{}", Dev, id));
    // No repository is named: the work is in the workspace checkout.
    EXPECT_EQ(tasks[0].directory, world.dir.file("root/workspace"));
    EXPECT_TRUE(world.commands.empty());
    ASSERT_EQ(world.posted.size(), 1U);
    EXPECT_EQ(world.posted[0].first, Agents);
    EXPECT_EQ(world.content(0),
              std::format("<@{}> T-1 (small): is the nightly green?\nDirectory: {}\nFrom "
                          "https://discord.com/channels/1/50/{}. Claim it with task_claim.",
                          NoctiUser, world.dir.file("root/workspace"), id));
    // Only the bot gets a ping.
    EXPECT_EQ(world.posted[0].second["allowed_mentions"]["users"], Json::array({std::to_string(NoctiUser)}));
    EXPECT_EQ(world.posted[0].second["allowed_mentions"]["parse"], Json::array());
}

TEST(Tavi, ABigTaskGoesToTheAntigravityBot)
{
    World world;
    world.say("big: plan the new tab bar");
    const auto tasks = world.all();
    ASSERT_EQ(tasks.size(), 1U);
    EXPECT_EQ(tasks[0].bot, "aster");
    EXPECT_EQ(tasks[0].routeStep, "word");
    EXPECT_EQ(tasks[0].request, "plan the new tab bar");
    EXPECT_EQ(world.modelCalls, 0);
    EXPECT_TRUE(world.content(0).starts_with(std::format("<@{}> T-1 (big)", AsterUser)));
}

TEST(Tavi, WorkInOneRepositoryGetsTheWorktreeOfANewChangeSet)
{
    World world;
    world.say("fix the tab title in Afterglow");
    const auto tasks = world.all();
    ASSERT_EQ(tasks.size(), 1U);
    ASSERT_EQ(world.commands.size(), 1U);
    EXPECT_EQ(
        world.commands[0],
        (std::vector<std::string>{world.dir.file("root/workspace/tools/change"), "start", "task-1", "Afterglow"}));
    EXPECT_EQ(tasks[0].directory, world.dir.file("root/.worktrees/task-1/Afterglow"));
    EXPECT_EQ(tasks[0].bot, "nocti");
}

TEST(Tavi, ATaskWithNoWorktreeStaysOpenWithOneLine)
{
    World world;
    world.changeWorks = false;
    world.say("fix the tab title in Afterglow");
    auto tasks = world.all();
    ASSERT_EQ(tasks.size(), 1U);
    EXPECT_TRUE(tasks[0].bot.empty());
    EXPECT_EQ(tasks[0].reason, "workspace/tools/change start task-1 Afterglow made no worktree");
    ASSERT_EQ(world.posted.size(), 1U);
    EXPECT_EQ(world.content(0),
              "T-1 (small) stays open: workspace/tools/change start task-1 Afterglow made no worktree.");
    // The next ticks say nothing new, and the command does not run again for 10 minutes.
    world.tavi->tick();
    world.tavi->tick();
    EXPECT_EQ(world.posted.size(), 1U);
    EXPECT_EQ(world.commands.size(), 1U);
    world.changeWorks = true;
    world.tavi->tick();
    EXPECT_EQ(world.commands.size(), 1U);
    world.clock += 600;
    world.tavi->tick();
    EXPECT_EQ(world.commands.size(), 2U);
    tasks = world.all();
    EXPECT_EQ(tasks[0].bot, "nocti");
    EXPECT_TRUE(tasks[0].reason.empty());
    EXPECT_EQ(world.posted.size(), 2U);
}

TEST(Tavi, AReplyToABotAndAMentionOfABotAreNotRouted)
{
    World world;
    Json reply = world.message("yes, merge it");
    reply["referenced_message"] = {{"id", "7"}, {"author", {{"id", std::to_string(NoctiUser)}}}, {"content", "Merge?"}};
    world.tavi->handle({"MESSAGE_CREATE", reply});
    Json mention = world.message(std::format("<@{}> check the build", PheeUser));
    mention["mentions"] = Json::array({{{"id", std::to_string(PheeUser)}}});
    world.tavi->handle({"MESSAGE_CREATE", mention});
    Json role = world.message(std::format("<@&{}> check the build", PheeRole));
    role["mention_roles"] = Json::array({std::to_string(PheeRole)});
    world.tavi->handle({"MESSAGE_CREATE", role});
    EXPECT_TRUE(world.all().empty());
    EXPECT_TRUE(world.posted.empty());
    EXPECT_EQ(world.modelCalls, 0);
}

TEST(Tavi, TheModelGetsTheRepliedMessageOfABotOnly)
{
    World world;
    world.label = "followup";
    // A bot that gets no tasks, such as a bot of the project: the model reads its message as the context.
    Json reply = world.message("fine by me");
    reply["referenced_message"] = {{"id", "7"},
                                   {"author", {{"id", std::to_string(Someone)}, {"bot", true}}},
                                   {"content", "PR 12 is open."}};
    world.tavi->handle({"MESSAGE_CREATE", reply});
    EXPECT_EQ(world.modelCalls, 1);
    EXPECT_EQ(world.modelParent, "PR 12 is open.");
    // The text of a person is no part of the prompt: only the owner and the bots have a word in the route.
    reply = world.message("fine by me");
    reply["referenced_message"] = {{"id", "8"}, {"author", {{"id", std::to_string(Someone)}}}, {"content", "Lunch?"}};
    world.tavi->handle({"MESSAGE_CREATE", reply});
    EXPECT_EQ(world.modelCalls, 2);
    EXPECT_EQ(world.modelParent, "");
    EXPECT_TRUE(world.all().empty());
    EXPECT_TRUE(world.posted.empty());
}

TEST(Tavi, OnlyTheOwnerInAWatchedChannelIsRead)
{
    World world;
    world.say("fix the build", Dev, Someone);
    world.say("fix the build", Other);
    world.say("fix the build", Agents);
    Json dm = world.message("fix the build");
    dm.erase("guild_id");
    world.tavi->handle({"MESSAGE_CREATE", dm});
    Json hook = world.message("fix the build");
    hook["webhook_id"] = "5";
    world.tavi->handle({"MESSAGE_CREATE", hook});
    EXPECT_TRUE(world.all().empty());
    EXPECT_EQ(world.modelCalls, 0);
    // With no list of channels, every channel of a server but the agent channel.
    World open([](Config& config) {
        config.channels.clear();
    });
    open.say("fix the build", Other);
    open.say("fix the build", Agents);
    EXPECT_EQ(open.all().size(), 1U);
}

TEST(Tavi, AMentionOfTheRouterIsARequestWithoutTheMention)
{
    World world;
    world.say(std::format("<@{}> is the nightly green?", Me));
    ASSERT_EQ(world.all().size(), 1U);
    EXPECT_EQ(world.all()[0].request, "is the nightly green?");
}

TEST(Tavi, TheBotWithTheLowerSevenDayUsageGetsTheTask)
{
    World world;
    world.usage("nocti", 10, 70);
    world.usage("phee", std::nullopt, 30); // one window is missing
    world.say("is the nightly green?");
    EXPECT_EQ(world.all()[0].bot, "phee");
    // Phee has a task now: the next one goes to Nocti.
    world.say("check the release notes");
    EXPECT_EQ(world.all()[1].bot, "nocti");
}

TEST(Tavi, ABotWithNoSessionOrInACooldownGetsNoTask)
{
    World world;
    world.sessions.erase("nocti");
    world.say("is the nightly green?");
    EXPECT_EQ(world.all()[0].bot, "phee");
    EXPECT_TRUE(world.tasks->claim(1, "phee", "claude-2"));
    world.tasks->setCooldown("nocti", world.clock + 600, "rate limit");
    world.sessions.insert("nocti");
    world.say("check the release notes");
    auto tasks = world.all();
    EXPECT_TRUE(tasks[1].bot.empty());
    EXPECT_EQ(tasks[1].reason, "no Claude bot is free: nocti cools down, phee has a task");
    // After the cooldown, a tick gives the task away.
    world.clock += 601;
    world.tavi->tick();
    EXPECT_EQ(world.all()[1].bot, "nocti");
}

TEST(Tavi, AtTheUsageStopTheTaskStaysOpenAndDoesNotGoToTheBigBot)
{
    World world;
    world.usage("nocti", 96, 40);
    world.usage("phee", 20, 95);
    world.say("is the nightly green?");
    auto tasks = world.all();
    ASSERT_EQ(tasks.size(), 1U);
    EXPECT_TRUE(tasks[0].bot.empty());
    EXPECT_EQ(tasks[0].state, "open");
    EXPECT_EQ(tasks[0].reason, "every Claude bot is at the usage stop (95%)");
    ASSERT_EQ(world.posted.size(), 1U);
    EXPECT_EQ(world.content(0), "T-1 (small) stays open: every Claude bot is at the usage stop (95%).");
    const auto notices = world.tasks->notices();
    ASSERT_EQ(notices.size(), 1U);
    EXPECT_EQ(notices[0].kind, "usage");
    EXPECT_EQ(notices[0].task, 1);
    // The owner moves the stop: the next tick hands the task off.
    world.tasks->setSetting("usage-stop", "97");
    world.tavi->tick();
    EXPECT_EQ(world.all()[0].bot, "nocti");
    EXPECT_EQ(world.posted.size(), 2U);
    EXPECT_TRUE(world.content(1).starts_with(std::format("<@{}> T-1 (small)", NoctiUser)));
}

TEST(Tavi, AnOldReadingDoesNotBlock)
{
    World world;
    world.usage("nocti", 99, 99);
    world.usage("phee", 99, 99);
    world.clock += SevenDayMaxAge + 1;
    world.say("is the nightly green?");
    EXPECT_EQ(world.all()[0].bot, "nocti");
}

TEST(Tavi, InsideAThreadTheOwnerConfirmsASuggestion)
{
    World world;
    world.label = "big";
    const Snowflake said = world.say("we also need a search in the settings", Thread);
    EXPECT_TRUE(world.all().empty());
    ASSERT_EQ(world.posted.size(), 1U);
    EXPECT_EQ(world.posted[0].first, Thread);
    EXPECT_EQ(world.content(0),
              std::format("This looks like a new big task. <@{}>, react with ✅ to open it, or "
                          "with ❌ to drop it.",
                          Owner));
    EXPECT_EQ(world.posted[0].second["message_reference"]["message_id"], std::to_string(said));
    EXPECT_EQ(world.posted[0].second["allowed_mentions"]["users"], Json::array({std::to_string(Owner)}));
    const Snowflake suggestion = world.nextId - 1;
    // Another person's check mark, and another emoji of the owner, open nothing.
    world.react(suggestion, "✅", Someone);
    world.react(suggestion, "\U0001F440");
    EXPECT_TRUE(world.all().empty());
    world.react(suggestion, "✅");
    auto tasks = world.all();
    ASSERT_EQ(tasks.size(), 1U);
    EXPECT_EQ(tasks[0].request, "we also need a search in the settings");
    EXPECT_EQ(tasks[0].size, "big");
    EXPECT_EQ(tasks[0].routeStep, "model");
    EXPECT_EQ(tasks[0].bot, "aster");
    EXPECT_EQ(tasks[0].origin, std::format("{}/{}", Thread, said));
    // A second check mark opens no second task.
    world.react(suggestion, "✅");
    EXPECT_EQ(world.all().size(), 1U);
}

TEST(Tavi, ACrossDropsASuggestionAndAFollowupGetsNone)
{
    World world;
    world.say("fix the typo in the docs", Thread);
    const Snowflake suggestion = world.nextId - 1;
    world.react(suggestion, "❌");
    world.react(suggestion, "✅");
    EXPECT_TRUE(world.all().empty());
    world.label = "followup";
    world.say("looks right to me", Thread);
    EXPECT_EQ(world.posted.size(), 1U);
}

TEST(Tavi, ASuggestionOutlivesARestart)
{
    World world;
    world.say("fix the typo in the docs", Thread);
    const Snowflake suggestion = world.nextId - 1;
    world.make();
    world.react(suggestion, "✅");
    EXPECT_EQ(world.all().size(), 1U);
}

TEST(Tavi, NoAnswerOfTheModelLeavesAnOpenTaskAndANotice)
{
    World world;
    world.modelAnswers = false;
    world.say("is the nightly green?");
    const auto tasks = world.all();
    ASSERT_EQ(tasks.size(), 1U);
    EXPECT_TRUE(tasks[0].bot.empty());
    EXPECT_TRUE(tasks[0].size.empty());
    EXPECT_EQ(tasks[0].reason, "the model gave no answer");
    ASSERT_EQ(world.posted.size(), 1U);
    EXPECT_EQ(world.content(0),
              "T-1 stays open: the model gave no answer. Route it with `nocti tasks route T-1 big` "
              "or `small`.");
    EXPECT_EQ(world.tasks->notices().size(), 1U);
    // A tick does not guess. After the owner routes it, the next tick hands it off.
    world.tavi->tick();
    EXPECT_TRUE(world.all()[0].bot.empty());
    world.tasks->route(1, "small");
    world.tavi->tick();
    EXPECT_EQ(world.all()[0].bot, "nocti");
    EXPECT_EQ(world.all()[0].routeStep, "owner");
}

TEST(Tavi, TheModelDownGetsOneLineUntilItAnswersAgain)
{
    World world;
    world.modelAnswers = false;
    world.say("is the nightly green?");
    world.say("check the release notes");
    // Two tasks stay open, and the agent channel hears of the model one time.
    EXPECT_EQ(world.all().size(), 2U);
    EXPECT_EQ(world.posted.size(), 1U);
    EXPECT_EQ(world.tasks->notices().size(), 1U);
    // Inside a thread, a message with no answer opens nothing.
    world.say("we also need a search in the settings", Thread);
    EXPECT_EQ(world.all().size(), 2U);
    EXPECT_EQ(world.posted.size(), 1U);
    // The model answers, then it is down for a message of a thread only: that notice closes too.
    world.modelAnswers = true;
    world.label = "followup";
    world.say("fine", Thread);
    EXPECT_TRUE(world.tasks->notices().empty());
    world.modelAnswers = false;
    world.say("one more thing for the search", Thread);
    EXPECT_EQ(world.tasks->notices().size(), 1U);
    world.modelAnswers = true;
    world.say("fine", Thread);
    EXPECT_TRUE(world.tasks->notices().empty());
    world.modelAnswers = false;
    world.say("look at the nightly");
    EXPECT_EQ(world.all().size(), 3U);
    EXPECT_EQ(world.posted.size(), 2U);
    // The model answers again. The next time that it does not, the channel hears of it again.
    // A start in between: the notice closes also when this process did not see the model go down.
    world.make();
    world.modelAnswers = true;
    world.label = "followup";
    world.say("fine");
    EXPECT_TRUE(world.tasks->notices().empty());
    world.modelAnswers = false;
    world.say("look at the failed check");
    EXPECT_EQ(world.all().size(), 4U);
    ASSERT_EQ(world.posted.size(), 3U);
    EXPECT_TRUE(world.content(2).starts_with("T-4 stays open: the model gave no answer."));
    EXPECT_EQ(world.tasks->notices().size(), 1U);
}

TEST(Tavi, AHandOffThatDidNotPostIsTakenBack)
{
    World world;
    world.postsWork = false;
    world.say("is the nightly green?");
    auto tasks = world.all();
    ASSERT_EQ(tasks.size(), 1U);
    // The bot heard nothing, so the task is not for it.
    EXPECT_TRUE(tasks[0].bot.empty());
    EXPECT_EQ(tasks[0].state, "open");
    EXPECT_EQ(tasks[0].reason, "the hand-off line did not post");
    ASSERT_EQ(world.tasks->notices().size(), 1U);
    EXPECT_EQ(world.tasks->notices()[0].text, "T-1 stays open: the hand-off line did not post");
    // The next try is 2 minutes later, not at each tick.
    const auto events = world.tasks->events(1).size();
    world.tavi->tick();
    EXPECT_EQ(world.tasks->events(1).size(), events);
    world.postsWork = true;
    world.clock += 120;
    world.tavi->tick();
    tasks = world.all();
    EXPECT_EQ(tasks[0].bot, "nocti");
    EXPECT_TRUE(tasks[0].reason.empty());
    ASSERT_EQ(world.posted.size(), 1U);
    EXPECT_TRUE(world.tasks->notices().empty());
    // Discord keeps a post that is sent two times as one message.
    EXPECT_EQ(world.posted[0].second["nonce"], std::format("1-{}", world.clock));
    EXPECT_EQ(world.posted[0].second["enforce_nonce"], true);
    // A tick gives no task a second hand-off.
    world.tavi->tick();
    EXPECT_EQ(world.posted.size(), 1U);
}

TEST(Tavi, ATaskThatItsBotDidNotClaimIsHandedOffAgain)
{
    World world;
    world.say("is the nightly green?");
    world.say("check the release notes");
    ASSERT_EQ(world.posted.size(), 2U);
    // Phee claims its task. Nocti's session ended before it heard the hand-off.
    EXPECT_TRUE(world.tasks->claim(2, "phee", "claude-2"));
    world.sessions.erase("nocti");
    world.clock += 599;
    world.tavi->tick();
    EXPECT_EQ(world.all()[0].bot, "nocti");
    world.clock += 1;
    world.tavi->tick();
    // The task has no bot again, and it waits: Phee has a task, and Nocti has no session.
    auto tasks = world.all();
    EXPECT_TRUE(tasks[0].bot.empty());
    EXPECT_EQ(tasks[0].reason, "no Claude bot is free: nocti has no session, phee has a task");
    EXPECT_EQ(tasks[1].bot, "phee");
    EXPECT_EQ(tasks[1].state, "claimed");
    world.sessions.insert("nocti");
    world.tavi->tick();
    EXPECT_EQ(world.all()[0].bot, "nocti");
    EXPECT_TRUE(world.content(world.posted.size() - 1).starts_with(std::format("<@{}> T-1 (small)", NoctiUser)));
    // A task whose claim the directory check refused has its reason: the bot heard the hand-off, and it stays.
    world.tasks->setReason(1, "not a worktree of a change set");
    const auto posts = world.posted.size();
    const auto events = world.tasks->events(1).size();
    world.clock += 3600;
    world.tavi->tick();
    EXPECT_EQ(world.all()[0].bot, "nocti");
    EXPECT_EQ(world.all()[0].reason, "not a worktree of a change set");
    EXPECT_EQ(world.posted.size(), posts);
    EXPECT_EQ(world.tasks->events(1).size(), events);
    // A task that the owner gave to a bot is not the router's: it stays for that bot.
    NewTask given;
    given.request = "a task of the owner";
    given.source = "cli";
    world.tasks->add(given);
    world.tasks->give(3, "aster");
    world.tasks->claim(1, "nocti", "claude-1");
    world.clock += 3600;
    world.tavi->tick();
    EXPECT_EQ(world.all()[2].bot, "aster");
}

TEST(Tavi, OneMessageThatComesTwoTimesIsOneTask)
{
    World world;
    Json data = world.message("is the nightly green?");
    world.tavi->handle({"MESSAGE_CREATE", data});
    world.tavi->handle({"MESSAGE_CREATE", data});
    EXPECT_EQ(world.all().size(), 1U);
    EXPECT_EQ(world.posted.size(), 1U);
}

TEST(Tavi, AMessageWhoseRouteFailedIsListedAtTheNextStart)
{
    World world;
    world.label = "followup";
    world.say("thanks");
    // The task list refuses the task: the router keeps the message for its next list of the messages that it
    // did not route.
    world.label = "wrong size";
    const Snowflake failed = world.say("check the release notes");
    EXPECT_TRUE(world.all().empty());
    // A later message that routes does not hide it.
    world.label = "followup";
    world.say("fine");
    // The list does not post at the first start: the message stays for the next one.
    world.postsWork = false;
    world.make();
    EXPECT_TRUE(world.posted.empty());
    world.postsWork = true;
    // The read of the channel finds the same message: the list holds it one time.
    world.history[Dev] =
        Json::array({{{"id", std::to_string(failed)}, {"author", {{"id", std::to_string(Owner)}}}, {"content", "x"}}});
    world.make();
    ASSERT_EQ(world.posted.size(), 1U);
    EXPECT_NE(world.content(0).find("in that time: 1\n"), std::string::npos) << world.content(0);
    EXPECT_NE(world.content(0).find(std::format("/{}/{}", Dev, failed)), std::string::npos) << world.content(0);
    // One time only.
    world.history.clear();
    world.make();
    EXPECT_EQ(world.posted.size(), 1U);
}

TEST(Tavi, AChannelWithMoreMessagesThanItReadsIsSaid)
{
    World world;
    world.label = "followup";
    world.say("thanks");
    // 100 messages of another person in each page: the router reads 10 pages, and finds no message of the owner.
    world.endlessHistory = true;
    world.make();
    EXPECT_EQ(world.gets.size(), 10U);
    ASSERT_EQ(world.posted.size(), 1U);
    EXPECT_NE(world.content(0).find("in that time: 0\nA channel has more messages than I read."), std::string::npos)
        << world.content(0);
}

TEST(Tavi, AMentionOfARoleOfTheWorkerBotsIsNotRouted)
{
    World world([](Config& config) {
        config.routeRoles = {820};
    });
    Json role = world.message("<@&820> check the build");
    role["mention_roles"] = Json::array({"820"});
    world.tavi->handle({"MESSAGE_CREATE", role});
    EXPECT_TRUE(world.all().empty());
    EXPECT_EQ(world.modelCalls, 0);
    // Another role is no mention of a bot.
    Json other = world.message("<@&830> check the build");
    other["mention_roles"] = Json::array({"830"});
    world.tavi->handle({"MESSAGE_CREATE", other});
    EXPECT_EQ(world.all().size(), 1U);
}

TEST(Tavi, AMessageThatDiscordWroteIsNotRouted)
{
    World world;
    // "started a thread" and a pin are messages in the owner's name, with a type that is no plain message.
    for (const int type : {6, 18, 21}) {
        Json data = world.message("fix the build");
        data["type"] = type;
        world.tavi->handle({"MESSAGE_CREATE", data});
    }
    EXPECT_TRUE(world.all().empty());
    EXPECT_EQ(world.modelCalls, 0);
}

TEST(Tavi, ATaskFromTheShellWithASizeGetsABot)
{
    World world;
    NewTask task;
    task.request = "check the OBS rebuild";
    task.size = "small";
    task.source = "cli";
    world.tasks->add(task);
    NewTask plain;
    plain.request = "something with no size";
    plain.source = "cli";
    world.tasks->add(plain);
    world.tavi->tick();
    const auto tasks = world.all();
    EXPECT_EQ(tasks[0].bot, "nocti");
    EXPECT_TRUE(tasks[1].bot.empty());
    ASSERT_EQ(world.posted.size(), 1U);
    // A task with no message of the owner names the task list as its source.
    EXPECT_NE(world.content(0).find("From the task list."), std::string::npos);
}

TEST(Tavi, AtItsStartItListsTheMessagesThatItDidNotRoute)
{
    World world;
    world.label = "followup";
    const Snowflake last = world.say("thanks");
    world.history[Dev] =
        Json::array({{{"id", "20003"}, {"author", {{"id", std::to_string(Owner)}}}, {"content", "third"}},
                     {{"id", "20002"},
                      {"author", {{"id", std::to_string(Owner)}}},
                      {"content", "to a bot"},
                      {"mentions", Json::array({{{"id", std::to_string(NoctiUser)}}})}},
                     {{"id", "20001"}, {"author", {{"id", std::to_string(Someone)}}}, {"content", "not the owner"}},
                     {{"id", "20000"}, {"author", {{"id", std::to_string(Owner)}}}, {"content", "first"}}});
    world.label = "small";
    world.make();
    ASSERT_EQ(world.gets.size(), 1U);
    EXPECT_EQ(world.gets[0], std::format("/channels/{}/messages?after={}&limit=100", Dev, last));
    ASSERT_EQ(world.posted.size(), 1U);
    EXPECT_EQ(world.posted[0].first, Agents);
    EXPECT_EQ(world.content(0),
              std::format("I was down. Messages of <@{}> that I did not route in that time: 2\n"
                          "https://discord.com/channels/1/50/20000\n"
                          "https://discord.com/channels/1/50/20003",
                          Owner));
    // The list pings the owner alone.
    EXPECT_EQ(world.posted[0].second["allowed_mentions"]["users"], Json::array({std::to_string(Owner)}));
    // It routes none of them.
    EXPECT_TRUE(world.all().empty());
    EXPECT_EQ(world.modelCalls, 1);
    // The next start asks from the newest message on, and says nothing when nothing came.
    world.history.clear();
    world.make();
    EXPECT_EQ(world.gets.back(), std::format("/channels/{}/messages?after=20003&limit=100", Dev));
    EXPECT_EQ(world.posted.size(), 1U);
}

TEST(Tavi, TheListOfTheMissedMessagesHas20LinksAtMost)
{
    World world;
    world.label = "followup";
    world.say("thanks");
    Json history = Json::array();
    for (int i = 0; i < 25; ++i)
        history.push_back(
            {{"id", std::to_string(20000 + i)}, {"author", {{"id", std::to_string(Owner)}}}, {"content", "x"}});
    world.history[Dev] = history;
    world.make();
    ASSERT_EQ(world.posted.size(), 1U);
    const std::string text = world.content(0);
    EXPECT_NE(text.find("in that time: 25\n"), std::string::npos) << text;
    EXPECT_NE(text.find("/20019\nand 5 more"), std::string::npos) << text;
    EXPECT_EQ(text.find("/20020"), std::string::npos) << text;
}

TEST(Tavi, AMessageThatCameSinceTheStartIsNotInTheList)
{
    World world;
    world.label = "followup";
    world.say("thanks");
    // The id of a message holds its time: this one is of the second after the start of the router.
    const Snowflake live = Snowflake((world.clock + 1) * 1000 - 1420070400000LL) << 22;
    world.history[Dev] =
        Json::array({{{"id", std::to_string(live)}, {"author", {{"id", std::to_string(Owner)}}}, {"content", "new"}},
                     {{"id", "20000"}, {"author", {{"id", std::to_string(Owner)}}}, {"content", "old"}}});
    world.make();
    ASSERT_EQ(world.posted.size(), 1U);
    EXPECT_NE(world.content(0).find("in that time: 1\n"), std::string::npos) << world.content(0);
    EXPECT_EQ(world.content(0).find(std::to_string(live)), std::string::npos);
}

TEST(Tavi, AChannelThatGaveNoAnswerIsReadAgainAtTheNextTicks)
{
    World world;
    world.label = "followup";
    world.say("thanks");
    world.history[Dev] =
        Json::array({{{"id", "20000"}, {"author", {{"id", std::to_string(Owner)}}}, {"content", "first"}}});
    world.failingHistory = {Dev};
    world.make();
    EXPECT_TRUE(world.posted.empty());
    world.failingHistory.clear();
    world.tavi->tick();
    ASSERT_EQ(world.posted.size(), 1U);
    EXPECT_NE(world.content(0).find("/20000"), std::string::npos);
    // Three reads at most: a channel that never answers does not keep the router busy.
    World stuck;
    stuck.label = "followup";
    stuck.say("thanks");
    stuck.failingHistory = {Dev};
    stuck.make();
    for (int i = 0; i < 5; ++i)
        stuck.tavi->tick();
    EXPECT_EQ(stuck.gets.size(), 3U);
    // Then the agent channel hears of it.
    ASSERT_EQ(stuck.posted.size(), 1U);
    EXPECT_NE(stuck.content(0).find("A channel gave no answer, so I did not read it."), std::string::npos);
}

TEST(Tavi, AMessageThatItRoutedWhileAChannelGaveNoAnswerIsNotInTheList)
{
    World world;
    world.label = "followup";
    world.say("thanks");
    world.failingHistory = {Dev};
    world.make();
    // The read of the channel waits for a second try. A message comes, and the router routes it.
    world.label = "small";
    const Snowflake routed = world.say("is the nightly green?");
    ASSERT_EQ(world.all().size(), 1U);
    ASSERT_EQ(world.posted.size(), 1U);
    world.history[Dev] =
        Json::array({{{"id", std::to_string(routed)}, {"author", {{"id", std::to_string(Owner)}}}, {"content", "x"}},
                     {{"id", "9000"}, {"author", {{"id", std::to_string(Owner)}}}, {"content", "while it was down"}}});
    world.failingHistory.clear();
    world.tavi->tick();
    ASSERT_EQ(world.posted.size(), 2U);
    EXPECT_NE(world.content(1).find("in that time: 1\n"), std::string::npos) << world.content(1);
    EXPECT_NE(world.content(1).find("/9000"), std::string::npos) << world.content(1);
    EXPECT_EQ(world.content(1).find(std::to_string(routed)), std::string::npos) << world.content(1);
}

TEST(Tavi, AChannelThatItNoLongerWatchesIsNotInTheList)
{
    World world;
    world.label = "followup";
    world.say("thanks");
    world.history[Dev] =
        Json::array({{{"id", "20000"}, {"author", {{"id", std::to_string(Owner)}}}, {"content", "first"}}});
    world.config.channels = {Other};
    world.make();
    EXPECT_TRUE(world.gets.empty());
    EXPECT_TRUE(world.posted.empty());
}

TEST(Tavi, OneProcessHoldsTheLock)
{
    World world;
    EXPECT_TRUE(world.tavi->lock());
    EXPECT_TRUE(world.tavi->lock());
    Tavi::Sources sources;
    sources.discord = [](const HttpRequest&) {
        return HttpResponse{404, {}, "{}", {}};
    };
    sources.tasks = world.tasks;
    Tavi second(world.config, std::move(sources));
    EXPECT_FALSE(second.lock());
    EXPECT_TRUE(std::filesystem::exists(world.dir.file("state/tavi/tavi.lock")));
    world.tavi.reset();
    EXPECT_TRUE(second.lock());
}

TEST(Tavi, TheSettingsOfADaemon)
{
    Config config;
    config.bot = "tavi";
    EXPECT_NE(Tavi::refusal(config).find("NOCTI_ROUTE_BOTS"), std::string::npos);
    config.routeBots = {{"nocti", NoctiUser, "claude"}};
    EXPECT_NE(Tavi::refusal(config).find("NOCTI_AGENT_CHANNELS"), std::string::npos);
    config.firstAgentChannel = Agents;
    EXPECT_EQ(Tavi::refusal(config), "");
    // The router gives no task to itself.
    config.routeBots.push_back({"tavi", Me, "claude"});
    EXPECT_NE(Tavi::refusal(config).find("the router itself"), std::string::npos);
}

TEST(Tavi, TheTasksCommandShowsEachBot)
{
    World world;
    world.usage("nocti", 12, 62);
    world.say("fix the tab title in Afterglow");
    world.tasks->claim(1, "nocti", "claude-1");
    TaskChange change;
    change.state = "working";
    change.prs = {"Afterglow#31"};
    world.tasks->update(1, "nocti", change);
    world.tasks->setCooldown("phee", world.clock + 600, "rate limit");
    world.say("check the release notes");
    const auto ask = [&](Snowflake user, const std::string& sub) {
        world.tavi->handle({"INTERACTION_CREATE",
                            {{"type", 2},
                             {"id", "1"},
                             {"token", "x"},
                             {"member", {{"user", {{"id", std::to_string(user)}}}}},
                             {"data", {{"name", "tavi"}, {"options", Json::array({{{"name", sub}, {"type", 1}}})}}}}});
        return world.interactionAnswers.back()["data"];
    };
    const Json answer = ask(Owner, "tasks");
    const std::string text = answer["content"];
    EXPECT_EQ(answer["flags"], 64);
    EXPECT_NE(text.find("**nocti** (nocti-account, claude): session up"), std::string::npos) << text;
    EXPECT_NE(text.find("usage: 5 h 12% (0s old), 7 d 62% (0s old)"), std::string::npos) << text;
    EXPECT_NE(text.find("T-1 working: fix the tab title in Afterglow"), std::string::npos) << text;
    EXPECT_NE(text.find("directory: " + world.dir.file("root/.worktrees/task-1/Afterglow")), std::string::npos);
    EXPECT_NE(text.find("pull requests: Afterglow#31"), std::string::npos) << text;
    EXPECT_NE(text.find("**phee** (phee-account, claude): session up"), std::string::npos) << text;
    EXPECT_NE(text.find("cooldown until "), std::string::npos) << text;
    EXPECT_NE(text.find("(rate limit)"), std::string::npos) << text;
    EXPECT_NE(text.find("T-2 open (small): check the release notes (no Claude bot is free: nocti has a task, phee "
                        "cools down)"),
              std::string::npos)
        << text;
    EXPECT_NE(text.find("1 open, 2 active, 0 done today"), std::string::npos) << text;
    EXPECT_EQ(text.find("**tavi**"), std::string::npos) << text;
    // Only the owner reads it.
    EXPECT_EQ(ask(Someone, "tasks")["content"], "Only the owner reads the task list.");
    EXPECT_EQ(ask(Owner, "other")["content"], "No such command.");
}

TEST(Tavi, ALongTasksViewIsCutAtALine)
{
    Json status = {{"bots", Json::array()}, {"tasks", Json::array()}, {"counts", {{"open", 60}}}};
    for (int i = 1; i <= 60; ++i)
        status["tasks"].push_back({{"id", std::format("T-{}", i)},
                                   {"state", "open"},
                                   {"size", "small"},
                                   {"bot", ""},
                                   {"request", std::string(80, 'x')},
                                   {"reason", ""}});
    const std::string text = Tavi::tasksView(status, 0);
    EXPECT_LE(text.size(), 1900U);
    EXPECT_TRUE(text.ends_with("\nThe list is longer: run `nocti status`."));
    EXPECT_NE(text.find("T-1 open (small): "), std::string::npos);
}

TEST(Tavi, ThePersonaGivesTheLines)
{
    World world([](Config& config) {
        config.persona = parsePersona(
            "## handoff\n\n{bot}: {task} is yours, {size}. {request} In {directory}.\n\n"
            "## waiting\n\n{task} waits: {reason} {owner}\n");
    });
    world.say("is the nightly green?");
    EXPECT_EQ(world.content(0),
              std::format("<@{}>: T-1 is yours, small. is the nightly green? In {}.", NoctiUser,
                          world.dir.file("root/workspace")));
    world.usage("phee", 99, 99);
    world.say("check the release notes");
    // The line names the owner, and pings nobody.
    EXPECT_EQ(world.content(1),
              std::format("T-2 waits: no Claude bot is free: nocti has a task, phee is at the usage "
                          "stop <@{}>",
                          Owner));
    EXPECT_EQ(world.posted[1].second["allowed_mentions"]["users"], Json::array());
}

TEST(Tavi, ALongHandOffLineKeepsTheMentionOfItsBot)
{
    // The mention wakes the bot. A persona line that names the bot last, with a long request, is cut before it.
    World world([](Config& config) {
        config.persona =
            parsePersona("## handoff\n\n" + std::string(1400, 'x') + " {request} {directory} {task} for {bot}\n");
    });
    world.say("small: " + std::string(700, 'y'));
    ASSERT_EQ(world.posted.size(), 1U);
    const std::string text = world.content(0);
    EXPECT_LE(text.size(), 1900U);
    EXPECT_TRUE(text.starts_with(std::format("<@{}> ", NoctiUser))) << text.substr(0, 40);
    EXPECT_EQ(world.all()[0].bot, "nocti");
}

TEST(Tavi, ItWritesItsStateForAView)
{
    World world;
    world.say("is the nightly green?");
    world.label = "followup";
    world.say("thanks");
    const auto state = Bots::loadJsonState(world.dir.file("state/tavi/router.json"), 1);
    ASSERT_TRUE(state);
    EXPECT_EQ((*state)["bot"], "tavi");
    EXPECT_EQ((*state)["model"], "qwen3-route:8b");
    EXPECT_EQ((*state)["messages"], 2);
    EXPECT_EQ((*state)["model_answers"], 2);
    EXPECT_EQ((*state)["handed"], 1);
    EXPECT_TRUE((*state)["model_seconds"].is_number());
    // The list knows the router, and no task goes to it.
    const auto row = world.tasks->bot("tavi");
    ASSERT_TRUE(row);
    EXPECT_EQ(row->agent, "router");
    EXPECT_EQ(row->stateDir, world.dir.file("state/tavi"));
}

TEST(Tavi, TheTickReportsASlotHeldOver15MinutesEachMinute)
{
    World w;
    std::vector<std::vector<std::string>> slotCalls;
    Json slots = Json::array({{{"slot", 1},
                               {"state", "held"},
                               {"pid", 4242},
                               {"pid_start", 77},
                               {"holder", "nocti"},
                               {"command", {"cmake", "--build", "build"}},
                               {"since", w.clock - 1000}}});
    // The router's own runner of the tests, with a run-slot that answers.
    w.tavi.reset();
    Tavi::Sources sources;
    sources.discord = [&w](const HttpRequest& request) {
        return w.discord(request);
    };
    sources.tasks = w.tasks;
    sources.run = [&](const std::vector<std::string>& argv) -> std::optional<std::string> {
        if (argv.at(0) != w.dir.file("root") + "/workspace/tools/run-slot")
            return std::nullopt;
        slotCalls.push_back(argv);
        return Json{{"slots", slots}}.dump();
    };
    sources.locked = [](const std::string&) {
        return true;
    };
    sources.now = [&w] {
        return w.clock;
    };
    sources.root = w.dir.file("root");
    Tavi tavi(w.config, std::move(sources));

    const auto slotNotices = [&] {
        std::vector<Notice> out;
        for (const auto& notice : w.tasks->notices())
            if (notice.kind == "slot")
                out.push_back(notice);
        return out;
    };
    tavi.tick();
    ASSERT_EQ(slotCalls.size(), 1U);
    EXPECT_EQ(slotCalls[0],
              (std::vector<std::string>{w.dir.file("root") + "/workspace/tools/run-slot", "--status", "--json"}));
    ASSERT_EQ(slotNotices().size(), 1U);
    EXPECT_EQ(slotNotices()[0].bot, "nocti");
    // The ticks come each 30 seconds, and the watcher looks each minute.
    w.clock += 30;
    tavi.tick();
    EXPECT_EQ(slotCalls.size(), 1U);
    w.clock += 30;
    slots = Json::array({{{"slot", 1}, {"state", "free"}}});
    tavi.tick();
    EXPECT_EQ(slotCalls.size(), 2U);
    EXPECT_TRUE(slotNotices().empty());
    // It reports only: no command of the router frees a slot.
    for (const auto& call : slotCalls)
        EXPECT_EQ(call.size(), 3U);
    // With the setting off, the watcher starts no command.
    w.tasks->setSetting("slot-ask", "off");
    w.clock += 60;
    tavi.tick();
    EXPECT_EQ(slotCalls.size(), 2U);
}

TEST(Tavi, RoutesOwnerMessageBridgedFromFluxerAndDropsUnlinkedWebhooks)
{
    const std::string secret(64, 's');
    constexpr Snowflake Hook = 700000000000000001ULL;
    constexpr Snowflake FluxerOwner = 1579000000000000003ULL;
    constexpr Snowflake LinkedOwner = 205390473609609217ULL;
    constexpr Snowflake BridgedMsgId = 1586609279857729720ULL;
    constexpr Snowflake UnlinkedMsgId = 1586609279857729721ULL;

    World world([&](Config& cfg) {
        cfg.owner = LinkedOwner;
        cfg.bridgeUrl = "https://bridge.example:8766";
        cfg.bridgeSecret = secret;
    });
    world.bridgeHandler = [&](const HttpRequest& req) {
        std::string timeStr;
        for (const auto& h : req.headers) {
            if (h.starts_with("X-Wimsy-Time: "))
                timeStr = h.substr(14);
        }
        const auto pos = req.url.find("/bridged/");
        const std::string path = req.url.substr(pos);
        Json body;
        if (req.url.find(std::to_string(BridgedMsgId)) != std::string::npos) {
            body = {{"webhook", true},
                    {"bridged", true},
                    {"author", std::to_string(FluxerOwner)},
                    {"name", "owner"},
                    {"linked", std::to_string(LinkedOwner)}};
        } else {
            body = {{"webhook", true},
                    {"bridged", true},
                    {"author", std::to_string(FluxerOwner)},
                    {"name", "stranger"},
                    {"linked", nullptr}};
        }
        HttpResponse res;
        res.status = 200;
        res.body = body.dump();
        res.headers["x-wimsy-sign"] =
            Nocti::Bridge::hmacHex(secret, std::format("response\n{}\n{}\n{}", timeStr, path, res.body));
        return res;
    };

    Json bridged = world.message("fix the build", Dev, Hook);
    bridged["id"] = std::to_string(BridgedMsgId);
    bridged["webhook_id"] = std::to_string(Hook);
    world.tavi->handle({"MESSAGE_CREATE", bridged});
    ASSERT_EQ(world.all().size(), 1U);
    EXPECT_EQ(world.all()[0].request, "fix the build");

    Json unlinked = world.message("do not route this", Dev, Hook);
    unlinked["id"] = std::to_string(UnlinkedMsgId);
    unlinked["webhook_id"] = std::to_string(Hook);
    world.tavi->handle({"MESSAGE_CREATE", unlinked});
    EXPECT_EQ(world.all().size(), 1U);
}
