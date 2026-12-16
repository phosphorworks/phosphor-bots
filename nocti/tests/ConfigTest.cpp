// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Config.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <functional>
#include <fstream>
#include <stdexcept>

#include <sys/stat.h>
#include <unistd.h>

using namespace Nocti;

namespace {

std::string failure(const std::function<void()>& run)
{
    try {
        run();
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return {};
}

} // namespace

TEST(NoctiConfig, EnvText)
{
    const auto values = parseEnvText("# a comment\n\nNOCTI_TOKEN = \"abc\"\nNOCTI_OWNER=42\r\n");
    EXPECT_EQ(values.at("NOCTI_TOKEN"), "abc");
    EXPECT_EQ(values.at("NOCTI_OWNER"), "42");
    EXPECT_NE(failure([] {
                  parseEnvText("A=1\nA=2\n");
              }).find("set twice"),
              std::string::npos);
    EXPECT_NE(failure([] {
                  parseEnvText("just words\n");
              }).find("line 1"),
              std::string::npos);
}

TEST(NoctiConfig, Settings)
{
    const Config config = parseConfig(
        {{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_TRUSTED", "7, 42,8"}, {"NOCTI_CHANNELS", "100"}});
    EXPECT_EQ(config.owner, 42u);
    EXPECT_EQ(config.trusted, (std::set<Snowflake>{7, 8})) << "the owner is no trusted one";
    EXPECT_EQ(config.channels, (std::set<Snowflake>{100}));
    EXPECT_NE(failure([] {
                  parseConfig({{"NOCTI_OWNER", "42"}});
              }).find("NOCTI_TOKEN"),
              std::string::npos);
    EXPECT_NE(failure([] {
                  parseConfig({{"NOCTI_TOKEN", "t"}});
              }).find("NOCTI_OWNER"),
              std::string::npos);
    EXPECT_NE(failure([] {
                  parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_USERS", "1"}});
              }).find("no such setting"),
              std::string::npos);
    EXPECT_NE(failure([] {
                  parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_TRUSTED", "bob"}});
              }).find("not an id"),
              std::string::npos);
}

TEST(NoctiConfig, AFileOthersMayReadIsRefused)
{
    const auto path = std::filesystem::temp_directory_path() / ("nocti-env-" + std::to_string(::getpid()));
    std::ofstream(path) << "NOCTI_TOKEN=t\nNOCTI_OWNER=42\n";
    ::chmod(path.c_str(), 0644);
    EXPECT_NE(failure([&] {
                  loadConfig(path.string());
              }).find("mode 644"),
              std::string::npos);
    ::chmod(path.c_str(), 0600);
    EXPECT_EQ(loadConfig(path.string()).owner, 42u);
    std::filesystem::remove(path);
    EXPECT_NE(failure([&] {
                  loadConfig(path.string());
              }).find("no such file"),
              std::string::npos);
}

TEST(NoctiConfig, TheBotGivesTheDefaults)
{
    const Config nocti = parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}});
    EXPECT_EQ(nocti.bot, "nocti");
    EXPECT_EQ(nocti.name, "Nocti");
    EXPECT_EQ(nocti.command, "nocti");
    const Config phee = parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}}, "phee");
    EXPECT_EQ(phee.name, "Phee");
    EXPECT_EQ(phee.command, "phee");
    const Config named = parseConfig(
        {{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_NAME", "Pheobe"}, {"NOCTI_COMMAND", "phee_bot"}}, "phee");
    EXPECT_EQ(named.name, "Pheobe");
    EXPECT_EQ(named.command, "phee_bot");
    EXPECT_NE(failure([] {
                  parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}}, "Phee");
              }).find("--bot"),
              std::string::npos);
    EXPECT_NE(failure([] {
                  parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_NAME", "@everyone"}});
              }).find("NOCTI_NAME"),
              std::string::npos);
    EXPECT_NE(failure([] {
                  parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_COMMAND", "Phee"}});
              }).find("NOCTI_COMMAND"),
              std::string::npos);
    EXPECT_TRUE(validBot("phee-2"));
    EXPECT_FALSE(validBot("-phee"));
    EXPECT_FALSE(validBot("../x"));
}

