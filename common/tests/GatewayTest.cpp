// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Gateway.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace Bots;

TEST(GatewayFrameBuffer, CloseMidFragmentDoesNotCorruptTextOrLoseCloseCodeAndReason)
{
    GatewayFrameBuffer frames;
    bool overflow = false;

    // First fragment of a fragmented TEXT frame arrives.
    EXPECT_FALSE(frames.appendData(R"({"op":0,"t":"MESSAGE_CREATE",)", true, 0, overflow).has_value());
    EXPECT_FALSE(overflow);
    EXPECT_EQ(frames.partialMessage(), R"({"op":0,"t":"MESSAGE_CREATE",)");

    // Interleaved CURLWS_CLOSE arrives mid-fragment (code 4004 = 0x0FA4 + reason).
    std::string closePayload;
    closePayload.push_back(static_cast<char>(0x0F));
    closePayload.push_back(static_cast<char>(0xA4));
    closePayload += "Authentication failed";
    const auto close = frames.appendClose(closePayload, 0);
    ASSERT_TRUE(close.has_value());
    EXPECT_EQ(close->code, 4004);
    EXPECT_EQ(close->reason, "Authentication failed");

    // Partial text accumulator was not corrupted by the close payload.
    EXPECT_EQ(frames.partialMessage(), R"({"op":0,"t":"MESSAGE_CREATE",)");

    // Remaining text fragment completes cleanly if the stream continued.
    const auto msg = frames.appendData(R"("d":{"id":"1"}})", false, 0, overflow);
    ASSERT_TRUE(msg.has_value());
    EXPECT_FALSE(overflow);
    EXPECT_EQ(*msg, R"({"op":0,"t":"MESSAGE_CREATE","d":{"id":"1"}})");
}

TEST(GatewayFrameBuffer, MultiChunkCloseFrameReassemblesSeparatelyFromText)
{
    GatewayFrameBuffer frames;
    bool overflow = false;

    EXPECT_FALSE(frames.appendData("{\"partial\":", true, 5, overflow).has_value());
    EXPECT_FALSE(overflow);

    // Close frame split across two recv calls (code 1001 = 0x03E9 + "going away").
    std::string part1;
    part1.push_back(static_cast<char>(0x03));
    EXPECT_FALSE(frames.appendClose(part1, 11).has_value());

    std::string part2;
    part2.push_back(static_cast<char>(0xE9));
    part2 += "going away";
    const auto close = frames.appendClose(part2, 0);
    ASSERT_TRUE(close.has_value());
    EXPECT_EQ(close->code, 1001);
    EXPECT_EQ(close->reason, "going away");
    EXPECT_EQ(frames.partialMessage(), "{\"partial\":");
}

TEST(GatewayFrameBuffer, EmptyOrShortClosePayloadHasZeroCode)
{
    GatewayFrameBuffer frames;
    const auto empty = frames.appendClose({}, 0);
    ASSERT_TRUE(empty.has_value());
    EXPECT_EQ(empty->code, 0);
    EXPECT_TRUE(empty->reason.empty());

    const auto oneByte = frames.appendClose(std::string_view("\x03", 1), 0);
    ASSERT_TRUE(oneByte.has_value());
    EXPECT_EQ(oneByte->code, 0);
    EXPECT_TRUE(oneByte->reason.empty());
}

