// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Route.h"

#include "Config.h"
#include "Files.h"
#include "Settings.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <ostream>
#include <tuple>

namespace Nocti {

using Json = nlohmann::json;
using Bots::lower;
using Bots::trim;

namespace {

const char* const Labels[] = {"followup", "small", "big"};
const char* const Letters[] = {"A", "B", "C"};

/// The first @p count characters (code points) of UTF-8 @p text.
std::string firstCharacters(const std::string& text, std::size_t count)
{
    std::size_t at = 0;
    while (at < text.size() && count > 0) {
        ++at;
        while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80)
            ++at;
        --count;
    }
    return text.substr(0, at);
}

/// @p text with each control token of the model replaced by a space, so that a message cannot end its turn
/// of the raw prompt and write another: every `<|...|>`, and the tags of a think block and of a tool call.
std::string withoutControlTokens(std::string text)
{
    for (auto at = text.find("<|"); at != std::string::npos; at = text.find("<|", at)) {
        const auto end = text.find("|>", at + 2);
        // A token has no white space. Without an end, the start alone goes.
        const bool token = end != std::string::npos && text.find_first_of(" \t\r\n", at) > end;
        text.replace(at, token ? end + 2 - at : 2, " ");
    }
    for (const std::string tag :
         {"<think>", "</think>", "<tool_call>", "</tool_call>", "<tool_response>", "</tool_response>"})
        for (auto at = text.find(tag); at != std::string::npos; at = text.find(tag, at))
            text.replace(at, tag.size(), " ");
    return text;
}

/// The least part of the first token's probability that the three letters must have. Below it, the model
/// answered something else, and the route has no answer.
constexpr double LeastMass = 0.5;

bool nameCharacter(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.';
}

/// @p text without the word @p word and the white space after it, when it starts with that word in any case.
std::optional<std::string> afterWord(const std::string& text, const std::string& word)
{
    if (text.size() < word.size() || lower(text.substr(0, word.size())) != word)
        return std::nullopt;
    return trim(text.substr(word.size()));
}

} // namespace

const std::string& routeSystemPrompt()
{
    static const std::string prompt =
        "You route the owner's Discord messages for the bots of a software project.\n"
        "You get the bot message that the owner replies to, if there is one, and the owner's message. Choose one "
        "letter:\n"
        "A (followup): the owner reacts to the work in the replied message. He answers a question of the bot, "
        "approves or rejects, picks an option, corrects a detail, gives an opinion or design feedback, or asks a "
        "question about that work. Short answers (\"yes\", \"sounds good\", \"go ahead\") are followup. A comment "
        "that asks for nothing is followup, with or without a reply.\n"
        "B (small): the owner asks for something new and small, or asks for status. Examples: a status or progress "
        "question, a bug fix, a review, a cherry-pick, a release step, a CI failure, an issue to file, a small "
        "change.\n"
        "C (big): the owner asks for new work that needs care or design. Examples: a new feature, a redesign, "
        "research and design, an architecture decision, a plan, a change across several repositories, a design or "
        "research agent to send.\n"
        "Rules:\n"
        "- A reply can still be a new request. Judge what the owner asks for now.\n"
        "- Feedback on a draft is followup, even when it is long or names a missing part.\n"
        "- When the owner approves what the bot offered or asked, it is followup. When he orders a different "
        "action, it is small or big.\n"
        "Answer with the letter only.";
    return prompt;
}

std::string routeUserText(const std::string& parent, const std::string& text)
{
    return (parent.empty()
                ? std::string("Not a reply.\n\n")
                : "Replies to the bot's message:\n" + withoutControlTokens(firstCharacters(parent, 600)) + "\n\n")
        + "Owner's message:\n" + withoutControlTokens(text);
}

std::string routePrompt(const std::string& parent, const std::string& text)
{
    return "<|im_start|>system\n" + routeSystemPrompt() + "<|im_end|>\n<|im_start|>user\n" + routeUserText(parent, text)
        + "<|im_end|>\n<|im_start|>assistant\n<think>\n\n</think>\n\n";
}

Json routeRequest(const std::string& model, const std::string& parent, const std::string& text)
{
    return {{"model", model},
            {"prompt", routePrompt(parent, text)},
            {"raw", true},
            {"stream", false},
            {"options", {{"temperature", 0.0}, {"num_predict", 1}, {"stop", Json::array({"<|im_end|>"})}}},
            {"logprobs", true},
            {"top_logprobs", 20}};
}

