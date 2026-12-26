// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Gateway.h"

#include "Discord.h"
#include "Log.h"
#include "TestGuard.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <exception>

#include <curl/curl.h>
#include <poll.h>

namespace Bots {

namespace {

using std::chrono::milliseconds;
using SteadyClock = std::chrono::steady_clock;

/// The longest a poll() waits, so that stop() is seen soon.
constexpr milliseconds PollSlice{1000};
/// Maximum WebSocket frames read per poll slice before running tick() and checking stop.
constexpr int MaxFramesPerSlice = 64;

bool isLifecycleEvent(std::string_view type)
{
    return type == "READY" || type == "RESUMED" || type == "GUILD_CREATE" || type == "GATEWAY_DISCONNECTED"
        || type == "GATEWAY_RECOVERED";
}

struct CurlHandle
{
    CURL* curl = curl_easy_init();
    ~CurlHandle()
    {
        curl_easy_cleanup(curl);
    }
};

bool sendText(CURL* curl, const std::string& text, curl_socket_t socket)
{
    std::size_t offset = 0;
    for (int tries = 0; offset < text.size() && tries < 50; ++tries) {
        std::size_t sent = 0;
        const CURLcode code = curl_ws_send(curl, text.data() + offset, text.size() - offset, &sent, 0, CURLWS_TEXT);
        offset += sent;
        if (code == CURLE_OK && offset >= text.size())
            return true;
        if (code != CURLE_OK && code != CURLE_AGAIN)
            return false;
        pollfd fd{socket, POLLOUT, 0};
        ::poll(&fd, 1, 200);
    }
    return offset >= text.size();
}

} // namespace

CloseFrame GatewayFrameBuffer::parseClose(std::string_view payload)
{
    CloseFrame frame;
    if (payload.size() < 2)
        return frame;
    frame.code = (int(static_cast<unsigned char>(payload[0])) << 8) | int(static_cast<unsigned char>(payload[1]));
    if (payload.size() > 2)
        frame.reason.assign(payload.substr(2));
    return frame;
}

std::optional<CloseFrame> GatewayFrameBuffer::appendClose(std::string_view chunk, std::size_t bytesLeft)
{
    if (m_close.size() < MaxClosePayload) {
        const std::size_t room = MaxClosePayload - m_close.size();
        m_close.append(chunk.data(), std::min(room, chunk.size()));
    }
    if (bytesLeft > 0)
        return std::nullopt;
    CloseFrame frame = parseClose(m_close);
    m_close.clear();
    return frame;
}

std::optional<std::string> GatewayFrameBuffer::appendData(std::string_view chunk, bool continued, std::size_t bytesLeft,
                                                          bool& overflow)
{
    overflow = false;
    if (chunk.size() > MaxMessage || m_message.size() > MaxMessage - chunk.size()) {
        m_message.clear();
        overflow = true;
        return std::nullopt;
    }
    m_message.append(chunk.data(), chunk.size());
    if (bytesLeft == 0 && !continued) {
        std::string done;
        done.swap(m_message);
        return done;
    }
    return std::nullopt;
}

void GatewayFrameBuffer::clear()
{
    m_message.clear();
    m_close.clear();
}

void GatewayDispatcher::Lane::start(const EventHandler& onEvent)
{
    if (thread.joinable())
        return;
    {
        const std::lock_guard lock(mutex);
        stop = false;
        drain = false;
        queue.clear();
    }
    thread = std::thread([this, &onEvent] {
        for (;;) {
            GatewayEvent event;
            {
                std::unique_lock lock(mutex);
                cv.wait(lock, [this] {
                    return stop || !queue.empty();
                });
                if (stop && (!drain || queue.empty()))
                    return;
                event = std::move(queue.front());
                queue.pop_front();
            }
            const std::string type = event.type;
            try {
                if (onEvent)
                    onEvent(std::move(event));
            } catch (const std::exception& error) {
                Log::info("gateway", "{} handler failed: {}", type, error.what());
            } catch (...) {
                Log::info("gateway", "{} handler failed", type);
            }
        }
    });
}

void GatewayDispatcher::Lane::push(GatewayEvent event)
{
    bool dropped = false;
    std::string droppedType;
    {
        const std::lock_guard lock(mutex);
        if (stop)
            return;
        if (queue.size() >= MaxQueue) {
            if (isLifecycleEvent(event.type)) {
                const auto victim = std::find_if(queue.begin(), queue.end(), [](const GatewayEvent& queued) {
                    return !isLifecycleEvent(queued.type);
                });
                if (victim != queue.end()) {
                    droppedType = victim->type;
                    queue.erase(victim);
                } else {
                    droppedType = queue.front().type;
                    queue.pop_front();
                }
                dropped = true;
                queue.push_back(std::move(event));
            } else {
                droppedType = event.type;
                dropped = true;
            }
        } else {
            queue.push_back(std::move(event));
        }
    }
    if (dropped)
        Log::info("gateway", "dispatcher queue full ({}), dropping {}", MaxQueue, droppedType);
    cv.notify_one();
}

void GatewayDispatcher::Lane::requestStop(bool drainRemaining)
{
    {
        const std::lock_guard lock(mutex);
        stop = true;
        drain = drainRemaining;
    }
    cv.notify_all();
}

void GatewayDispatcher::Lane::join()
{
    if (thread.joinable() && thread.get_id() != std::this_thread::get_id())
        thread.join();
    const std::lock_guard lock(mutex);
    if (!drain)
        queue.clear();
}

GatewayDispatcher::GatewayDispatcher(EventHandler onEvent)
    : m_onEvent(std::move(onEvent))
{
}

GatewayDispatcher::~GatewayDispatcher()
{
    stop();
}

void GatewayDispatcher::start()
{
    m_normal.start(m_onEvent);
    m_interactions.start(m_onEvent);
}

void GatewayDispatcher::dispatch(GatewayEvent event)
{
    if (event.type == "INTERACTION_CREATE")
        m_interactions.push(std::move(event));
    else
        m_normal.push(std::move(event));
}

void GatewayDispatcher::stop(bool drain)
{
    m_normal.requestStop(drain);
    m_interactions.requestStop(drain);
    m_normal.join();
    m_interactions.join();
}

Gateway::Gateway(std::string token, std::string name, std::string userAgent, EventHandler onEvent, FatalHandler onFatal)
    : m_token(std::move(token))
    , m_userAgent(std::move(userAgent))
    , m_dispatcher(std::move(onEvent))
    , m_onFatal(std::move(onFatal))
    , m_session(m_token, std::move(name))
{
}

Gateway::~Gateway()
{
    stop();
}

void Gateway::start()
{
    if (m_thread.joinable())
        return;
    m_stop = false;
    m_dispatcher.start();
    m_thread = std::thread([this] {
        run();
    });
}

void Gateway::stop()
{
    m_stop = true;
    if (m_thread.joinable())
        m_thread.join();
    m_dispatcher.stop();
}

std::string Gateway::gatewayUrl(Discord& rest)
{
    const DiscordResult result = rest.gatewayBot();
    if (result.ok() && result.body.is_object() && result.body.contains("url") && result.body["url"].is_string())
        return result.body["url"].get<std::string>();
    if (result.status == 401) {
        m_onFatal("Discord refused the token (401 from GET /gateway/bot)");
        m_stop = true;
    } else {
        Log::info("gateway", "GET /gateway/bot: {} {}", result.status,
                  result.status == 0 ? result.error : result.body.dump());
    }
    return {};
}

void Gateway::run()
{
    Discord rest(m_token, m_userAgent, makeCurlTransport(std::chrono::seconds(15)));
    std::string url;
    milliseconds backoff{1000};
    while (!m_stop) {
        if (url.empty())
            url = gatewayUrl(rest);
        if (m_stop)
            break;
        bool opened = false;
        if (!url.empty())
            opened = connection(m_session.connectUrl(url));
        if (m_session.fatal()) {
            m_onFatal(m_session.fatalReason());
            break;
        }
        milliseconds wait = m_session.reconnectDelay();
        if (!opened || !m_session.ready()) {
            // The network or Discord is out of reach, or the connection never
            // became ready: wait longer each time, and ask for the gateway's
            // address again when none opened.
            wait = std::max(wait, backoff);
            backoff = std::min(backoff * 2, milliseconds(60000));
            if (!opened)
                url.clear();
        } else {
            backoff = milliseconds(1000);
        }
        for (auto waited = milliseconds(0); waited < wait && !m_stop; waited += milliseconds(100))
            std::this_thread::sleep_for(milliseconds(100));
    }
}

bool Gateway::connection(const std::string& url)
{
    if (!urlAllowedUnderTest(url))
        refuseUnderTest("the gateway connection");
    CurlHandle handle;
    CURL* curl = handle.curl;
    if (!curl)
        return false;
    char error[CURL_ERROR_SIZE] = {};
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "wss");
    curl_easy_setopt(curl, CURLOPT_CONNECT_ONLY, 2L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);
    if (const CURLcode code = curl_easy_perform(curl); code != CURLE_OK) {
        Log::info("gateway", "could not connect to {}: {}", url, error[0] ? error : curl_easy_strerror(code));
        return false;
    }
    curl_socket_t socket = CURL_SOCKET_BAD;
    curl_easy_getinfo(curl, CURLINFO_ACTIVESOCKET, &socket);
    if (socket == CURL_SOCKET_BAD)
        return false;

