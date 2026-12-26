// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "GatewaySession.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace Bots {

class Discord;

/// A decoded WebSocket CLOSE frame payload: its 16-bit code (0 when none)
/// and optional UTF-8 reason text.
struct CloseFrame
{
    int code = 0;
    std::string reason;
};

/// Reassembles WebSocket frames from libcurl into complete messages and CLOSE
/// payloads. Keeps CLOSE frames in a buffer of their own so a close frame
/// arriving mid-fragment never corrupts a fragmented text message or loses its
/// close code and reason.
class GatewayFrameBuffer
{
public:
    /// A message of the gateway past this is no message of Discord's.
    static constexpr std::size_t MaxMessage = std::size_t(64) << 20;
    /// RFC 6455 control frame payload limit (2-byte code + up to 123-byte reason).
    static constexpr std::size_t MaxClosePayload = 125;

    static CloseFrame parseClose(std::string_view payload);

    /// Appends bytes of a CURLWS_CLOSE frame. Returns the parsed CloseFrame
    /// once @p bytesLeft is 0 and clears the close buffer.
    std::optional<CloseFrame> appendClose(std::string_view chunk, std::size_t bytesLeft);

    /// Appends bytes of a CURLWS_TEXT, CURLWS_BINARY or CURLWS_CONT frame.
    /// Sets @p overflow when the message exceeds MaxMessage. Returns the
    /// complete message once @p bytesLeft is 0 and @p continued is false.
    std::optional<std::string> appendData(std::string_view chunk, bool continued, std::size_t bytesLeft,
                                          bool& overflow);

    std::string_view partialMessage() const
    {
        return m_message;
    }
    void clear();

private:
    std::string m_message;
    std::string m_close;
};

/// Dispatches gateway events off the WebSocket I/O thread onto two worker
/// lanes: a FIFO lane for normal events and a dedicated lane for
/// INTERACTION_CREATE so slow handlers or REST calls never stall WebSocket
/// heartbeats or miss Discord's 3-second slash-command deadline.
class GatewayDispatcher
{
public:
    using EventHandler = std::function<void(GatewayEvent)>;
    static constexpr std::size_t MaxQueue = 4096;

    explicit GatewayDispatcher(EventHandler onEvent);
    ~GatewayDispatcher();
    GatewayDispatcher(const GatewayDispatcher&) = delete;
    GatewayDispatcher& operator=(const GatewayDispatcher&) = delete;

    void start();
    void dispatch(GatewayEvent event);
    /// Stops both worker lanes and joins their threads. When @p drain is true,
    /// finishes already-queued events before exiting.
    void stop(bool drain = false);

private:
    struct Lane
    {
        std::mutex mutex;
        std::condition_variable cv;
        std::deque<GatewayEvent> queue;
        bool stop = false;
        bool drain = false;
        std::thread thread;

        void start(const EventHandler& onEvent);
        void push(GatewayEvent event);
        void requestStop(bool drainRemaining);
        void join();
    };

    EventHandler m_onEvent;
    Lane m_normal;
    Lane m_interactions;
};

/// The gateway's connection, on a thread of its own so that a slow REST call
/// of the bot never delays a heartbeat. It connects through libcurl's
/// WebSocket support, connects again (resuming when it can) whenever the
/// session says so, and hands each dispatch to @p onEvent through a decoupled
/// worker dispatcher (FIFO normal lane plus dedicated INTERACTION_CREATE lane).
class Gateway
{
public:
    using EventHandler = std::function<void(GatewayEvent)>;
    /// Called once when Discord refuses the bot for good.
    using FatalHandler = std::function<void(const std::string&)>;

    /// @p name: the bot's; @p userAgent: as Discord's.
    Gateway(std::string token, std::string name, std::string userAgent, EventHandler onEvent, FatalHandler onFatal);
    ~Gateway();
    Gateway(const Gateway&) = delete;
    Gateway& operator=(const Gateway&) = delete;

    /// The intents to ask for (GatewaySession::Intents unless set): before start().
    void setIntents(int intents)
    {
        m_session.setIntents(intents);
    }
    void start();
    void stop();

private:
    void run();
    /// One connection, from open to close. False when it could not open.
    bool connection(const std::string& url);
    std::string gatewayUrl(Discord& rest);

    std::string m_token;
    std::string m_userAgent;
    GatewayDispatcher m_dispatcher;
    FatalHandler m_onFatal;
    GatewaySession m_session;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

} // namespace Bots
