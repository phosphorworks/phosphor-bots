// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Discord.h"

#include <gtest/gtest.h>

#include <atomic>
#include <deque>
#include <future>

using namespace Bots;
using std::chrono::milliseconds;

namespace {

struct Fake
{
    std::deque<HttpResponse> answers;
    std::vector<HttpRequest> requests;
    std::vector<milliseconds> sleeps;

    Discord discord()
    {
        return Discord(
            "TOKEN", "test/1",
            [this](const HttpRequest& request) {
                requests.push_back(request);
                HttpResponse answer = answers.empty() ? HttpResponse{200, {}, "{}", {}} : answers.front();
                if (!answers.empty())
                    answers.pop_front();
                return answer;
            },
            [this](milliseconds d) {
                sleeps.push_back(d);
            });
    }
};

} // namespace

TEST(Discord, RouteKeysKeepTheMajorParameters)
{
    EXPECT_EQ(Discord::routeKey("POST", "/channels/123/messages"), "POST /channels/123/messages");
    EXPECT_EQ(Discord::routeKey("PATCH", "/channels/123/messages/456"), "PATCH /channels/123/messages/{id}");
    EXPECT_EQ(Discord::routeKey("DELETE", "/channels/123/messages/456"), "DELETE /channels/123/messages/{id}#delete");
    EXPECT_EQ(Discord::routeKey("GET", "/channels/9/messages?limit=100"), "GET /channels/9/messages");
    EXPECT_EQ(Discord::routeKey("GET", "/gateway/bot"), "GET /gateway/bot");
    // The token of an interaction or of a webhook is in no key, because a log line names the key.
    EXPECT_EQ(Discord::routeKey("POST", "/interactions/77/SECRET-token/callback"),
              "POST /interactions/{id}/{token}/callback");
    EXPECT_EQ(Discord::routeKey("POST", "/webhooks/77/SECRET-token/messages/@original"),
              "POST /webhooks/77/{token}/messages/@original");
}

TEST(Discord, ARepliesPingsNoOne)
{
    Fake fake;
    auto discord = fake.discord();
    discord.send(10, {{"content", "hi"}}, 20);
    ASSERT_EQ(fake.requests.size(), 1u);
    const auto body = nlohmann::json::parse(fake.requests[0].body);
    EXPECT_EQ(body["allowed_mentions"]["parse"], nlohmann::json::array());
    EXPECT_EQ(body["allowed_mentions"]["replied_user"], false);
    EXPECT_EQ(body["message_reference"]["message_id"], "20");
    EXPECT_EQ(fake.requests[0].url, "https://discord.com/api/v10/channels/10/messages");
    EXPECT_NE(std::find(fake.requests[0].headers.begin(), fake.requests[0].headers.end(), "Authorization: Bot TOKEN"),
              fake.requests[0].headers.end());
}

TEST(Discord, A429WaitsItsRetryAfterAndTriesAgain)
{
    Fake fake;
    fake.answers.push_back({429, {}, R"({"retry_after": 1.5, "global": false})", {}});
    fake.answers.push_back({200, {}, R"({"id": "77"})", {}});
    auto discord = fake.discord();
    const auto result = discord.send(10, {{"content", "hi"}});
    EXPECT_TRUE(result.ok());
    EXPECT_EQ(result.body["id"], "77");
    EXPECT_EQ(fake.requests.size(), 2u);
    ASSERT_EQ(fake.sleeps.size(), 1u);
    EXPECT_GE(fake.sleeps[0], milliseconds(1400));
    EXPECT_LE(fake.sleeps[0], milliseconds(1500));
}

TEST(Discord, AnEmptyBucketWaitsBeforeTheNextCallOnItsRoute)
{
    Fake fake;
    fake.answers.push_back({200, {{"x-ratelimit-remaining", "0"}, {"x-ratelimit-reset-after", "2"}}, "{}", {}});
    fake.answers.push_back({200, {}, "{}", {}});
    fake.answers.push_back({200, {}, "{}", {}});
    auto discord = fake.discord();
    discord.send(10, {{"content", "a"}});
    discord.send(11, {{"content", "b"}}); // another channel: another bucket
    EXPECT_TRUE(fake.sleeps.empty());
    discord.send(10, {{"content", "c"}});
    ASSERT_EQ(fake.sleeps.size(), 1u);
    EXPECT_GT(fake.sleeps[0], milliseconds(1500));
}

TEST(Discord, ServerErrorsAreTriedAgainAFewTimes)
{
    Fake fake;
    for (int i = 0; i < 10; ++i)
        fake.answers.push_back({502, {}, "", {}});
    auto discord = fake.discord();
    const auto result = discord.remove(1, 2);
    EXPECT_EQ(result.status, 502);
    EXPECT_EQ(fake.requests.size(), 4u);
}

TEST(Discord, ClientErrorsAreNotTriedAgain)
{
    Fake fake;
    fake.answers.push_back({404, {}, R"({"message": "Unknown Message"})", {}});
    auto discord = fake.discord();
    const auto result = discord.edit(1, 2, {{"content", "x"}});
    EXPECT_EQ(result.status, 404);
    EXPECT_EQ(fake.requests.size(), 1u);
}

