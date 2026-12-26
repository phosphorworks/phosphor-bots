// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Card.h"
#include "Common.h"
#include "Settings.h"

#include <cctype>
#include <format>
#include <vector>

namespace Nocti::Card {

namespace {

constexpr std::string_view DraftSeparator = " · draft:";
constexpr std::string_view DraftPrefix = "draft:";
constexpr std::size_t MaxFooterBytes = 2048;
constexpr std::string_view FooterJoiner = " · ";

/// A list item's first line: "- ", "* ", "+ " or "1. ".
bool startsItem(std::string_view line)
{
    if (line.size() >= 2 && (line[0] == '-' || line[0] == '*' || line[0] == '+') && line[1] == ' ')
        return true;
    std::size_t digits = 0;
    while (digits < line.size() && std::isdigit(static_cast<unsigned char>(line[digits])))
        ++digits;
    return digits > 0 && digits + 1 < line.size() && (line[digits] == '.' || line[digits] == ')')
        && line[digits + 1] == ' ';
}

/// The first http or https address in @p text, a Markdown link's or a bare one.
std::string firstLink(std::string_view text)
{
    std::size_t at = std::string_view::npos;
    for (const std::string_view scheme : {"https://", "http://"}) {
        const auto found = text.find(scheme);
        if (found != std::string_view::npos && (at == std::string_view::npos || found < at))
            at = found;
    }
    if (at == std::string_view::npos)
        return {};
    std::size_t end = at;
    while (end < text.size() && !std::isspace(static_cast<unsigned char>(text[end])) && text[end] != ')'
           && text[end] != '>' && text[end] != ']')
        ++end;
    return std::string(text.substr(at, end - at));
}

} // namespace

std::string draftFooter(std::string_view prefix, const DraftRoute& route)
{
    std::string tag = std::format("draft:ch={}", route.channel);
    if (route.replyTo)
        tag += std::format(",reply={}", route.replyTo);
    if (route.hasFiles)
        tag += ",files=1";
    if (prefix.empty() || tag.size() + FooterJoiner.size() >= MaxFooterBytes)
        return tag;
    const std::size_t maxPrefix = MaxFooterBytes - FooterJoiner.size() - tag.size();
    if (prefix.size() > maxPrefix) {
        std::size_t keep = maxPrefix;
        while (keep > 0 && (static_cast<unsigned char>(prefix[keep]) & 0xC0) == 0x80)
            --keep;
        prefix = prefix.substr(0, keep);
        if (prefix.empty())
            return tag;
    }
    return std::format("{}{}{}", prefix, FooterJoiner, tag);
}

std::optional<DraftRoute> parseDraftFooter(std::string_view footer)
{
    std::string_view payload;
    if (const auto pos = footer.rfind(DraftSeparator); pos != std::string_view::npos)
        payload = footer.substr(pos + DraftSeparator.size());
    else if (footer.starts_with(DraftPrefix))
        payload = footer.substr(DraftPrefix.size());
    else
        return std::nullopt;

    if (payload.empty())
        return std::nullopt;

    DraftRoute route;
    bool sawCh = false;
    bool sawReply = false;
    bool sawFiles = false;
    std::size_t at = 0;
    while (at <= payload.size()) {
        const auto comma = payload.find(',', at);
        const std::string_view part =
            payload.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at);
        if (part.empty())
            return std::nullopt;
        const auto eq = part.find('=');
        if (eq == std::string_view::npos || eq == 0 || eq + 1 >= part.size())
            return std::nullopt;
        const std::string_view key = part.substr(0, eq);
        const std::string_view value = part.substr(eq + 1);
        if (key == "ch") {
            if (sawCh)
                return std::nullopt;
            const auto id = parseSnowflake(value);
            if (!id || *id == 0)
                return std::nullopt;
            route.channel = *id;
            sawCh = true;
        } else if (key == "reply") {
            if (sawReply)
                return std::nullopt;
            const auto id = parseSnowflake(value);
            if (!id || *id == 0)
                return std::nullopt;
            route.replyTo = *id;
            sawReply = true;
        } else if (key == "files") {
            if (sawFiles || (value != "0" && value != "1"))
                return std::nullopt;
            route.hasFiles = (value == "1");
            sawFiles = true;
        } else {
            return std::nullopt;
        }
        if (comma == std::string_view::npos)
            break;
        at = comma + 1;
        if (at == payload.size())
            return std::nullopt; // trailing comma
    }
    if (!sawCh)
        return std::nullopt;
    return route;
}

std::string introduction(std::string_view card, std::size_t limit)
{
    std::vector<std::string> lines;
    bool open = false; // the last line read continues into the next
    bool fenced = false;
    std::size_t at = 0;
    while (at <= card.size()) {
        const auto end = card.find('\n', at);
        const std::string_view raw = card.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
        at = end == std::string_view::npos ? card.size() + 1 : end + 1;
        const std::string_view line = trimView(raw);
        if (line.starts_with("```")) {
            fenced = !fenced;
            open = false;
            continue;
        }
        if (fenced || line.empty() || line.starts_with('#') || line.starts_with("<!--")) {
            open = false;
            continue;
        }
        if (open && !startsItem(line) && !line.starts_with('|')) {
            lines.back() += ' ';
            lines.back() += line;
            continue;
        }
        if (static_cast<int>(lines.size()) == MaxLines)
            break;
        lines.emplace_back(line);
        open = !line.starts_with('|');
    }
    std::string shown;
    for (const auto& line : lines)
        shown += (shown.empty() ? "" : "\n") + line;
    const std::string link = firstLink(card);
    std::string out = link.empty() || shown.find(link) != std::string::npos ? shown : link + "\n" + shown;
    if (out.size() > limit) {
        // Whole lines first; a first line longer than the limit is cut, never in a UTF-8 letter.
        const auto cut = out.rfind('\n', limit);
        std::size_t keep = cut == std::string::npos || cut == 0 ? limit : cut;
        while (keep > 0 && keep < out.size() && (static_cast<unsigned char>(out[keep]) & 0xC0) == 0x80)
            --keep;
        out.resize(keep);
    }
    return out;
}

bool asksIntroduce(std::string_view text)
{
    std::string_view rest = trimView(text);
    // The mentions that address it: <@id>, <@!id>, <@&id>.
    while (rest.starts_with("<@")) {
        const auto close = rest.find('>');
        if (close == std::string_view::npos)
            return false;
        rest = trimView(rest.substr(close + 1));
    }
    const std::string_view first = trimView(rest.substr(0, rest.find('\n')));
    const std::string lowered = lower(first);
    if (!lowered.starts_with("[ask]"))
        return false;
    return trimView(std::string_view(lowered).substr(5)) == "introduce";
}

} // namespace Nocti::Card
