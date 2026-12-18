// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// The sample of the Afterglow configuration (dist/afterglow.config.sample.json) and the manifest of the
// `bots` package (afterglow/bots/package.json), checked against the commands that they name and against the
// rules of Afterglow that docs/AGENT-FLEET.md and docs/PACKAGES.md of Afterglow give.

#include "Cli.h"
#include "Files.h"
#include "TestDir.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <regex>
#include <set>
#include <sstream>

#include <nlohmann/json.hpp>

using namespace Nocti;
using Json = nlohmann::json;

namespace {

Json readJson(const std::string& path)
{
    const auto text = Bots::readFile(path);
    return text ? Json::parse(*text, nullptr, false) : Json(nullptr);
}

Json sample()
{
    return readJson(std::string(NOCTI_DIST_DIR) + "/afterglow.config.sample.json");
}

Json manifest()
{
    return readJson(std::string(NOCTI_PACKAGE_DIR) + "/package.json");
}

/// Runs the command of the sample (its words after the program) as a command mode, on an empty task list.
struct Ran
{
    int status = -1;
    std::string out;
};
Ran runSampleCommand(const Json& command, const TestDir& dir, bool withDb, const std::string& cwd = {})
{
    std::vector<std::string> args;
    for (std::size_t i = 1; i < command.size(); ++i)
        args.push_back(command[i].get<std::string>());
    if (withDb) {
        args.push_back("--db");
        args.push_back(dir.file("tasks.db"));
    }
    CliEnv env;
    env.run = [](const std::vector<std::string>&) -> std::optional<std::string> {
        return std::nullopt;
    };
    env.cwd = cwd.empty() ? dir.path.string() : cwd;
    env.fleetRefresh = false;
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const auto status = runCli(args, in, out, err, env);
    return {status.value_or(-1), out.str()};
}

void expectArgv(const Json& argv)
{
    ASSERT_TRUE(argv.is_array());
    ASSERT_GE(argv.size(), 1U);
    ASSERT_LE(argv.size(), 64U);
    for (const auto& argument : argv) {
        ASSERT_TRUE(argument.is_string());
        EXPECT_FALSE(argument.get<std::string>().empty());
    }
}

} // namespace

TEST(FleetConfig, TheCommandsOfTheSampleAreModesOfNoctiThatPrintRows)
{
    const Json fleet = sample()["Scripts"]["config"]["agent-fleet"];
    ASSERT_TRUE(fleet.is_object());
    const TestDir dir("fleet-config");
    const std::regex id("[A-Za-z0-9_-]{1,32}");
    std::vector<Json> commands = {fleet.at("needs_command")};
    ASSERT_TRUE(fleet["sections"].is_array());
    // Afterglow shows 4 sections at most.
    EXPECT_LE(fleet["sections"].size(), 4U);
    std::set<std::string> ids;
    for (const auto& entry : fleet["sections"]) {
        const std::string name = entry.at("id").get<std::string>();
        EXPECT_TRUE(std::regex_match(name, id)) << name;
        EXPECT_TRUE(ids.insert(name).second) << name;
        const int seconds = entry.at("refresh_seconds").get<int>();
        EXPECT_GE(seconds, 5);
        EXPECT_LE(seconds, 300);
        if (entry.contains("title")) {
            EXPECT_LE(entry.at("title").get<std::string>().size(), 32U);
        }
        if (entry.contains("place")) {
            EXPECT_TRUE(entry.at("place") == "top" || entry.at("place") == "bottom") << name;
        }
        commands.push_back(entry.at("command"));
    }
    // The needs command and the sections LEAD, BOTS and TASKS.
    ASSERT_EQ(commands.size(), 4U);
    expectArgv(fleet.at("panel_command"));
    const int panelSeconds = fleet.at("panel_refresh_seconds").get<int>();
    EXPECT_GE(panelSeconds, 5);
    EXPECT_LE(panelSeconds, 300);
    expectArgv(fleet.at("dispatch_command"));
    const int dispatchSeconds = fleet.at("dispatch_refresh_seconds").get<int>();
    EXPECT_GE(dispatchSeconds, 5);
    EXPECT_LE(dispatchSeconds, 300);
    // Afterglow takes at most 8 footer hints, each with keys of 1 to 16 bytes and a label of 1 to 24 bytes, and a
    // note of 96 bytes. A hint names a key that the sample binds, as the footer writes it, or the palette.
    ASSERT_TRUE(fleet.at("footer_hints").is_array());
    EXPECT_LE(fleet.at("footer_hints").size(), 8U);
    const Json bindings = sample()["Keybinds"]["bindings"];
    for (const auto& hint : fleet.at("footer_hints")) {
        const std::string keys = hint.at("keys").get<std::string>();
        const std::string label = hint.at("label").get<std::string>();
        EXPECT_TRUE(!keys.empty() && keys.size() <= 16 && !label.empty() && label.size() <= 24) << hint.dump();
        bool bound = keys == "Ctrl+Shift+P";
        for (const auto& [command, key] : bindings.items())
            // The footer of Agent Fleet writes the leader Ctrl+Space as C-Space.
            bound = bound
                || (key.get<std::string>().starts_with("Leader, ")
                    && "C-Space " + key.get<std::string>().substr(std::string("Leader, ").size()) == keys);
        EXPECT_TRUE(bound) << keys;
    }
    EXPECT_LE(fleet.at("footer_note").get<std::string>().size(), 96U);
    for (const auto& command : commands) {
        expectArgv(command);
        const Ran ran = runSampleCommand(command, dir, true);
        EXPECT_EQ(ran.status, 0) << command.dump();
        const Json printed = Json::parse(ran.out, nullptr, false);
        ASSERT_TRUE(printed.is_object()) << command.dump();
        EXPECT_TRUE(printed["rows"].is_array()) << command.dump();
    }
    const int needsSeconds = fleet.at("needs_refresh_seconds").get<int>();
    EXPECT_GE(needsSeconds, 5);
    EXPECT_LE(needsSeconds, 300);
}