std::optional<RouteAnswer> parseRouteAnswer(const Json& answer)
{
    if (!answer.is_object() || !answer.contains("logprobs") || !answer["logprobs"].is_array()
        || answer["logprobs"].empty())
        return std::nullopt;
    const Json& first = answer["logprobs"][0];
    if (!first.is_object() || !first.contains("top_logprobs") || !first["top_logprobs"].is_array())
        return std::nullopt;
    double letters[3] = {0, 0, 0};
    for (const auto& entry : first["top_logprobs"]) {
        if (!entry.is_object() || !entry.contains("token") || !entry["token"].is_string() || !entry.contains("logprob")
            || !entry["logprob"].is_number())
            continue;
        const std::string token = trim(entry["token"].get<std::string>());
        for (int i = 0; i < 3; ++i)
            if (token == Letters[i])
                letters[i] += std::exp(entry["logprob"].get<double>());
    }
    const double mass = letters[0] + letters[1] + letters[2];
    if (!(mass >= LeastMass) || !std::isfinite(mass))
        return std::nullopt;
    RouteAnswer out;
    out.mass = mass;
    int best = 0;
    for (int i = 0; i < 3; ++i) {
        out.probabilities[Labels[i]] = letters[i] / mass;
        if (letters[i] > letters[best])
            best = i;
    }
    out.label = Labels[best];
    out.probability = letters[best] / mass;
    return out;
}

std::optional<std::string> localModelUrl(std::string url)
{
    while (url.ends_with('/'))
        url.pop_back();
    const auto scheme = url.find("://");
    if (scheme == std::string::npos || !Bots::loopbackUrl(url)
        || url.find_first_of("/?#", scheme + 3) != std::string::npos)
        return std::nullopt;
    return url;
}

RouteModel ollamaRouteModel(Bots::HttpTransport transport, std::string url, std::string model)
{
    while (!url.empty() && url.back() == '/')
        url.pop_back();
    return [transport = std::move(transport), url = std::move(url), model = std::move(model)](
               const std::string& parent, const std::string& text) -> std::optional<RouteAnswer> {
        Bots::HttpRequest request;
        request.method = "POST";
        request.url = url + "/api/generate";
        request.headers = {"Content-Type: application/json"};
        request.body = routeRequest(model, parent, text).dump();
        const Bots::HttpResponse response = transport(request);
        if (response.status != 200)
            return std::nullopt;
        return parseRouteAnswer(Json::parse(response.body, nullptr, false));
    };
}

std::vector<std::string> namedRepos(const std::string& text, const Bots::RepoNames& repos)
{
    std::vector<std::string> found;
    for (std::size_t at = 0; at < text.size();) {
        if (!nameCharacter(text[at])) {
            ++at;
            continue;
        }
        std::size_t end = at;
        while (end < text.size() && nameCharacter(text[end]))
            ++end;
        std::string word = text.substr(at, end - at);
        at = end;
        // A full stop or a dash at the end of a word is punctuation, not a part of the name.
        while (!word.empty() && (word.back() == '.' || word.back() == '-'))
            word.pop_back();
        const auto repo = repos.resolve(word);
        if (repo && std::find(found.begin(), found.end(), *repo) == found.end())
            found.push_back(*repo);
    }
    return found;
}

RouteDecision decideRoute(const RouteInput& input, const Bots::RepoNames& repos, const RouteModel& model)
{
    RouteDecision decision;
    decision.request = trim(input.text);
    if (!input.replyBot.empty()) {
        decision.kind = RouteDecision::Kind::Bot;
        decision.step = "reply";
        decision.bot = input.replyBot;
        return decision;
    }
    if (!input.mentionBot.empty()) {
        decision.kind = RouteDecision::Kind::Bot;
        decision.step = "mention";
        decision.bot = input.mentionBot;
        return decision;
    }
    if (decision.request.empty())
        return decision;
    for (const auto& [word, size, step] :
         {std::tuple{"big:", "big", "word"}, {"small:", "small", "word"}, {"design:", "big", "rule"}}) {
        const auto rest = afterWord(decision.request, word);
        if (!rest)
            continue;
        // A word with nothing after it is no request.
        if (rest->empty())
            return decision;
        decision.kind = RouteDecision::Kind::Task;
        decision.step = step;
        decision.size = size;
        decision.request = *rest;
        decision.repos = namedRepos(decision.request, repos);
        return decision;
    }
    decision.repos = namedRepos(decision.request, repos);
    if (decision.repos.size() > 1) {
        decision.kind = RouteDecision::Kind::Task;
        decision.step = "rule";
        decision.size = "big";
        return decision;
    }
    decision.step = "model";
    const auto answer = model ? model(input.parent, decision.request) : std::nullopt;
    if (!answer) {
        decision.kind = RouteDecision::Kind::Unknown;
        return decision;
    }
    decision.probability = answer->probability;
    if (answer->label == "followup")
        return decision;
    decision.kind = input.thread ? RouteDecision::Kind::Suggest : RouteDecision::Kind::Task;
    decision.size = answer->label;
    return decision;
}