TEST(Discord, Snowflakes)
{
    EXPECT_EQ(parseSnowflake("1234567890123456789"), 1234567890123456789ULL);
    EXPECT_FALSE(parseSnowflake(""));
    EXPECT_FALSE(parseSnowflake("0"));
    EXPECT_FALSE(parseSnowflake("12a"));
    EXPECT_FALSE(parseSnowflake("-1"));
}

TEST(Discord, IdOfReadsTextAndNumbers)
{
    const Json object = {{"text", "123"}, {"number", 456}, {"bad", "x"}, {"negative", -1}};
    EXPECT_EQ(idOf(object, "text"), 123u);
    EXPECT_EQ(idOf(object, "number"), 456u) << "an older state file";
    EXPECT_EQ(idOf(object, "bad"), 0u);
    EXPECT_EQ(idOf(object, "negative"), 0u);
    EXPECT_EQ(idOf(object, "none"), 0u);
    EXPECT_EQ(idOf(Json::array(), "text"), 0u);
}

TEST(Discord, TheUserAgentNamesTheBot)
{
    EXPECT_EQ(discordUserAgent("glim", "1.2.3"),
              "DiscordBot (https://github.com/phosphorworks/phosphor-bots, 1.2.3) glim");
}

TEST(Discord, AnAvatarNeedsAUserAndAHash)
{
    EXPECT_EQ(avatarUrl({{"id", "5"}, {"avatar", "abc"}}), "https://cdn.discordapp.com/avatars/5/abc.png?size=64");
    EXPECT_EQ(avatarUrl({{"id", "5"}, {"avatar", nullptr}}), "");
    EXPECT_EQ(avatarUrl({{"avatar", "abc"}}), "");
}

