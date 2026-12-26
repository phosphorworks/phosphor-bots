// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Fleet.h"
#include "Tasks.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace Nocti {

/// A build slot that one run holds for longer than this many seconds is reported to the owner.
constexpr std::int64_t SlotAskAfter = 15 * 60;

/// Returns the leading bot ID from a RUN_SLOT_HOLDER value (such as "aster" or "aster: worktree") before
/// ':', '/' or space when that token is a valid bot ID, or empty otherwise.
std::string slotHolderBot(std::string_view holder);

/// What the key of a slot notice names ("slot:1:4242:77"): the slot, and the process that holds it with its
/// start time, so that a new run in the same slot is a new notice.
struct SlotKey
{
    int slot = 0;
    std::int64_t pid = 0;
    std::int64_t pidStart = 0;
};
std::optional<SlotKey> parseSlotKey(const std::string& key);

/// One pass of the slot watcher, for the router's tick. With the setting `slot-ask` on, it reads the slots as
/// `nocti status` does (`ROOT/workspace/tools/run-slot --status --json`) and keeps one notice of the kind `slot`
/// for each slot that one run holds over SlotAskAfter. The notice names the holder, and it is the notice of a
/// bot when the holder is a bot of the list. It closes the notice of a slot that is free again or has another run.
/// With the setting off it closes every slot notice and starts no command. With no answer of run-slot the
/// notices stay as they are. It only reports: it never frees a slot.
/// Returns true when a notice came or went.
bool watchSlots(TaskList& list, const CommandRunner& run, const std::string& root, std::int64_t now);

} // namespace Nocti