Pick pickBot(const std::vector<BotState>& bots, const std::string& agent, int usageStop, std::int64_t now)
{
    const std::string kind = agent == "agy" ? "Antigravity" : "Claude";
    Pick pick;
    const BotState* best = nullptr;
    std::optional<double> bestWeek;
    int ofKind = 0;
    int atStop = 0;
    std::string why;
    const auto add = [&why](const std::string& bot, const std::string& reason) {
        why += (why.empty() ? "" : ", ") + bot + " " + reason;
    };
    for (const auto& bot : bots) {
        if (bot.agent != agent)
            continue;
        ++ofKind;
        const bool fiveKnown = known(bot.usage.fiveHour, now, FiveHourMaxAge);
        const bool weekKnown = known(bot.usage.sevenDay, now, SevenDayMaxAge);
        const bool stopped = (fiveKnown && bot.usage.fiveHour->used >= usageStop)
            || (weekKnown && bot.usage.sevenDay->used >= usageStop);
        if (stopped) {
            ++atStop;
            add(bot.bot, "is at the usage stop");
            continue;
        }
        if (!bot.session) {
            add(bot.bot, "has no session");
            continue;
        }
        if (bot.cooling) {
            add(bot.bot, "cools down");
            continue;
        }
        if (bot.hasTask) {
            add(bot.bot, "has a task");
            continue;
        }
        const std::optional<double> week = weekKnown ? std::optional<double>(bot.usage.sevenDay->used) : std::nullopt;
        // A known reading wins over an unknown one. The first bot wins a tie.
        if (!best || (week && (!bestWeek || *week < *bestWeek))) {
            best = &bot;
            bestWeek = week;
        }
    }
    if (best) {
        pick.bot = best->bot;
        return pick;
    }
    if (ofKind == 0) {
        pick.reason = std::format("no {} bot is in NOCTI_ROUTE_BOTS", kind);
    } else if (atStop == ofKind) {
        pick.usageStop = true;
        pick.reason = std::format("every {} bot is at the usage stop ({}%)", kind, usageStop);
    } else {
        pick.reason = std::format("no {} bot is free: {}", kind, why);
    }
    return pick;
}

namespace {

constexpr const char* RouteUsage =
    "usage: nocti route text [--parent TEXT] [--model M] [--url U] [--json] [--] TEXT...\n"
    "       nocti route eval FILE [--record OUT] [--model M] [--url U] [--json]\n";

int usage(std::ostream& err)
{
    err << RouteUsage;
    return 2;
}

} // namespace

