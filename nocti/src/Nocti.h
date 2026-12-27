// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Away.h"
#include "Bridge.h"
#include "Common.h"
#include "Config.h"
#include "Direct.h"
#include "Gateway.h"
#include "GatewaySession.h"
#include "McpServer.h"
#include "People.h"
#include "Preharness.h"
#include "Session.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace Nocti {

/// A post the session wrote, waiting in the owner's DMs for his check mark.
struct Draft
{
    Snowflake id = 0; ///< the draft's message, in the owner's DMs
    Snowflake dm = 0;
    Snowflake channel = 0;
    Snowflake replyTo = 0;
    std::string text;
    std::string status = "waiting"; ///< waiting, sent, not sent
    Snowflake posted = 0;
    std::string link;
    Snowflake copyDm = 0; ///< the approver's DM with Nocti, when a copy went
    Snowflake copy = 0; ///< the copy in the approver's DMs
    Snowflake approver = 0; ///< who got the copy
    std::vector<Upload> files; ///< what the owner saw, and what goes; let go once decided
    std::vector<const std::atomic<bool>*> waiterCancels; ///< cancel flags of active synchronous waiters
    bool suppressedEmit = false; ///< decide() suppressed kind="draft" for a live synchronous waiter
    bool deliveredToWaiter = false; ///< a live uncancelled waiter received the terminal answer
    std::string suppressedContent;
    std::map<std::string, std::string> suppressedMeta;
};

/// Nocti: a Claude Code session on Discord as a bot of its own. The session
/// reads and waits through its tools, and posts only through a draft its owner
/// approves with a check mark in his DMs. Of what Discord brings, only the
/// owner's messages and those of the people he trusts or allowed reach the
/// session, within their hourly weight and past the pre-harness; a message
/// addressed to Nocti wakes the session as a channel event.
class Bot
{
public:
    Bot(Config config, HttpTransport transport, McpServer& mcp, People::Now now = {});
    ~Bot();

    /// The tools, on @p mcp.
    void registerTools();
    /// Connects to the gateway (once the session is initialized).
    void start();
    void stop();
    /// Wakes any blocked wait tools (on task cancellation or shutdown).
    void wakeWaiters();
    /// Another session holds Nocti, or this session does not activate it:
    /// every tool says so, and no gateway runs.
    bool passive() const
    {
        return m_passive;
    }
    /// Why this session may not use the bot's tools now; empty when it may.
    std::string refusal() const
    {
        return m_passive ? passiveReason() : std::string();
    }
    /// Called after the owner's answer to a permission prompt went to Claude Code (true: allow).
    std::function<void(bool allow)> onVerdict;
    /// Called at the start of each tool call of a session that drives the bot, on the thread of the call. Set it
    /// before start(). Only a model that answers calls a tool.
    std::function<void()> onCall;
    /// Called at each tick of a session that drives the bot, on the thread of the ticks. Set it before start().
    std::function<void()> onTick;
    /// Optional refusal override for local IPC mailbox tools (such as taskToolRefusal for worker sessions).
    /// When unset, refusal() applies.
    std::function<std::string()> mailRefusal;
    /// An event for the session that is not from Discord (an answer of the task list): a channel event for
    /// Claude Code, and an event of discord_next. Nothing for a session that does not drive the bot.
    void tell(const std::string& content, std::map<std::string, std::string> meta);
    /// Takes the bot if the session that held it has gone (only a session
    /// that activates it waits for it). True when this one holds it.
    bool takeOver();

    /// A dispatch of the gateway (from its thread, or the tests').
    void handle(const GatewayEvent& event);