TEST(FleetConfig, ThePresetsOfTheSampleFollowTheRulesOfAgentFleet)
{
    const Json config = sample()["Scripts"]["config"];
    const Json& presets = config.at("agent-fleet")["agents"];
    ASSERT_TRUE(presets.is_array());
    ASSERT_GE(presets.size(), 1U);
    EXPECT_LE(presets.size(), 32U);
    // A folder of repositories of the test, with a worktree of a change set that has the setup of both agents.
    const TestDir dir("fleet-presets");
    dir.write("pw/workspace/workspace.repos", "");
    dir.write("pw/.worktrees/fix-x/Afterglow/.claude/settings.json", "{}");
    dir.dir("pw/.worktrees/fix-x/Afterglow/.agents");
    dir.write("pw/Afterglow/.claude/settings.json", "{}");
    dir.dir("pw/Afterglow/.agents");
    const std::regex botId("[a-z0-9][a-z0-9-]{0,31}");
    const std::regex variable("[A-Za-z_][A-Za-z0-9_]{0,63}");
    for (const auto& preset : presets) {
        const std::string id = preset.at("id").get<std::string>();
        EXPECT_LE(id.size(), 48U);
        // The package takes the id of a bot only: 1 to 32 lowercase letters, digits and dashes.
        EXPECT_TRUE(std::regex_match(id, botId)) << id;
        EXPECT_LE(preset.at("title").get<std::string>().size(), 80U);
        expectArgv(preset.at("argv"));
        ASSERT_TRUE(preset.at("env").is_object());
        EXPECT_LE(preset.at("env").size(), 16U);
        for (const auto& [name, value] : preset.at("env").items()) {
            EXPECT_TRUE(std::regex_match(name, variable)) << name;
            EXPECT_TRUE(value.is_string());
        }
        // The holder name of the build slots is the id of the bot: a row of the Bots section finds its slot by it.
        EXPECT_EQ(preset.at("env")["RUN_SLOT_HOLDER"], id);
        const bool claude = preset.at("argv")[0] == "claude";
        EXPECT_EQ(preset.at("env").contains("CLAUDE_CONFIG_DIR"), claude) << id;
        EXPECT_EQ(preset.at("cwd").get<std::string>().front(), '/');
        EXPECT_TRUE(std::set<std::string>({"split", "tab", "detached"}).contains(preset.at("open").get<std::string>()));
        // The check is `nocti check . AGENT`, in the directory of the agent.
        const Json& check = preset.at("check");
        expectArgv(check);
        ASSERT_EQ(check.size(), 4U);
        EXPECT_EQ(check[1], "check");
        EXPECT_EQ(check[2], ".");
        EXPECT_EQ(check[3], claude ? "claude" : "agy");
        // In the worktree of a change set the check passes, and in the main checkout of a repository it fails.
        const Ran passed = runSampleCommand(check, dir, false, dir.file("pw/.worktrees/fix-x/Afterglow"));
        EXPECT_EQ(passed.status, 0) << passed.out;
        const Ran failed = runSampleCommand(check, dir, false, dir.file("pw/Afterglow"));
        EXPECT_EQ(failed.status, 1) << failed.out;
        EXPECT_NE(failed.out.find("main checkout"), std::string::npos) << failed.out;
        // A first prompt is one more argument after the command (`prompt_flag` is ""). The options of claude
        // that take a list would take the prompt as one more entry, so the last option takes no value.
        if (claude) {
            EXPECT_EQ(preset.at("prompt_flag"), "");
            EXPECT_EQ(preset.at("argv").back(), "--strict-mcp-config");
        }

        // The `bots` package starts the bot with the same command and environment.
        const Json& own = config.at("bots")["bots"][id];
        ASSERT_TRUE(own.is_object()) << id;
        EXPECT_EQ(own.at("argv"), preset.at("argv")) << id;
        EXPECT_EQ(own.at("env"), preset.at("env")) << id;
        EXPECT_EQ(own.at("prompt_flag"), preset.at("prompt_flag")) << id;
        EXPECT_TRUE(own.at("open") == "tab" || own.at("open") == "split") << id;
    }
    EXPECT_EQ(config.at("bots")["bots"].size(), presets.size());
}

