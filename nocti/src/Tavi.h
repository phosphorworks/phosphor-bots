// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Bridge.h"
#include "Config.h"
#include "Discord.h"
#include "Fleet.h"
#include "Gateway.h"
#include "RepoNames.h"
#include "Route.h"
#include "Status.h"
#include "Tasks.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace Nocti {

/// The router: a bot of the program that runs as a daemon (`nocti --bot ID --daemon`) with no AI session. It
/// reads each message of the owner in the channels that it watches, decides where the message goes
/// (Route.h), writes a new task to the shared task list, and mentions the chosen bot in the agent channel.
///
/// It posts only fixed lines of its persona: a hand-off, a task that waits, a suggestion inside a thread, and
/// the list of the messages that came while it was down. It writes no text of its own, so it has no drafts.
/// A reply to a worker bot and a mention of one go to that bot, and the router does nothing with them.
class Tavi
{
public:
    /// What the router reads and starts. The tests give their own.
    struct Sources
    {
        Bots::HttpTransport discord; ///< Discord's REST API, for the worker thread
        /// Discord's REST API for the slash-command handler, with a 5 s timeout so answers meet Discord's
        /// 3-second deadline. None: `discord`, as in the tests.
        Bots::HttpTransport commandDiscord;
        RouteModel model; ///< the local model
        std::shared_ptr<TaskList> tasks;
        CommandRunner run; ///< starts workspace/tools/change
        std::function<bool(const std::string& path)> locked = flockHeld; ///< a worker bot's lock file
        std::function<std::int64_t()> now; ///< none: the clock
        Fleet* fleet = nullptr; ///< Agent Fleet reads the list again after a write
        std::string root; ///< the folder that holds the repositories; empty: the setting work-root of the list
    };

    Tavi(Config config, Sources sources);
    ~Tavi();
    Tavi(const Tavi&) = delete;
    Tavi& operator=(const Tavi&) = delete;

    /// Why the settings cannot run a router; empty when they can.
    static std::string refusal(const Config& config);

    /// Takes the lock of the bot (<state>/<bot>.lock). False when another process holds it.
    bool lock();
    /// Connects to the gateway and starts the worker thread.
    void start();
    void stop();
    /// Discord refused the bot for good (a wrong token, an intent that is off): the daemon ends with an error.
    bool failed() const
    {
        return m_failed;
    }

    /// A dispatch of the gateway. The gateway thread only answers the slash command and keeps the queue, so a
    /// slow step (the model, a worktree, a post) never delays a heartbeat. The worker thread does the rest.
    /// Before start(), as in the tests, the caller's thread does it at once.
    void handle(const Bots::GatewayEvent& event);
    /// Each 30 seconds: gives the open tasks that wait for a bot to a bot that is free now, and takes back a
    /// task that its bot did not claim in 10 minutes.
    void tick();

    /// The text of `/COMMAND tasks`: each bot with its account, task, directory, pull requests and cooldown,
    /// then the open tasks and the counts. @p status is gatherStatus(). At most 1,900 bytes.
    static std::string tasksView(const nlohmann::json& status, std::int64_t now);

private:
    struct ChannelInfo
    {
        Bots::Snowflake guild = 0;
        Bots::Snowflake parent = 0;
        int type = 0;
    };
    struct Suggestion
    {
        Bots::Snowflake channel = 0;
        Bots::Snowflake message = 0; ///< the owner's message
        Bots::Snowflake guild = 0;
        std::string size;
        std::string request;
        double probability = 0;
    };