int runRouteCli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err, const RouteModel& given)
{
    std::string mode;
    std::string model = DefaultRouteModel;
    std::string url = DefaultRouteUrl;
    std::string parent;
    std::string record;
    bool json = false;
    std::vector<std::string> rest;
    // After --, every argument is a word: a text that starts with -- or is -h.
    bool onlyWords = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto value = [&](std::string& into) {
            if (i + 1 >= args.size())
                return false;
            into = args[++i];
            return true;
        };
        const std::string& argument = args[i];
        if (onlyWords || !(argument.starts_with("--") || argument == "-h")) {
            if (mode.empty())
                mode = argument;
            else
                rest.push_back(argument);
        } else if (argument == "--help" || argument == "-h") {
            out << RouteUsage;
            return 0;
        } else if (argument == "--") {
            onlyWords = true;
        } else if (argument == "--json") {
            json = true;
        } else if (argument == "--model" || argument == "--url" || argument == "--parent" || argument == "--record") {
            if (!value(argument == "--model"        ? model
                           : argument == "--url"    ? url
                           : argument == "--parent" ? parent
                                                    : record))
                return usage(err);
        } else {
            err << "nocti route: " << argument << " is no option here\n";
            return usage(err);
        }
    }
    if ((mode != "text" && mode != "eval") || rest.empty() || (mode == "eval" && rest.size() != 1))
        return usage(err);
    // The messages go to this address: only a server on this computer gets them.
    if (const auto local = localModelUrl(url)) {
        url = *local;
    } else {
        err << "nocti route: --url is not an address of this computer (http://127.0.0.1, http://localhost or "
               "http://[::1], then a port if it has one, and no path)\n";
        return 2;
    }
    const Bots::HttpTransport transport =
        given ? Bots::HttpTransport() : Bots::makeCurlTransport(std::chrono::seconds(60));
    const RouteModel ask = given ? given : ollamaRouteModel(transport, url, model);

    if (mode == "text") {
        std::string text;
        for (const auto& word : rest)
            text += (text.empty() ? "" : " ") + word;
        const auto answer = ask(parent, text);
        if (!answer) {
            err << "nocti route: the model " << model << " gave no answer\n";
            return 1;
        }
        if (json)
            out << Json{{"label", answer->label},
                        {"probability", answer->probability},
                        {"probabilities", answer->probabilities}}
                       .dump(2)
                << "\n";
        else
            out << std::format("{} ({:.1f}%)\n", answer->label, answer->probability * 100);
        return 0;
    }

    std::string problem;
    const auto text = Bots::readFile(rest[0], &problem);
    const Json items = text ? Json::parse(*text, nullptr, false) : Json();
    if (!items.is_array() || items.empty()) {
        err << "nocti route: " << rest[0] << " is not a JSON list of messages (parent, text, label)\n";
        return 2;
    }
    // The first call loads the model: it is not timed.
    ask("", "status?");
    int right = 0;
    int unanswered = 0;
    std::map<std::string, int> confusion;
    std::vector<double> times;
    Json recorded = Json::array();
    for (const auto& item : items) {
        if (!item.is_object()) {
            err << "nocti route: " << rest[0] << " has an item that is no object\n";
            return 2;
        }
        const std::string itemParent =
            item.value("parent", Json()).is_string() ? item["parent"].get<std::string>() : "";
        const std::string itemText = item.value("text", Json()).is_string() ? item["text"].get<std::string>() : "";
        const std::string want = item.value("label", Json()).is_string() ? item["label"].get<std::string>() : "";
        const auto start = std::chrono::steady_clock::now();
        const auto answer = ask(itemParent, itemText);
        times.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        const std::string got = answer ? answer->label : "none";
        unanswered += !answer;
        right += got == want;
        ++confusion[want + ">" + got];
        if (!record.empty()) {
            Json row = item;
            row["answer"] = answer ? Json{{"label", answer->label}, {"probabilities", answer->probabilities}} : Json();
            recorded.push_back(std::move(row));
        }
    }
    std::sort(times.begin(), times.end());
    const double median = times[times.size() / 2];
    // The digest of the model, as Ollama names it.
    std::string digest;
    if (transport) {
        Bots::HttpRequest tags;
        tags.url = url + "/api/tags";
        const Json listed = Json::parse(transport(tags).body, nullptr, false);
        if (listed.is_object() && listed.contains("models") && listed["models"].is_array())
            for (const auto& entry : listed["models"])
                if (entry.is_object() && entry.contains("name") && entry["name"].is_string() && entry["name"] == model
                    && entry.contains("digest") && entry["digest"].is_string())
                    digest = entry["digest"].get<std::string>().substr(0, 12);
    }
    if (!record.empty()) {
        std::ofstream file(record);
        file << recorded.dump(1) << "\n";
        if (!file) {
            err << "nocti route: cannot write " << record << "\n";
            return 1;
        }
    }
    // Only counts and times: the messages of the file are in no output.
    if (json) {
        out << Json{{"model", model},           {"digest", digest},         {"right", right},
                    {"messages", items.size()}, {"unanswered", unanswered}, {"median_seconds", median},
                    {"confusion", confusion}}
                   .dump(2)
            << "\n";
    } else {
        out << std::format("{}{}: {} of {} right, median {:.3f} s\n", model,
                           digest.empty() ? std::string() : " (" + digest + ")", right, items.size(), median);
        for (const auto& [pair, count] : confusion)
            out << std::format("  {}: {}\n", pair, count);
    }
    return unanswered ? 1 : 0;
}

} // namespace Nocti
