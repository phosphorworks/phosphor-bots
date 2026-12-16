// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Persona.h"

#include "Common.h"
#include "Files.h"
#include "Settings.h"

#include <cctype>
#include <format>
#include <set>
#include <stdexcept>

#include <sys/stat.h>

namespace Nocti {

namespace {

const std::set<std::string> Sections = {"voice",   "greeting", "help",      "harness",   "owner-call",
                                        "secret",  "abuse",    "injection", "reactions", "handoff",
                                        "waiting", "suggest",  "missed",    "no-model"};

/// A server emoji's name, as Discord takes it: 2 to 32 letters, digits and underscores.
bool emojiName(const std::string& name)
{
    if (name.size() < 2 || name.size() > 32)
        return false;
    for (const char c : name)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_')
            return false;
    return true;
}

std::map<std::string, std::string> parseReactions(const std::string& body)
{
    std::map<std::string, std::string> out;
    std::size_t at = 0;
    while (at < body.size()) {
        const auto end = body.find('\n', at);
        const std::string line = trim(body.substr(at, end == std::string::npos ? std::string::npos : end - at));
        at = end == std::string::npos ? body.size() : end + 1;
        if (line.empty())
            continue;
        const auto colon = line.find(':');
        const std::string meaning = trim(line.substr(0, colon));
        std::string name = colon == std::string::npos ? std::string() : trim(line.substr(colon + 1));
        if (name.size() > 2 && name.front() == ':' && name.back() == ':')
            name = name.substr(1, name.size() - 2);
        if (!reactionMeanings().contains(meaning))
            throw std::runtime_error(std::format(
                "## reactions: \"{}\" is not seen, working, done, agreed, cannot or unclear, then a colon", meaning));
        if (!emojiName(name))
            throw std::runtime_error(
                std::format("## reactions: {}: \"{}\" is not an emoji name (2 to 32 letters, digits and underscores)",
                            meaning, name));
        if (out.contains(meaning))
            throw std::runtime_error(std::format("## reactions: {} is set twice", meaning));
        out[meaning] = name;
    }
    return out;
}

} // namespace

Persona parsePersona(const std::string& text)
{
    std::map<std::string, std::string> found;
    std::string section;
    std::string body;
    const auto finish = [&] {
        if (section.empty())
            return;
        body = trim(body);
        if (body.empty())
            throw std::runtime_error(std::format("## {}: empty", section));
        const std::size_t most = section == "voice" ? MaxVoice : MaxLine;
        if (body.size() > most)
            throw std::runtime_error(std::format("## {}: {} bytes, {} at most", section, body.size(), most));
        found[section] = body;
    };
    std::size_t at = 0;
    int number = 0;
    while (at < text.size()) {
        const auto end = text.find('\n', at);
        const std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        at = end == std::string::npos ? text.size() : end + 1;
        ++number;
        if (line.starts_with("## ")) {
            finish();
            section = trim(line.substr(3));
            body.clear();
            if (!Sections.contains(section))
                throw std::runtime_error(std::format("line {}: no section \"{}\"", number, section));
            if (found.contains(section))
                throw std::runtime_error(std::format("line {}: ## {} is set twice", number, section));
            continue;
        }
        if (!section.empty())
            body += line + "\n";
    }
    finish();

    Persona persona;
    for (auto& [name, value] : found) {
        if (name == "voice")
            persona.voice = std::move(value);
        else if (name == "greeting")
            persona.greeting = std::move(value);
        else if (name == "help")
            persona.help = std::move(value);
        else if (name == "reactions")
            persona.reactions = parseReactions(value);
        else if (persona.route.contains(name))
            persona.route[name] = std::move(value);
        else
            persona.ice[name] = std::move(value);
    }
    return persona;
}

Persona loadPersona(const std::string& path)
{
    struct stat status{};
    if (::stat(path.c_str(), &status) != 0)
        throw std::runtime_error(std::format("{}: no such file", path));
    // The voice goes into the session's instructions: only the owner may change it.
    if (status.st_mode & 022)
        throw std::runtime_error(
            std::format("{}: mode {:o}, which other users may change; chmod 644 it", path, status.st_mode & 0777));
    std::string error;
    const auto text = readFile(path, &error);
    if (!text)
        throw std::runtime_error(std::format("{}: {}", path, error));
    try {
        return parsePersona(*text);
    } catch (const std::runtime_error& problem) {
        throw std::runtime_error(std::format("{}: {}", path, problem.what()));
    }
}

std::string fillLine(const std::string& line, const std::string& name, const std::string& owner,
                     const std::string& client)
{
    std::string out;
    for (std::size_t at = 0; at < line.size();) {
        if (line.compare(at, 6, "{name}") == 0) {
            out += name;
            at += 6;
        } else if (line.compare(at, 7, "{owner}") == 0) {
            out += owner;
            at += 7;
        } else if (line.compare(at, 8, "{client}") == 0) {
            out += client;
            at += 8;
        } else {
            out += line[at++];
        }
    }
    return out;
}

} // namespace Nocti