    std::int64_t now() const;
    /// The folder of the repositories, and their names read again from it.
    std::string root();
    void process(const Bots::GatewayEvent& event);
    void drain();
    void keepChannels(const nlohmann::json& list, Bots::Snowflake guild);
    void keepRoles(const nlohmann::json& roles);
    std::optional<ChannelInfo> channelInfo(Bots::Snowflake id);
    /// Whether the router reads @p channel: a channel of NOCTI_CHANNELS or a thread of one (every channel of
    /// a server when the list is empty), and never an agent channel.
    bool watched(Bots::Snowflake channel, const ChannelInfo& info) const;
    /// The worker bot whose message @p data replies to, and the one that it mentions.
    std::string replyBot(const nlohmann::json& data) const;
    std::string mentionBot(const nlohmann::json& data) const;
    void message(const nlohmann::json& data);
    /// Routes the owner's message @p id of a channel that the router watches.
    void route(const nlohmann::json& data, Bots::Snowflake channel, Bots::Snowflake id, Bots::Snowflake guild,
               const ChannelInfo& info);
    void reaction(const nlohmann::json& data);
    void interaction(const nlohmann::json& data);
    void registerCommand(Bots::Snowflake guild);
    /// After READY, when the servers came: the owner's messages since the last one that the router saw in
    /// each channel, as one notice.
    void reportMissed();
    Task openTask(const std::string& request, const std::string& size, const std::string& step,
                  std::optional<double> probability, const std::string& origin);
    /// Gives @p task to a bot that is free, makes its directory, and posts the hand-off. A task that no bot
    /// can take keeps its reason, and the agent channel gets one line when the reason changes.
    void assign(const Task& task);
    /// The same for the task of a message that was just routed.
    void assignNew(const Task& task);
    std::string line(const std::string& name, std::map<std::string, std::string> values) const;
    /// Posts @p text in @p channel. Only the users of @p pings get a ping.
    Bots::DiscordResult post(Bots::Snowflake channel, const std::string& text,
                             const std::vector<Bots::Snowflake>& pings, Bots::Snowflake replyTo = 0);
    /// The same with a nonce: Discord keeps two posts with one nonce as one message.
    Bots::DiscordResult post(Bots::Snowflake channel, const std::string& text,
                             const std::vector<Bots::Snowflake>& pings, Bots::Snowflake replyTo,
                             const std::string& nonce);
    static std::string link(Bots::Snowflake guild, Bots::Snowflake channel, Bots::Snowflake message);
    void wrote();
    void load();
    void save();
    /// <state>/router.json: the model, the start time, the count of messages, of answers of the model and of
    /// hand-offs, and the median time of the last 50 answers of the model. A view reads it.
    void writeState();

    Config m_config;
    Sources m_sources;
    Bots::Discord m_discord; ///< for the worker thread
    Bots::Discord m_commandDiscord; ///< for the gateway thread: the slash command and its answers
    Bridge m_bridge;
    Bots::RepoNames m_repos;
    int m_lockFd = -1;

    std::mutex m_queueMutex;
    std::condition_variable m_queueChanged;
    std::deque<Bots::GatewayEvent> m_queue;
    bool m_stop = false;
    bool m_running = false; ///< the worker thread takes the queue
    std::atomic<bool> m_failed{false};
    std::thread m_worker;
    std::unique_ptr<Bots::Gateway> m_gateway;
    std::atomic<Bots::Snowflake> m_me{0};
    std::atomic<Bots::Snowflake> m_application{0};
    std::atomic<std::int64_t> m_upSince{0}; ///< the time of the last READY, in milliseconds

    std::recursive_mutex m_mutex; ///< the state below: the worker thread, or the tests
    bool m_missedPending = false;
    bool m_modelDown = false; ///< the agent channel heard that the model gives no answer
    int m_guildsExpected = 0;
    int m_missedTries = 0; ///< the reads of the missed messages that failed since READY
    int m_missedWait = 0; ///< the ticks that the list of the missed messages still waits for the servers
    /// The notice of a model that gives no answer can be open. True at the start: the process before this
    /// one can have left it.
    bool m_modelNotice = true;
    bool m_opened = false; ///< the route of the message at hand opened its task
    /// The messages that came while the list of the missed ones waits, each with its channel.
    std::map<Bots::Snowflake, Bots::Snowflake> m_live;
    struct Unrouted
    {
        Bots::Snowflake channel = 0;
        Bots::Snowflake message = 0;
        Bots::Snowflake guild = 0;
    };
    std::deque<Unrouted> m_unrouted; ///< the messages whose route failed, for the next list of the missed ones
    std::map<std::int64_t, std::int64_t> m_worktreeRetry; ///< a task whose worktree was not made -> the next try
    std::map<std::int64_t, std::int64_t> m_postRetry; ///< a task whose hand-off line did not post -> the next try
    std::map<Bots::Snowflake, ChannelInfo> m_channels;
    std::map<Bots::Snowflake, std::string> m_botRoles; ///< the managed role of a worker bot -> the bot
    std::map<Bots::Snowflake, bool> m_registered; ///< the servers that have the command
    std::map<Bots::Snowflake, std::pair<Bots::Snowflake, Bots::Snowflake>> m_seen; ///< channel -> (message, guild)
    std::map<Bots::Snowflake, Suggestion> m_suggestions; ///< the router's suggestion -> what it suggests
    std::int64_t m_since = 0;
    std::int64_t m_slotsWatched = 0; ///< the time of the last pass of the slot watcher
    std::int64_t m_messages = 0; ///< the owner's messages that it read
    std::int64_t m_modelAnswers = 0;
    std::int64_t m_handed = 0;
    std::deque<double> m_modelTimes; ///< the seconds of the last answers of the model
};

/// `nocti --bot ID --daemon`: runs the router until SIGINT or SIGTERM. Returns the exit status: 0 after a
/// signal, 2 when a new start does not help (a setting that the router needs is missing, another process
/// holds the lock, Discord refused the bot), and 1 for another error.
int runDaemon(Config config);

} // namespace Nocti