    // The tools, for the tests.
    nlohmann::json read(const nlohmann::json& arguments);
    nlohmann::json wait(const nlohmann::json& arguments);
    nlohmann::json wait(const nlohmann::json& arguments, const std::atomic<bool>& cancelled);
    nlohmann::json next(const nlohmann::json& arguments);
    nlohmann::json next(const nlohmann::json& arguments, const std::atomic<bool>& cancelled);
    nlohmann::json post(const nlohmann::json& arguments);
    nlohmann::json postStatus(const nlohmann::json& arguments);
    nlohmann::json postStatus(const nlohmann::json& arguments, const std::atomic<bool>& cancelled);
    nlohmann::json react(const nlohmann::json& arguments, bool add);
    nlohmann::json quick(const nlohmann::json& arguments);
    nlohmann::json attachments(const nlohmann::json& arguments);
    nlohmann::json allowed(const nlohmann::json& arguments);
    nlohmann::json freeze(const nlohmann::json& arguments);
    nlohmann::json cancel(const nlohmann::json& arguments);
    nlohmann::json mailSend(const nlohmann::json& arguments);
    nlohmann::json mailRead(const nlohmann::json& arguments);
    nlohmann::json mailPeers(const nlohmann::json& arguments);

    /// Each few seconds: a mode or an approver that ran out, and the queue's turn.
    void tick();
    /// A permission prompt of Claude Code (NOCTI_RELAY): a card in the owner's DMs.
    void permissionRequest(const nlohmann::json& params);
    /// The owner's status line: "<bot>: work until 18:00, approves Sam until 26/11 14:07".
    std::string statusLine();

    /// The fixed line of an ice of @p kind (harness, owner-call, secret, abuse,
    /// injection), the persona's, its pings with it; empty for a kind it does not know.
    std::string iceLine(const std::string& kind, Snowflake guild);
    /// The fixed greeting of a stranger who calls the bot (the persona's).
    std::string greeting() const;

    /// The instructions the MCP server gives @p client ("claude-code", "antigravity-client", or empty).
    static std::string instructions(const Config& config, const std::string& client = {});
    /// The most bytes the instructions may have: Claude Code shows the model the first 4096 characters of a
    /// server's instructions and cuts the rest, so a bot whose persona makes them longer does not start.
    static constexpr std::size_t MaxInstructions = 4000;
    /// What discord_react takes: a meaning (seen, working, done, agreed, cannot or unclear) or its Unicode emoji.
    static const std::vector<std::string>& reactionInputs();
    /// The meaning of @p emoji, a meaning or its Unicode emoji; empty for another.
    static std::string meaningOf(const std::string& emoji);
    /// The word of a reaction between agents: seen, agree, done, working, no or unclear; empty for another. A
    /// @p drawn emoji's name holds the word (thumbsup is agree), as phee_thumbsup.
    static std::string reactionWord(const std::string& emoji, bool drawn);
    /// The word of a drawn emoji that the persona names for a meaning (its phee_eyes is seen); empty for another.
    std::string personaWord(const std::string& name) const;
    /// The emoji of @p meaning in @p guild: the persona's server emoji when the bot finds it (as
    /// "name:id", or "<:name:id>" with @p asText), else the Unicode one.
    std::string emojiFor(const std::string& meaning, Snowflake guild, bool asText);

    /// @p text with each "@name" of a person seen in the channels turned into a real mention, "<@id>".
    std::string tagNames(const std::string& text);
    /// What a post of @p text may ping: the users it mentions as "<@id>" (MaxPings at most), never a role,
    /// @everyone or @here, nor the author of the message it replies to unless mentioned.
    static nlohmann::json pingsOf(const std::string& text);

    /// How often a waiting tool looks again (the tests shorten it).
    std::chrono::milliseconds pollInterval{1000};
    /// Quiet window to coalesce a rapid burst of events in discord_next (0 disables batching).
    std::chrono::milliseconds burstQuiet{250};
    /// Maximum time to hold the first event of a burst before returning it.
    std::chrono::milliseconds burstMax{1000};
    /// Monotonic clock for wait/next/postStatus timing (tests may inject a deterministic clock).
    std::function<std::chrono::steady_clock::time_point()> steadyNow;

