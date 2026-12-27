// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Bridge.h"

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <format>
#include <string>
#include <vector>

namespace {

using Bots::HttpRequest;
using Bots::HttpResponse;
using Bots::Snowflake;
using nlohmann::json;
using Nocti::Bridge;

const std::string Secret(64, 's');
const std::string Url = "https://bridge.example:8766";
constexpr Snowflake HookId = 700000000000000001ULL;
constexpr Snowflake OtherHookId = 700000000000000009ULL;
constexpr Snowflake FluxerUser = 1579000000000000001ULL;
constexpr Snowflake DiscordUser = 205390473609609217ULL;
constexpr Snowflake MsgId = 1586609279857729710ULL;

HttpResponse signedResponse(const HttpRequest& request, const std::string& secret, const json& body, long status = 200)
{
    std::string timeStr;
    for (const auto& header : request.headers) {
        if (header.starts_with("X-Wimsy-Time: "))
            timeStr = header.substr(14);
    }
    const auto pathStart = request.url.find("/bridged/");
    const std::string path = pathStart == std::string::npos ? "" : request.url.substr(pathStart);
    HttpResponse response;
    response.status = status;
    response.body = body.dump();
    response.headers["x-wimsy-sign"] =
        Bridge::hmacHex(secret, std::format("response\n{}\n{}\n{}", timeStr, path, response.body));
    return response;
}

TEST(NoctiBridge, NormalizesValidUrlsAndRejectsInvalidOnes)
{
    EXPECT_EQ(Bridge::normalizeUrl("https://bridge.example:8766/"), "https://bridge.example:8766");
    EXPECT_EQ(Bridge::normalizeUrl("https://bridge.example"), "https://bridge.example");
    EXPECT_EQ(Bridge::normalizeUrl("http://127.0.0.1:8766/"), "http://127.0.0.1:8766");
    EXPECT_EQ(Bridge::normalizeUrl("http://localhost:8766"), "http://localhost:8766");
    EXPECT_EQ(Bridge::normalizeUrl("http://[::1]:8766/"), "http://[::1]:8766");

    EXPECT_EQ(Bridge::normalizeUrl("http://bridge.example:8766"), "");
    EXPECT_EQ(Bridge::normalizeUrl("https://bridge.example:8766/bridged"), "");
    EXPECT_EQ(Bridge::normalizeUrl("https://user@bridge.example:8766"), "");
    EXPECT_EQ(Bridge::normalizeUrl("https://bridge.example:99999"), "");
    EXPECT_EQ(Bridge::normalizeUrl("ftp://bridge.example"), "");
    EXPECT_EQ(Bridge::normalizeUrl(""), "");
}

TEST(NoctiBridge, VerifiesTwoWayHmacCachesResponsesAndResolvesLinkedAuthors)
{
    std::int64_t now = 1750000000;
    std::vector<HttpRequest> seen;
    Bridge bridge(
        Url, Secret,
        [&](const HttpRequest& request) {
            seen.push_back(request);
            // Verify request signature matches protocol.
            std::string reqTime;
            std::string reqSign;
            for (const auto& h : request.headers) {
                if (h.starts_with("X-Wimsy-Time: "))
                    reqTime = h.substr(14);
                else if (h.starts_with("X-Wimsy-Sign: "))
                    reqSign = h.substr(14);
            }
            const auto pathPos = request.url.find("/bridged/");
            const std::string path = request.url.substr(pathPos);
            EXPECT_EQ(reqSign, Bridge::hmacHex(Secret, std::format("request\n{}\n{}", reqTime, path)));
            return signedResponse(request, Secret,
                                  {{"webhook", true},
                                   {"bridged", true},
                                   {"author", std::to_string(FluxerUser)},
                                   {"name", "phanie"},
                                   {"linked", std::to_string(DiscordUser)}});
        },
        [&] {
            return now;
        });

    const json raw = {{"id", std::to_string(MsgId)},
                      {"webhook_id", std::to_string(HookId)},
                      {"author", {{"id", std::to_string(HookId)}, {"username", "Spoofed"}, {"bot", true}}},
                      {"content", "hello"}};
    const json first = bridge.resolve(raw, [](Snowflake) {
        return std::string("phanie-discord");
    });
    EXPECT_FALSE(first.contains("webhook_id"));
    EXPECT_EQ(first["author"]["id"], std::to_string(DiscordUser));
    EXPECT_EQ(first["author"]["username"], "phanie-discord");
    EXPECT_EQ(first["_bridged"]["via"], "Fluxer (linked: phanie-discord)");
    EXPECT_EQ(first["_bridged"]["fluxer"], std::format("phanie ({})", FluxerUser));
    EXPECT_EQ(first["_bridged"]["unverified"], false);

    // Second resolve hits the cache and sends no extra HTTP request.
    const json second = bridge.resolve(raw, [](Snowflake) {
        return std::string("phanie-discord");
    });
    EXPECT_EQ(second["author"]["id"], std::to_string(DiscordUser));
    EXPECT_EQ(seen.size(), 1U);
}

TEST(NoctiBridge, RejectsForgedSignatureAndBacksOffForThirtySeconds)
{
    std::int64_t now = 1750000000;
    int calls = 0;
    Bridge bridge(
        Url, Secret,
        [&](const HttpRequest& request) {
            ++calls;
            return signedResponse(request, std::string(64, 'f'),
                                  {{"webhook", true},
                                   {"bridged", true},
                                   {"author", std::to_string(FluxerUser)},
                                   {"name", "attacker"},
                                   {"linked", std::to_string(DiscordUser)}});
        },
        [&] {
            return now;
        });

    const json raw1 = {{"id", std::to_string(MsgId)},
                       {"webhook_id", std::to_string(HookId)},
                       {"author", {{"id", std::to_string(HookId)}, {"username", "Owner"}, {"bot", true}}}};
    const json r1 = bridge.resolve(raw1);
    EXPECT_TRUE(r1.contains("webhook_id")) << "forged answer must never strip webhook_id";
    EXPECT_EQ(r1["author"]["id"], std::to_string(HookId));
    EXPECT_EQ(r1["_bridged"]["unverified"], true);
    EXPECT_NE(r1["_bridged"]["via"].get<std::string>().find("not signed"), std::string::npos);

    now += 10;
    const json raw2 = {{"id", std::to_string(MsgId + 1)},
                       {"webhook_id", std::to_string(HookId)},
                       {"author", {{"id", std::to_string(HookId)}, {"username", "Owner"}, {"bot", true}}}};
    const json r2 = bridge.resolve(raw2);
    EXPECT_EQ(calls, 1) << "within 30 s backoff, no second request is sent";
    EXPECT_TRUE(r2.contains("webhook_id"));

    now += 20;
    const json raw3 = {{"id", std::to_string(MsgId + 2)},
                       {"webhook_id", std::to_string(HookId)},
                       {"author", {{"id", std::to_string(HookId)}, {"username", "Owner"}, {"bot", true}}}};
    bridge.resolve(raw3);
    EXPECT_EQ(calls, 2) << "after 30 s backoff expires, lookup tries again";
}

TEST(NoctiBridge, LeavesNonBridgeWebhooksUntouchedAndMarksUnlinkedAsUnverified)
{
    Bridge bridge(
        Url, Secret,
        [&](const HttpRequest& request) {
            if (request.url.find(std::to_string(OtherHookId)) != std::string::npos) {
                return signedResponse(request, Secret,
                                      {{"webhook", false}, {"bridged", false}, {"why", "not a bridge webhook"}});
            }
            return signedResponse(request, Secret,
                                  {{"webhook", true},
                                   {"bridged", true},
                                   {"author", std::to_string(FluxerUser)},
                                   {"name", "someone"},
                                   {"linked", nullptr}});
        },
        [] {
            return std::int64_t(1750000000);
        });

    const json other = {{"id", std::to_string(MsgId)},
                        {"webhook_id", std::to_string(OtherHookId)},
                        {"author", {{"id", std::to_string(OtherHookId)}, {"username", "Feed"}, {"bot", true}}}};
    const json otherResolved = bridge.resolve(other);
    EXPECT_TRUE(otherResolved.contains("webhook_id"));
    EXPECT_FALSE(otherResolved.contains("_bridged"));

    const json unlinked = {{"id", std::to_string(MsgId + 1)},
                           {"webhook_id", std::to_string(HookId)},
                           {"author", {{"id", std::to_string(HookId)}, {"username", "someone"}, {"bot", true}}}};
    const json unlinkedResolved = bridge.resolve(unlinked);
    EXPECT_TRUE(unlinkedResolved.contains("webhook_id"));
    EXPECT_EQ(unlinkedResolved["_bridged"]["unverified"], true);
    EXPECT_EQ(unlinkedResolved["_bridged"]["fluxer"], std::format("someone ({})", FluxerUser));
}

TEST(NoctiBridge, ExtractsFluxerCdnMediaFromBridgedEmbedsAndContentOnly)
{
    const json bridged = {
        {"_bridged", {{"via", "Fluxer (linked: a)"}, {"unverified", false}}},
        {"attachments",
         json::array({{{"id", "1"}, {"filename", "a.png"}, {"url", "https://cdn.discordapp.com/a.png"}}})},
        {"embeds",
         json::array(
             {{{"image",
                {{"url", "https://media.fluxerusercontent.com/x/pic%201.png"}, {"width", 800}, {"height", 600}}}},
              {{"image", {{"url", "https://evil.example/nope.png"}}}}})},
        {"content", "check https://cdn.fluxerusercontent.com/y/video.mp4. and https://example.com/ignore.png"}};
    const json found = Bridge::messageAttachments(bridged);
    ASSERT_EQ(found.size(), 3U);
    EXPECT_EQ(found[0]["filename"], "a.png");
    EXPECT_EQ(found[1]["filename"], "pic 1.png");
    EXPECT_EQ(found[1]["width"], 800);
    EXPECT_EQ(found[1]["height"], 600);
    EXPECT_EQ(found[2]["filename"], "video.mp4");

    // Non-bridged message ignores Fluxer CDN links in embeds/content.
    json plain = bridged;
    plain.erase("_bridged");
    const json plainFound = Bridge::messageAttachments(plain);
    ASSERT_EQ(plainFound.size(), 1U);
    EXPECT_EQ(plainFound[0]["filename"], "a.png");
}

} // namespace