TEST(NoctiConfig, TheFoldersAndThePersonaAreTheBots)
{
    const auto dir = std::filesystem::temp_directory_path() / ("nocti-bot-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    const auto env = dir / "phee.env";
    std::ofstream(env) << "NOCTI_TOKEN=t\nNOCTI_OWNER=42\nNOCTI_PERSONA=phee.md\n";
    ::chmod(env.c_str(), 0600);
    std::ofstream(dir / "phee.md") << "A note.\n## greeting\nhi from {name}\n";
    ::chmod((dir / "phee.md").c_str(), 0644);
    const Config config = loadConfig(env.string(), "phee");
    EXPECT_EQ(config.persona.greeting, "hi from {name}") << "a relative path is in the env file's folder";
    EXPECT_TRUE(config.stateDir.ends_with("/phee")) << config.stateDir;
    EXPECT_TRUE(config.cacheDir.ends_with("/phee")) << config.cacheDir;
    EXPECT_TRUE(defaultEnvPath("phee").ends_with("/phee/phee.env"));
    ::chmod((dir / "phee.md").c_str(), 0666);
    EXPECT_NE(failure([&] {
                  loadConfig(env.string(), "phee");
              }).find("other users may change"),
              std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST(NoctiConfig, TheCardIsReadAndChecked)
{
    const auto dir = std::filesystem::temp_directory_path() / ("nocti-card-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    const auto env = dir / "phee.env";
    const auto write = [&](const std::string& card) {
        std::ofstream(dir / "card.md") << card;
    };
    std::ofstream(env) << "NOCTI_TOKEN=t\nNOCTI_OWNER=42\nNOCTI_CARD=card.md\n";
    ::chmod(env.c_str(), 0600);
    write("# Phee\n\nPhee, a bot.\n");
    EXPECT_EQ(loadConfig(env.string(), "phee").card, "# Phee\n\nPhee, a bot.\n")
        << "a relative path is in the env file's folder";
    write("# Phee\n\nIt runs on 10.17.0.7:8090.\n");
    EXPECT_NE(failure([&] {
                  loadConfig(env.string(), "phee");
              })
                  .find("NOCTI_CARD: " + (dir / "card.md").string()
                        + ": its introduction hits the outbound rule "
                          "private-address"),
              std::string::npos);
    write("# Phee\n");
    EXPECT_NE(failure([&] {
                  loadConfig(env.string(), "phee");
              }).find("no text"),
              std::string::npos);
    std::filesystem::remove(dir / "card.md");
    EXPECT_NE(failure([&] {
                  loadConfig(env.string(), "phee");
              }).find("NOCTI_CARD"),
              std::string::npos);
    EXPECT_TRUE(parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}}).card.empty()) << "none by default";
    std::filesystem::remove_all(dir);
}

TEST(NoctiConfig, Roles)
{
    const Config config = parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_ROLES", "500,501"}});
    EXPECT_EQ(config.roles, (std::set<Snowflake>{500, 501}));
    EXPECT_TRUE(parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}}).roles.empty());
    EXPECT_NE(failure([] {
                  parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_ROLES", "bots"}});
              }).find("NOCTI_ROLES"),
              std::string::npos);
}

TEST(NoctiConfig, AgentChannels)
{
    const Config config =
        parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_AGENT_CHANNELS", "600, 601"}});
    EXPECT_EQ(config.agentChannels, (std::set<Snowflake>{600, 601}));
    EXPECT_NE(failure([] {
                  parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_AGENT_CHANNELS", "#agents"}});
              }).find("NOCTI_AGENT_CHANNELS"),
              std::string::npos);
}