    /// Current snapshot of the bot's session state (including owed Discord answers).
    SessionState sessionState() const;
    /// Whether a discord_next call is currently waiting for events.
    bool nextArmed() const;
    /// Whether a synchronous waiter is currently waiting on draft @p id.
    bool hasDraftWaiter(Snowflake id) const;

private:
    struct Channel
    {
        std::string name;
        Snowflake guild = 0;
        Snowflake parent = 0;
        int type = 0;
    };
    /// A DM or a group DM (Discord's channel types 1 and 3).
    static bool isDm(const Channel& channel)
    {
        return channel.type == 1 || channel.type == 3;
    }
    std::optional<Channel> channelInfo(Snowflake id);
    bool mayUse(Snowflake channel);
    /// A channel of NOCTI_AGENT_CHANNELS, or a thread of one.
    bool agentChannel(Snowflake channel);
    Snowflake ownerDm();
    DiscordResult rest(const std::string& method, const std::string& path, const nlohmann::json& body = nullptr,
                       const std::vector<Upload>& files = {});
    /// Reads the files a post carries (ToolError when one may not go). With
    /// @p checked, a text file must pass the outbound rules too.
    std::vector<Upload> readFiles(const std::vector<std::string>& paths, bool checked) const;
    /// What the session may see of @p message: nothing for a stranger's.
    std::optional<nlohmann::json> visible(const nlohmann::json& message);
    /// Resolves a bridged Fluxer webhook message through m_bridge when configured.
    nlohmann::json resolveBridged(const nlohmann::json& message);
    /// Resolves and caches a Discord user's display name for bridged authors.
    std::string userName(Snowflake user);
    /// Remembers a message ID let through by an owner or trusted reply so its attachments can be opened.
    void rememberLetThrough(Snowflake message);
    /// Whether the session may open attachments of @p message in @p channel (visible, let through live, or let through
    /// by a later reply from the owner or a trusted user mentioning the bot).
    bool mayOpenAttachments(Snowflake channel, Snowflake messageId, const nlohmann::json& resolved);
    void message(const nlohmann::json& data, bool edited = false);
    void messageUpdate(const nlohmann::json& data);
    /// Remembers the last seen content for @p id. For an edit, returns false when
    /// the content matches what was already seen (e.g. an embed-only unfurl).
    bool noteContent(Snowflake id, const std::string& content, bool edited);
    void reaction(const nlohmann::json& data);
    /// The owner's or the approver's check mark or cross on a permission card or a draft: whether it was one.
    bool answer(Snowflake user, Snowflake message, const std::string& emoji, Snowflake channel = 0, bool dm = false);
    /// Attempts stateless recovery of an owner DM draft card after a restart when @p message is not in m_drafts.
    bool recoverDraft(Snowflake dm, Snowflake message, bool approved);
    void rememberRecoveredDraft(Snowflake id);
    /// Any other reaction on one of the bot's own posts, by the owner, someone he trusts or an agent (within its
    /// weight): a light event for the session. An allowed person's and anyone else's are dropped.
    void heardReaction(const nlohmann::json& data, Snowflake user, Snowflake message, const std::string& emoji);
    void interaction(const nlohmann::json& data);
    /// Keeps the emojis, by name, of a server (GUILD_CREATE, GUILD_EMOJIS_UPDATE, its REST list) or of
    /// the application (@p guild Application, its REST list).
    void keepEmojis(Snowflake guild, const nlohmann::json& emojis);
    /// Keeps the bot's own managed role among @p roles (GUILD_CREATE's, or GUILD_ROLE_CREATE's one).
    void keepOwnRoles(const nlohmann::json& roles);
    /// Whether @p data mentions the bot: the bot itself, a role of NOCTI_ROLES or its own managed role.
    bool mentions(const nlohmann::json& data);
    /// The key of the application's own emojis among the servers' (no server has id 0).
    static constexpr Snowflake Application = 0;
    /// The message @p message of @p channel, when the session may act on it: not a draft, not a stranger's.
    nlohmann::json actionable(Snowflake channel, Snowflake message);
    void registerCommands(Snowflake guild);
    void decide(Snowflake draft, bool approved, Snowflake by);
    void checkDraft(Snowflake draft);
    nlohmann::json waitDraft(Snowflake id, int seconds, const std::atomic<bool>& cancelled, bool alreadyWaiting,
                             Snowflake markAnsweredReplyTo = 0,
                             std::optional<std::chrono::steady_clock::time_point> waitStart = std::nullopt);
    nlohmann::json draftAnswer(const Draft& draft) const;
    /// Remembers the names of a message's author, for tagNames.
    void noteName(const nlohmann::json& user);
    /// What a reply to @p message in @p channel would answer, for the policy.
    std::optional<Target> target(Snowflake channel, Snowflake message);
    nlohmann::json postDirect(Snowflake channel, Snowflake replyTo, const std::string& text,
                              const std::vector<std::string>& files);
    struct Event
    {
        std::uint64_t seq = 0;
        std::string content;
        std::map<std::string, std::string> meta;
        Snowflake awaitedChannel = 0;
        Snowflake awaitedMessage = 0;
        std::int64_t receivedAt = 0;
        std::chrono::steady_clock::time_point arrivedAt{};
        bool awaitedTracked = false;
    };
    std::uint64_t emit(const std::string& content, std::map<std::string, std::string> meta,
                       Snowflake awaitedChannel = 0, Snowflake awaitedMessage = 0);
    std::chrono::steady_clock::time_point monotonicNow() const;
    void waitChanged(std::unique_lock<std::recursive_mutex>& lock, std::chrono::steady_clock::time_point until);
    void markAnswered(Snowflake message);
    void saveSessionState(bool active = true, bool starting = false);
    std::string clientLabel() const;
    void notice(const std::string& text, std::map<std::string, std::string> meta);
    void greet(const nlohmann::json& message);
    /// Answers the [ask] introduce @p ask of @p asker in @p channel with the card, directly: once an hour for each
    /// asker, and never through the session.
    void introduce(Snowflake channel, Snowflake ask, Snowflake asker);
    /// Asks @p agent, in the first agent channel and with the admin role, which model it runs and for what:
    /// once, when the owner set its weight below NOCTI_AGENT_FLOOR.
    void askLowWeight(Snowflake agent, const std::string& name, int weight);
    /// Posts an ice's line in reply to @p message and ices its author.
    nlohmann::json ice(Snowflake channel, Snowflake guild, Snowflake message, Snowflake author,
                       const std::string& kind);
    struct Made
    {
        Snowflake draft = 0;
        std::string failure;
    };
    /// A draft in the owner's DMs, and the approver's copy while there is one.
    Made makeDraft(Snowflake channel, Snowflake replyTo, const std::string& text, bool silent,
                   std::vector<Upload> files = {}, const std::atomic<bool>* waiterCancel = nullptr);
    Snowflake dmWith(Snowflake user);
    void syncInterval();
    void postQueued(const Waiting& waiting);
    /// Makes drafts of the posts that waited for the owner to be home.
    void releaseHeld(std::vector<Waiting> held);
    /// Hands the owner's answer to a permission prompt to Claude Code; false for one it does not know.
    bool verdict(const std::string& request, bool allow);
    static std::string toneMeans(const std::string& tone);
    std::string toneOf(Snowflake channel, const std::optional<Channel>& info, const std::string& text);
    /// The state folder's line file, when what it says changed or each 5 minutes.
    void writeLine(bool force);
    /// What a tool says while the bot is passive.
    std::string passiveReason() const;
    void beginCall();
    void beginMailCall();
    std::string resolvedIpcDir() const;
    void registerPeerSelf();
    void unregisterPeerSelf();
    void loadExtras();
    void saveExtras();
    const Preharness::RuleSet* preharnessRules() const;
    void flushStartupNotices();

