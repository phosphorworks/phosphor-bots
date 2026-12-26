// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Common.h"

#include <optional>
#include <string>
#include <string_view>

/// The bot's agent card (RFC 0001 of agent-tools, section 9): a Markdown file whose first lines are what the bot
/// answers to `introduce`, and compact routing metadata for draft cards.
namespace Nocti::Card {

/// The most lines an introduction shows.
inline constexpr int MaxLines = 6;

/// Title of a pending owner DM draft embed before approval or drop.
inline constexpr std::string_view PendingDraftTitle = "Draft: react ✅ to post it, ❌ to drop it";

/// Compact routing metadata embedded in an owner DM draft card footer so a
/// pending draft can be approved or dropped after a bot restart without storing
/// private paths or secrets.
struct DraftRoute
{
    Snowflake channel = 0;
    Snowflake replyTo = 0;
    bool hasFiles = false;
};

/// Formats an owner DM draft embed footer, preserving @p prefix and appending
/// the compact routing metadata of @p route.
std::string draftFooter(std::string_view prefix, const DraftRoute& route);

/// Parses the routing metadata written by draftFooter() from @p footer.
/// Returns nothing if the footer has no valid routing tag.
std::optional<DraftRoute> parseDraftFooter(std::string_view footer);

/// What `/<command> introduce` and an `[ask] introduce` answer: the card's link, when it names one that its first
/// lines do not show, then its first lines, MaxLines at most. A line is a paragraph or a list item, its wrapped
/// lines joined; headings and blank lines are skipped. It fits in @p limit bytes. Empty for a card with no text.
std::string introduction(std::string_view card, std::size_t limit = 2000);

/// Whether @p text is an `[ask] introduce`: its first line, past the mentions before it, is that header.
bool asksIntroduce(std::string_view text);

} // namespace Nocti::Card