TEST(NoctiConfig, AgentFloorAndAdminRole)
{
    const Config config = parseConfig({{"NOCTI_TOKEN", "t"},
                                       {"NOCTI_OWNER", "42"},
                                       {"NOCTI_AGENT_CHANNELS", "700,600"},
                                       {"NOCTI_AGENT_FLOOR", "5"},
                                       {"NOCTI_ADMIN_ROLE", "830"}});
    EXPECT_EQ(config.agentFloor, 5);
    EXPECT_EQ(config.adminRole, 830u);
    EXPECT_EQ(config.firstAgentChannel, 700u) << "the first as written, not the lowest";
    EXPECT_EQ(parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}}).agentFloor, 0) << "off by default";
    EXPECT_NE(failure([] {
                  parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_AGENT_FLOOR", "101"}});
              }).find("NOCTI_AGENT_FLOOR"),
              std::string::npos);
    EXPECT_NE(failure([] {
                  parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_ADMIN_ROLE", "admins"}});
              }).find("NOCTI_ADMIN_ROLE"),
              std::string::npos);
}

TEST(NoctiConfig, TheTaskListKeys)
{
    const std::map<std::string, std::string> base = {{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}};
    auto values = base;
    values["NOCTI_ACCOUNT"] = "claude-2";
    values["NOCTI_TASK_ROLES"] = "worker,reviewer";
    values["NOCTI_MODELS"] = "worker=claude-opus-4-7,verifier=qwen3-route:8b";
    values["NOCTI_TASKS_DB"] = "/tmp/x/tasks.db";
    values["NOCTI_WORK_ROOT"] = "/home/me/Projects/phosphor-works";
    values["NOCTI_FLEET_REFRESH"] = "0";
    const Config config = parseConfig(values, "phee");
    EXPECT_EQ(config.account, "claude-2");
    EXPECT_EQ(config.taskRoles, "worker,reviewer");
    EXPECT_EQ(config.models.at("verifier"), "qwen3-route:8b");
    EXPECT_EQ(config.modelsText, "worker=claude-opus-4-7,verifier=qwen3-route:8b");
    EXPECT_EQ(config.tasksDb, "/tmp/x/tasks.db");
    EXPECT_EQ(config.workRoot, "/home/me/Projects/phosphor-works");
    EXPECT_FALSE(config.fleetRefresh);
    // The defaults.
    const Config plain = parseConfig(base);
    EXPECT_EQ(plain.account, "");
    EXPECT_TRUE(plain.models.empty());
    EXPECT_TRUE(plain.fleetRefresh);
    const auto refused = [&](const char* key, const char* value) {
        auto wrong = base;
        wrong[key] = value;
        return failure([&] {
            parseConfig(wrong);
        });
    };
    EXPECT_NE(refused("NOCTI_ACCOUNT", "my account").find("NOCTI_ACCOUNT"), std::string::npos);
    EXPECT_NE(refused("NOCTI_TASK_ROLES", "boss").find("NOCTI_TASK_ROLES"), std::string::npos);
    EXPECT_NE(refused("NOCTI_MODELS", "worker").find("NOCTI_MODELS"), std::string::npos);
    EXPECT_NE(refused("NOCTI_MODELS", "worker=a,worker=b").find("NOCTI_MODELS"), std::string::npos);
    EXPECT_NE(refused("NOCTI_MODELS", "boss=a").find("NOCTI_MODELS"), std::string::npos);
    EXPECT_NE(refused("NOCTI_TASKS_DB", "tasks.db").find("absolute"), std::string::npos);
    EXPECT_NE(refused("NOCTI_WORK_ROOT", "~/Projects").find("absolute"), std::string::npos);
    EXPECT_NE(refused("NOCTI_FLEET_REFRESH", "yes").find("NOCTI_FLEET_REFRESH"), std::string::npos);
}