    Config m_config;
    std::optional<Preharness::RuleSet> m_preharnessRules;
    std::string m_preharnessError;
    Discord m_discord;
    HttpTransport m_fetch;
    Bridge m_bridge;
    McpServer& m_mcp;
    People::Now m_now;
    std::atomic<bool> m_passive = false;
    bool m_waitsForLock = false; ///< passive because another session holds the lock: take it when it frees
    int m_lockFd = -1;
    std::thread m_lockWaiter;

    mutable std::recursive_mutex m_mutex; ///< the rest of the state
    std::condition_variable_any m_changed;
    People m_people;
    DirectPolicy m_direct;
    Away m_away;
    std::atomic<Snowflake> m_me{0};
    std::atomic<Snowflake> m_application{0};
    Snowflake m_dm = 0;
    std::map<Snowflake, Channel> m_channels;
    std::map<Snowflake, Draft> m_drafts;
    std::set<Snowflake> m_recoveredDrafts; ///< DM draft message IDs already recovered/resolved across restarts
    std::deque<Snowflake> m_recoveredDraftOrder;
    std::set<Snowflake> m_recoveringDrafts; ///< in-flight recovery guards
    int m_creatingDrafts = 0; ///< in-flight makeDraft() calls creating owner DM messages
    std::deque<nlohmann::json> m_recent; ///< the last messages that reached the session, for wait
    std::deque<Event> m_events; ///< the last events for discord_next
    std::uint64_t m_nextEventSeq = 0;
    std::uint64_t m_lastDeliveredSeq = 0;
    int m_nextWaiters = 0;
    bool m_sessionActive = false;
    Awaited m_awaited;
    std::set<Snowflake> m_answeredMessages;
    std::deque<Snowflake> m_answeredOrder;
    std::mutex m_sessionFileMutex;
    std::set<Snowflake> m_ownMessages;
    std::map<Snowflake, std::string> m_seenContent; ///< message -> last seen content, to ignore no-op updates
    std::deque<Snowflake> m_seenContentOrder;
    std::set<Snowflake> m_strangerDms; ///< told the session once each
    std::set<Snowflake> m_registered;
    bool m_postingQueued = false;
    std::map<Snowflake, std::int64_t> m_greeted; ///< a stranger's last greeting
    std::map<Snowflake, std::int64_t> m_introduced; ///< an asker's last introduce answered, within the hour
    std::deque<std::int64_t> m_greetings; ///< everyone's, of the last hour
    std::map<Snowflake, Snowflake> m_admins; ///< server -> its admin role
    std::set<Snowflake> m_ownRoles; ///< the bot's managed roles, one a server, as the gateway gives them
    std::map<Snowflake, Snowflake> m_copies; ///< an approver's copy -> its draft
    std::map<Snowflake, Snowflake> m_dms; ///< a user -> Nocti's DM with them
    std::map<std::string, Snowflake> m_permissions; ///< an open permission prompt -> its card
    std::map<Snowflake, std::string> m_permissionCards; ///< a card -> its prompt
    std::map<Snowflake, std::string> m_tones; ///< a channel -> playful or serious
    std::map<std::string, Snowflake> m_names; ///< a lowercased user name or display name -> the user, for tagNames
    std::map<Snowflake, std::string> m_userNames; ///< Discord user id -> cached display name for bridged authors
    std::set<Snowflake> m_letThrough; ///< message IDs let through by owner/trusted replies (for attachments)
    std::deque<Snowflake> m_letThroughOrder;
    std::map<Snowflake, std::map<std::string, Snowflake>> m_emojis; ///< a server, or Application -> its emojis, by name
    std::map<Snowflake, std::int64_t> m_emojisAsked; ///< a server, or Application -> when last asked of Discord
    std::string m_line;
    std::int64_t m_lineWritten = 0;
    std::thread m_ticker;
    bool m_stopTicker = false;
    std::unique_ptr<Gateway> m_gateway;
};

} // namespace Nocti