TEST(Discord, RestMutexIsReleasedDuring429Sleep)
{
    std::promise<void> sleeping;
    std::promise<void> releaseSleep;
    auto releaseFuture = releaseSleep.get_future().share();
    std::atomic<int> channelCalls{0};
    std::atomic<int> interactionCalls{0};

    Discord discord(
        "TOKEN", "test/1",
        [&](const HttpRequest& request) -> HttpResponse {
            if (request.url.find("/channels/10/messages") != std::string::npos) {
                if (channelCalls.fetch_add(1) == 0)
                    return {429, {}, R"({"retry_after": 5.0, "global": false})", {}};
                return {200, {}, R"({"id": "101"})", {}};
            }
            if (request.url.find("/interactions/77/tok/callback") != std::string::npos) {
                interactionCalls.fetch_add(1);
                return {204, {}, "", {}};
            }
            return {404, {}, "{}", {}};
        },
        [&](milliseconds) {
            sleeping.set_value();
            releaseFuture.wait();
        });

    auto slowCall = std::async(std::launch::async, [&] {
        return discord.send(10, {{"content", "hello"}});
    });
    std::future<DiscordResult> fastCall;
    struct ReleaseGuard
    {
        std::promise<void>& promise;
        bool done = false;
        void release()
        {
            if (!done) {
                done = true;
                promise.set_value();
            }
        }
        ~ReleaseGuard()
        {
            release();
        }
    } releaseGuard{releaseSleep};

    // Wait until the rate-limited call is actively sleeping in 429 backoff.
    ASSERT_EQ(sleeping.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);

    // A concurrent REST call on another route (e.g. slash-command callback) must proceed immediately.
    fastCall = std::async(std::launch::async, [&] {
        return discord.call("POST", "/interactions/77/tok/callback", Json{{"type", 4}});
    });
    ASSERT_EQ(fastCall.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    EXPECT_EQ(fastCall.get().status, 204);
    EXPECT_EQ(interactionCalls.load(), 1);

    // Unblock the 429 sleep and confirm the rate-limited call retries and succeeds.
    releaseGuard.release();
    ASSERT_EQ(slowCall.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    const DiscordResult slowResult = slowCall.get();
    EXPECT_TRUE(slowResult.ok());
    EXPECT_EQ(slowResult.body["id"], "101");
    EXPECT_EQ(channelCalls.load(), 2);
}

TEST(Discord, SyncGuildCommandsSkipsPutWhenNormalizedDefinitionsMatch)
{
    const Json desired = Json::array(
        {{{"name", "nocti"},
          {"description", "Nocti command"},
          {"options",
           Json::array({{{"type", 1},
                         {"name", "allow"},
                         {"description", "Allow a member"},
                         {"options",
                          Json::array({{{"type", 6}, {"name", "user"}, {"description", "Member"}, {"required", true}},
                                       {{"type", 3},
                                        {"name", "time"},
                                        {"description", "Duration"},
                                        {"required", false},
                                        {"choices", Json::array({{{"name", "1 day"}, {"value", "1d"}}})}}})}}})}}});

    // Discord's GET response includes server-assigned metadata and omits default required=false.
    const Json registered = Json::array(
        {{{"id", "999111"},
          {"application_id", "900"},
          {"guild_id", "1"},
          {"version", "123456"},
          {"type", 1},
          {"name", "nocti"},
          {"description", "Nocti command"},
          {"default_member_permissions", nullptr},
          {"nsfw", false},
          {"options",
           Json::array({{{"type", 1},
                         {"name", "allow"},
                         {"description", "Allow a member"},
                         {"options",
                          Json::array({{{"type", 6}, {"name", "user"}, {"description", "Member"}, {"required", true}},
                                       {{"type", 3},
                                        {"name", "time"},
                                        {"description", "Duration"},
                                        {"choices", Json::array({{{"name", "1 day"}, {"value", "1d"}}})}}})}}})}}});

    EXPECT_TRUE(Discord::sameCommands(registered, desired));

    Fake fake;
    fake.answers.push_back({200, {}, registered.dump(), {}});
    auto discord = fake.discord();
    const DiscordResult result = discord.syncGuildCommands(900, 1, desired);
    EXPECT_TRUE(result.ok());
    ASSERT_EQ(fake.requests.size(), 1u) << "PUT must be skipped when commands match";
    EXPECT_EQ(fake.requests[0].method, "GET");
}

TEST(Discord, SyncGuildCommandsIssuesPutWhenDefinitionDiffersOrGetFails)
{
    const Json desired = Json::array(
        {{{"name", "nocti"},
          {"description", "Updated description"},
          {"options",
           Json::array({{{"type", 1}, {"name", "help"}, {"description", "Show help"}, {"options", Json::array()}}})}}});
    const Json stale =
        Json::array({{{"id", "1"},
                      {"name", "nocti"},
                      {"description", "Old description"},
                      {"options", Json::array({{{"type", 1}, {"name", "help"}, {"description", "Show help"}}})}}});

    EXPECT_FALSE(Discord::sameCommands(stale, desired));

    // Changed description -> GET then PUT.
    {
        Fake fake;
        fake.answers.push_back({200, {}, stale.dump(), {}});
        fake.answers.push_back({200, {}, desired.dump(), {}});
        auto discord = fake.discord();
        const DiscordResult result = discord.syncGuildCommands(900, 1, desired);
        EXPECT_TRUE(result.ok());
        ASSERT_EQ(fake.requests.size(), 2u);
        EXPECT_EQ(fake.requests[0].method, "GET");
        EXPECT_EQ(fake.requests[1].method, "PUT");
    }

    // Changed option required / added option / modified choice / permissions -> diff detects each.
    {
        Json withOption = desired;
        withOption[0]["options"][0]["options"].push_back(
            {{"type", 3},
             {"name", "topic"},
             {"description", "Topic"},
             {"required", false},
             {"choices", Json::array({{{"name", "Build"}, {"value", "build"}}})}});
        EXPECT_FALSE(Discord::sameCommands(desired, withOption));

        Json requiredFlipped = withOption;
        requiredFlipped[0]["options"][0]["options"][0]["required"] = true;
        EXPECT_FALSE(Discord::sameCommands(withOption, requiredFlipped));

        Json choiceMutated = withOption;
        choiceMutated[0]["options"][0]["options"][0]["choices"][0]["value"] = "tests";
        EXPECT_FALSE(Discord::sameCommands(withOption, choiceMutated));

        Json withPerms = desired;
        withPerms[0]["default_member_permissions"] = "8";
        EXPECT_FALSE(Discord::sameCommands(desired, withPerms));
    }

    // Reordered multi-command arrays match when definitions are identical.
    {
        const Json alpha = {{"name", "alpha"}, {"description", "First"}};
        const Json beta = {{"name", "beta"}, {"description", "Second"}};
        EXPECT_TRUE(Discord::sameCommands(Json::array({beta, alpha}), Json::array({alpha, beta})));
    }

    // Non-object elements in malformed GET response do not throw and fall back to PUT.
    {
        const Json malformed = Json::array({nullptr, 42, "bad"});
        EXPECT_FALSE(Discord::sameCommands(malformed, desired));
        Fake fake;
        fake.answers.push_back({200, {}, malformed.dump(), {}});
        fake.answers.push_back({200, {}, desired.dump(), {}});
        auto discord = fake.discord();
        const DiscordResult result = discord.syncGuildCommands(900, 1, desired);
        EXPECT_TRUE(result.ok());
        ASSERT_EQ(fake.requests.size(), 2u);
        EXPECT_EQ(fake.requests[0].method, "GET");
        EXPECT_EQ(fake.requests[1].method, "PUT");
    }

    // GET fails (403) -> falls back cleanly to PUT.
    {
        Fake fake;
        fake.answers.push_back({403, {}, R"({"message":"Forbidden"})", {}});
        fake.answers.push_back({200, {}, desired.dump(), {}});
        auto discord = fake.discord();
        const DiscordResult result = discord.syncGuildCommands(900, 1, desired);
        EXPECT_TRUE(result.ok());
        ASSERT_EQ(fake.requests.size(), 2u);
        EXPECT_EQ(fake.requests[0].method, "GET");
        EXPECT_EQ(fake.requests[1].method, "PUT");
    }
}
