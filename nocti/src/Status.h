// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Fleet.h"
#include "Tasks.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace Nocti {

/// Superblock device and stacked-filesystem flag of a mount entry in /proc/self/mountinfo.
struct MountDevice
{
    unsigned int major = 0;
    unsigned int minor = 0;
    bool stacked = false; ///< true for overlayfs, where /proc/locks reports the underlying layer's device
};

/// Parses the sixth field of a /proc/locks line ("MM:mm:inode", hex major and minor, decimal inode).
bool parseLockFile(std::string_view file, unsigned int& majorOut, unsigned int& minorOut, unsigned long long& inodeOut);

/// Returns the superblock device of @p mountId from /proc/self/mountinfo text, or none.
std::optional<MountDevice> mountDeviceInInfo(std::string_view mountInfo, std::uint64_t mountId);

/// Whether a process of the user holds a flock on the file at @p path, read from /proc/locks: the reader takes
/// no lock itself, so it never stands in the way of a bot that starts. Only Linux has /proc/locks: on another
/// system the answer is always false.
bool flockHeld(const std::string& path);

/// Where `nocti status` reads from. The tests give their own.
struct StatusSources
{
    CommandRunner run; ///< starts run-slot, pr-wait and afterglow
    std::function<bool(const std::string& path)> locked = flockHeld; ///< a bot's lock file
    std::string root; ///< the folder that holds the repositories; empty: the slots and PR waits are unknown
    std::int64_t now = 0;
    std::int64_t dayStart = 0; ///< the start of today, for "done today"
    // Which commands a caller needs. One that it does not need does not start, and its part is null.
    bool slots = true; ///< run-slot: the slots and the waiters
    bool prWaits = true; ///< pr-wait
    bool sessions = true; ///< afterglow mux ls
};

/// The facts of `nocti status` as JSON: bots (with the lock, the usage windows, the cooldown and the task),
/// tasks (the active ones, and the counts), slots and waiters (`run-slot --status --json`), pr_waits
/// (`pr-wait --status --json`), sessions (`afterglow mux ls --json`), notices and needs (what waits for the
/// owner, Needs.h). A source that gives no answer is null.
nlohmann::json gatherStatus(TaskList& tasks, const StatusSources& sources);

/// The same as text, for a terminal.
std::string statusText(const nlohmann::json& status, std::int64_t now);

/// @p text on one line, cut to @p length bytes at a character, with "…" when it was longer.
std::string cutLine(const std::string& text, std::size_t length);

/// "14:02" in local time.
std::string clockText(std::int64_t time);
/// A time after @p now in local time, with its day when that is not today: "14:02", "Sat 14:02", or
/// "2 Jan 14:02" when it is a week away or more.
std::string dayClockText(std::int64_t time, std::int64_t now);

/// The field @p key of the JSON object @p object as a text, a whole number or a flag. A field that is
/// missing or of another type is empty, 0 or false, and so is every field of a value that is no object: the
/// tools of the workspace and of Afterglow write this JSON, not nocti.
std::string fieldText(const nlohmann::json& object, const char* key);
std::int64_t fieldNumber(const nlohmann::json& object, const char* key);
bool fieldFlag(const nlohmann::json& object, const char* key);

} // namespace Nocti
