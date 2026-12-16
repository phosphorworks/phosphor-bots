// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Http.h"
#include "RepoNames.h"
#include "Usage.h"

#include <cstdint>
#include <functional>
#include <iosfwd>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace Nocti {

/// What the local model says of one message: followup, small or big, with the probability of that label
/// among the three.
struct RouteAnswer
{
    std::string label;
    double probability = 0;
    std::map<std::string, double> probabilities; ///< followup, small and big; they add up to 1
    double mass = 0; ///< how much of the first token's probability the three letters have
};

/// The model: the replied message (empty when the message is no reply) and the owner's message. Nothing
/// when the model gave no answer.
using RouteModel = std::function<std::optional<RouteAnswer>(const std::string& parent, const std::string& text)>;

/// The system prompt that the model was tuned with. The model has no system prompt of its own.
const std::string& routeSystemPrompt();
/// The user turn: the first 600 characters of @p parent, then @p text.
std::string routeUserText(const std::string& parent, const std::string& text);
/// The raw ChatML prompt, which ends in an assistant turn with an empty think block.
std::string routePrompt(const std::string& parent, const std::string& text);
/// The body of the request to /api/generate of Ollama: the raw prompt, temperature 0, one token, and the 20
/// most probable first tokens with their log probabilities.
nlohmann::json routeRequest(const std::string& model, const std::string& parent, const std::string& text);
/// The answer of /api/generate read as probabilities of the letters A, B and C. Nothing when the answer has
/// no log probabilities or none of the three letters.
std::optional<RouteAnswer> parseRouteAnswer(const nlohmann::json& answer);
/// @p url as the address of a model server on this computer, without a slash at its end: http://127.0.0.1,
/// http://localhost or http://[::1], then a port if it has one, and no path. Nothing for another address: the
/// owner's messages go to this server, so they do not leave the computer.
std::optional<std::string> localModelUrl(std::string url);
/// The model behind Ollama at @p url.
RouteModel ollamaRouteModel(Bots::HttpTransport transport, std::string url, std::string model);

/// A message as the route sees it.
struct RouteInput
{
    std::string text;
    std::string parent; ///< the text of the message that it replies to
    std::string replyBot; ///< the worker bot whose message it replies to
    std::string mentionBot; ///< the worker bot that it mentions
    bool thread = false; ///< it is in a thread
};

/// Where a message goes.
struct RouteDecision
{
    enum class Kind {
        Bot, ///< a reply or a mention: it goes to that bot, and the bot opens its own task
        None, ///< a followup or a comment: no task
        Task, ///< a new task of `size`
        Suggest, ///< inside a thread: the model sees a new task, and the owner confirms it
        Unknown, ///< the model gave no answer: the task stays open with a notice
    };
    Kind kind = Kind::None;
    std::string step; ///< what decided: reply, mention, word, rule or model
    std::string bot; ///< for Kind::Bot
    std::string size; ///< big or small, for Task and Suggest
    std::string request; ///< the text of the task: the message without its word
    std::optional<double> probability; ///< of the model's answer
    std::vector<std::string> repos; ///< the repositories that the message names
};

/// The repositories that @p text names, each once, in the order of the text.
std::vector<std::string> namedRepos(const std::string& text, const Bots::RepoNames& repos);

/// The steps of the route, in order: a reply or a mention (the model does not see these), a word (`big:`,
/// `small:`), a rule (`design:`, or more than one repository), then the model. Inside a thread, the model
/// only suggests.
RouteDecision decideRoute(const RouteInput& input, const Bots::RepoNames& repos, const RouteModel& model);

/// A worker bot as the pick sees it.
struct BotState
{
    std::string bot;
    std::string agent; ///< claude or agy
    bool session = false; ///< a session holds its lock
    bool hasTask = false; ///< a task that is not ended is its own
    bool cooling = false;
    Usage usage;
};

struct Pick
{
    std::string bot; ///< empty: no bot can take it now
    std::string reason; ///< why none can, for the task and the notice
    bool usageStop = false; ///< every bot of the kind is at the usage stop
};

/// The bot of the kind @p agent that takes a new task: its session holds its lock, it has no task, it is not
/// cooling down, and each usage window that is known is below @p usageStop percent. A reading that is old or
/// missing is unknown and does not block. Between two such bots, the lower seven-day usage wins, a known
/// reading before an unknown one, then the order of @p bots.
Pick pickBot(const std::vector<BotState>& bots, const std::string& agent, int usageStop, std::int64_t now);

/// `nocti route ...`, a command mode (Cli.h): `route text [--parent TEXT] TEXT...` asks the model about one
/// message, and `route eval FILE [--record OUT]` measures the model on a file of labeled messages and prints
/// only counts and times. Both take --model and --url. Returns the exit status.
int runRouteCli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err,
                const RouteModel& model = {});

} // namespace Nocti