TEST(GatewayFrameBuffer, OverflowMultiChunkDataTruncatedCloseAndClear)
{
    GatewayFrameBuffer frames;
    bool overflow = false;

    // Multi-chunk single non-continued frame (continued=false, bytesLeft > 0 then 0).
    EXPECT_FALSE(frames.appendData("{\"op\":", false, 2, overflow).has_value());
    EXPECT_FALSE(overflow);
    const auto completed = frames.appendData("1}", false, 0, overflow);
    ASSERT_TRUE(completed.has_value());
    EXPECT_FALSE(overflow);
    EXPECT_EQ(*completed, "{\"op\":1}");

    // Oversized close payload is capped at MaxClosePayload (2-byte code + 123-byte reason).
    std::string longClose;
    longClose.push_back(static_cast<char>(0x0F));
    longClose.push_back(static_cast<char>(0xA0));
    longClose.append(200, 'r');
    const auto truncated = frames.appendClose(longClose, 0);
    ASSERT_TRUE(truncated.has_value());
    EXPECT_EQ(truncated->code, 4000);
    EXPECT_EQ(truncated->reason.size(), GatewayFrameBuffer::MaxClosePayload - 2);

    // clear() resets both partial data and partial close buffers.
    EXPECT_FALSE(frames.appendData("partial-data", true, 0, overflow).has_value());
    EXPECT_FALSE(frames.appendClose(std::string_view("\x03", 1), 1).has_value());
    EXPECT_FALSE(frames.partialMessage().empty());
    frames.clear();
    EXPECT_TRUE(frames.partialMessage().empty());
    const auto freshClose = frames.appendClose(std::string_view("\x03\xE8", 2), 0);
    ASSERT_TRUE(freshClose.has_value());
    EXPECT_EQ(freshClose->code, 1000);

    // Overflow clears partial data and sets overflow=true.
    const std::string big(1024 * 1024, 'x');
    for (std::size_t i = 0; i < 64; ++i) {
        EXPECT_FALSE(frames.appendData(big, true, 0, overflow).has_value());
        EXPECT_FALSE(overflow);
    }
    EXPECT_FALSE(frames.appendData("z", false, 0, overflow).has_value());
    EXPECT_TRUE(overflow);
    EXPECT_TRUE(frames.partialMessage().empty());
}

TEST(GatewayDispatcher, PreservesFifoOrderForNormalEvents)
{
    std::mutex mutex;
    std::vector<int> seen;
    const auto callerThread = std::this_thread::get_id();
    std::atomic<bool> ranOnWorker{true};

    GatewayDispatcher dispatcher([&](GatewayEvent event) {
        if (std::this_thread::get_id() == callerThread)
            ranOnWorker = false;
        const std::lock_guard lock(mutex);
        seen.push_back(event.data["n"].get<int>());
    });
    dispatcher.start();
    for (int i = 1; i <= 20; ++i)
        dispatcher.dispatch({"MESSAGE_CREATE", {{"n", i}}});
    dispatcher.stop(/*drain=*/true);

    EXPECT_TRUE(ranOnWorker.load());
    ASSERT_EQ(seen.size(), 20u);
    for (int i = 0; i < 20; ++i)
        EXPECT_EQ(seen[static_cast<std::size_t>(i)], i + 1);
}

TEST(GatewayDispatcher, InteractionLaneIsNotBlockedBySlowNormalHandler)
{
    std::promise<void> normalStarted;
    std::promise<void> releaseNormal;
    auto releaseFuture = releaseNormal.get_future().share();
    std::promise<std::string> interactionDone;

    GatewayDispatcher dispatcher([&](GatewayEvent event) {
        if (event.type == "MESSAGE_CREATE" && event.data.value("id", "") == "slow") {
            normalStarted.set_value();
            releaseFuture.wait();
        } else if (event.type == "INTERACTION_CREATE") {
            interactionDone.set_value(event.data.value("id", ""));
        }
    });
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
    } releaseGuard{releaseNormal};
    dispatcher.start();

    dispatcher.dispatch({"MESSAGE_CREATE", {{"id", "slow"}}});
    ASSERT_EQ(normalStarted.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);

    // Enqueue another normal event behind the slow one, plus an INTERACTION_CREATE.
    dispatcher.dispatch({"MESSAGE_CREATE", {{"id", "queued"}}});
    dispatcher.dispatch({"INTERACTION_CREATE", {{"id", "slash-1"}}});

    // INTERACTION_CREATE must complete promptly while MESSAGE_CREATE is still blocked.
    auto interactionFuture = interactionDone.get_future();
    ASSERT_EQ(interactionFuture.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    EXPECT_EQ(interactionFuture.get(), "slash-1");

    releaseGuard.release();
    dispatcher.stop(/*drain=*/false);
}

TEST(GatewayDispatcher, CleanShutdownAndExceptionIsolation)
{
    std::promise<void> afterThrow;
    GatewayDispatcher dispatcher([&](GatewayEvent event) {
        if (event.data.value("throw", false))
            throw std::runtime_error("boom");
        if (event.data.value("last", false))
            afterThrow.set_value();
    });
    dispatcher.start();
    dispatcher.dispatch({"MESSAGE_CREATE", {{"throw", true}}});
    dispatcher.dispatch({"MESSAGE_CREATE", {{"last", true}}});
    ASSERT_EQ(afterThrow.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
    dispatcher.stop();
    dispatcher.stop(); // idempotent
}