    m_session.connected(SteadyClock::now());
    GatewayFrameBuffer frames;
    std::vector<char> buffer(64 * 1024);
    bool closedByDiscord = false;

    const auto dispatchEvents = [&] {
        for (auto& event : m_session.takeEvents())
            m_dispatcher.dispatch(std::move(event));
    };

    const auto deliver = [&](const std::vector<std::string>& payloads) {
        for (const auto& payload : payloads) {
            if (!sendText(curl, payload, socket))
                return false;
        }
        dispatchEvents();
        return true;
    };

    bool moreBuffered = false;
    while (!m_stop && !m_session.mustReconnect()) {
        if (!moreBuffered) {
            const auto now = SteadyClock::now();
            const auto untilDeadline = std::chrono::duration_cast<milliseconds>(m_session.nextDeadline() - now);
            const int timeout = int(std::clamp(untilDeadline, milliseconds(0), PollSlice).count());
            pollfd fd{socket, POLLIN, 0};
            const int polled = ::poll(&fd, 1, timeout);
            if (polled < 0 && errno != EINTR) {
                m_session.closed(0, std::strerror(errno), SteadyClock::now());
                break;
            }
        }

        // Read frames up to MaxFramesPerSlice so heartbeats and stop() stay responsive.
        bool failed = false;
        int readFrames = 0;
        for (; readFrames < MaxFramesPerSlice && !m_stop && !m_session.mustReconnect(); ++readFrames) {
            std::size_t received = 0;
            const curl_ws_frame* meta = nullptr;
            const CURLcode code = curl_ws_recv(curl, buffer.data(), buffer.size(), &received, &meta);
            if (code == CURLE_AGAIN)
                break;
            if (code != CURLE_OK) {
                m_session.closed(0, curl_easy_strerror(code), SteadyClock::now());
                Log::info("gateway", "the connection ended: {}", curl_easy_strerror(code));
                failed = true;
                break;
            }
            if (!meta)
                continue;
            const std::size_t left = meta->bytesleft > 0 ? static_cast<std::size_t>(meta->bytesleft) : 0u;
            if (meta->flags & CURLWS_CLOSE) {
                const auto close = frames.appendClose({buffer.data(), received}, left);
                if (!close)
                    continue;
                m_session.closed(close->code, close->reason, SteadyClock::now());
                closedByDiscord = true;
                failed = true;
                break;
            }
            if (!(meta->flags & (CURLWS_TEXT | CURLWS_BINARY | CURLWS_CONT)))
                continue; // a PING or PONG, which libcurl answers
            bool overflow = false;
            const auto complete =
                frames.appendData({buffer.data(), received}, (meta->flags & CURLWS_CONT) != 0, left, overflow);
            if (overflow) {
                m_session.closed(0, "message exceeded size limit", SteadyClock::now());
                failed = true;
                break;
            }
            if (complete) {
                const auto payloads = m_session.receive(*complete, SteadyClock::now());
                if (!deliver(payloads)) {
                    m_session.closed(0, {}, SteadyClock::now());
                    failed = true;
                    break;
                }
            }
        }
        moreBuffered = (readFrames == MaxFramesPerSlice && !failed);
        if (failed)
            break;
        if (!deliver(m_session.tick(SteadyClock::now()))) {
            m_session.closed(0, {}, SteadyClock::now());
            break;
        }
    }

    dispatchEvents();
    if (!m_session.reconnectReason().empty())
        Log::info("gateway", "reconnecting: {}", m_session.reconnectReason());
    if (!closedByDiscord) {
        // 4000, not 1000: a normal close would end the session, and the next
        // connection resumes it.
        const unsigned char code[2] = {0x0f, 0xa0};
        std::size_t sent = 0;
        curl_ws_send(curl, code, sizeof code, &sent, 0, CURLWS_CLOSE);
    }
    return true;
}

} // namespace Bots