TEST(FleetConfig, TheOptionsOfTheSampleAreOptionsOfThePackage)
{
    const Json package = manifest();
    ASSERT_TRUE(package.is_object());
    const Json own = sample()["Scripts"]["config"]["bots"];
    ASSERT_TRUE(own.is_object());
    for (const auto& [key, value] : own.items()) {
        ASSERT_TRUE(package.at("config").contains(key)) << key;
        EXPECT_EQ(value.type(), package.at("config")[key].type()) << key;
    }
    // The package and the sections name one nocti.
    EXPECT_EQ(own.at("nocti"), sample()["Scripts"]["config"]["agent-fleet"]["needs_command"][0]);
}

TEST(FleetConfig, TheManifestOfThePackageFollowsTheRulesOfAfterglow)
{
    const Json package = manifest();
    ASSERT_TRUE(package.is_object());
    // The id of an installed package is the name of its directory.
    EXPECT_EQ(package.at("id"), std::filesystem::path(NOCTI_PACKAGE_DIR).filename().string());
    EXPECT_TRUE(std::regex_match(package.at("version").get<std::string>(), std::regex("[0-9]+\\.[0-9]+\\.[0-9]+")));
    EXPECT_EQ(package.at("api_version"), 1);
    EXPECT_LE(package.at("description").get<std::string>().size(), 512U);
    ASSERT_TRUE(package.at("modules").contains(package.at("entry").get<std::string>()));
    for (const auto& [name, file] : package.at("modules").items())
        EXPECT_TRUE(std::filesystem::is_regular_file(std::string(NOCTI_PACKAGE_DIR) + "/" + file.get<std::string>()))
            << name;
    // The package sets at most 24 commands at runtime: with those of the manifest, at most 64.
    EXPECT_LE(package.at("commands").size() + 24, 64U);
    const std::regex commandName("[A-Za-z0-9_][A-Za-z0-9_-]{0,63}");
    for (const auto& [name, command] : package.at("commands").items()) {
        EXPECT_TRUE(std::regex_match(name, commandName)) << name;
        EXPECT_FALSE(command.at("summary").get<std::string>().empty()) << name;
        for (const char* field : {"summary", "usage", "palette"}) {
            if (!command.contains(field))
                continue;
            for (const unsigned char c : command[field].get<std::string>())
                EXPECT_GE(c, 0x20) << name;
        }
    }
    // The three filters of the task list are in the palette.
    for (const char* name : {"tasks", "tasks-all", "tasks-today"})
        EXPECT_TRUE(package.at("commands")[name].contains("palette")) << name;
    // Each permission has its reason, and the package asks for no more than these.
    std::set<std::string> permissions;
    for (const auto& [name, reason] : package.at("permissions").items()) {
        permissions.insert(name);
        EXPECT_FALSE(reason.get<std::string>().empty()) << name;
    }
    EXPECT_EQ(permissions, (std::set<std::string>{"open_url", "process", "terminal.read"}));
}
