// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Config.h"
#include "TestDir.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <format>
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

TEST(NoctiConfig, TheBotsOfARouter)
{
    const auto with = [](const char* key, const std::string& value) {
        return parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {key, value}});
    };
    const Config config = with("NOCTI_ROUTE_BOTS", "nocti:501:claude,phee:502:claude,aster:503:agy");
    ASSERT_EQ(config.routeBots.size(), 3U);
    EXPECT_EQ(config.routeBots[0].bot, "nocti");
    EXPECT_EQ(config.routeBots[1].user, 502U);
    EXPECT_EQ(config.routeBots[2].agent, "agy");
    EXPECT_EQ(config.routeModel, "qwen3-route:8b");
    EXPECT_EQ(config.routeUrl, "http://127.0.0.1:11434");
    for (const char* wrong : {"nocti", "nocti:501", "nocti:x:claude", "nocti:501:codex", "Nocti:501:claude",
                              "nocti:501:claude,nocti:502:claude", "nocti:501:claude,phee:501:claude"})
        EXPECT_THROW(with("NOCTI_ROUTE_BOTS", wrong), std::runtime_error) << wrong;
    EXPECT_EQ(with("NOCTI_ROUTE_ROLES", "820,821").routeRoles, (std::set<Snowflake>{820, 821}));
    EXPECT_THROW(with("NOCTI_ROUTE_ROLES", "admins"), std::runtime_error);
    EXPECT_EQ(with("NOCTI_ROUTE_MODEL", "qwen3:8b").routeModel, "qwen3:8b");
    // A model of Ollama can have a namespace.
    EXPECT_EQ(with("NOCTI_ROUTE_MODEL", "hf.co/someone/route:Q4_K_M").routeModel, "hf.co/someone/route:Q4_K_M");
    EXPECT_THROW(with("NOCTI_ROUTE_MODEL", "a model"), std::runtime_error);
    EXPECT_EQ(with("NOCTI_ROUTE_SCORE", "0.93").routeScore, "0.93");
    EXPECT_EQ(with("NOCTI_ROUTE_SCORE", "36/38 93%").routeScore, "36/38 93%");
    for (const char* wrong : {"best", "0.9;rm", "12345678901234567"})
        EXPECT_THROW(with("NOCTI_ROUTE_SCORE", wrong), std::runtime_error) << wrong;
    EXPECT_EQ(with("NOCTI_ROUTE_URL", "http://127.0.0.1:8097").routeUrl, "http://127.0.0.1:8097");
    EXPECT_EQ(with("NOCTI_ROUTE_URL", "http://localhost:11434/").routeUrl, "http://localhost:11434");
    EXPECT_EQ(with("NOCTI_ROUTE_URL", "http://[::1]:11434").routeUrl, "http://[::1]:11434");
    // The owner's messages go to the model: only a server on this computer gets them, and the address has no path.
    for (const char* wrong :
         {"127.0.0.1:8097", "http://", "http://192.168.1.5:11434", "http://ollama.example:11434",
          "https://ollama.example", "https://127.0.0.1:11434", "http://127.0.0.1:11434/v1",
          "http://127.0.0.1:11434?x=1", "http://127.0.0.1:80@other.example", "http://127.0.0.1.other.example"})
        EXPECT_THROW(with("NOCTI_ROUTE_URL", wrong), std::runtime_error) << wrong;
}

TEST(NoctiConfig, DirectMinutesDefaultsToUnlimitedAndAcceptsZeroTo120)
{
    const auto with = [](const std::string& value) {
        return parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}, {"NOCTI_DIRECT_MINUTES", value}});
    };
    EXPECT_EQ(parseConfig({{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}}).directMinutes, 0);
    EXPECT_EQ(with("0").directMinutes, 0);
    EXPECT_EQ(with("1").directMinutes, 1);
    EXPECT_EQ(with("30").directMinutes, 30);
    EXPECT_EQ(with("120").directMinutes, 120);
    EXPECT_THROW(with("121"), std::runtime_error);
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
    values["NOCTI_IPC_DIR"] = "/tmp/x/ipc";
    values["NOCTI_WORK_ROOT"] = "/home/me/Projects/phosphor-works";
    values["NOCTI_CLAUDE_CONFIG_DIR"] = "/home/me/.claude-phee";
    values["NOCTI_PREHARNESS_RULES"] = "/etc/nocti/preharness-rules.json";
    values["NOCTI_FLEET_REFRESH"] = "0";
    const Config config = parseConfig(values, "phee");
    EXPECT_EQ(config.account, "claude-2");
    EXPECT_EQ(config.taskRoles, "worker,reviewer");
    EXPECT_EQ(config.models.at("verifier"), "qwen3-route:8b");
    EXPECT_EQ(config.modelsText, "worker=claude-opus-4-7,verifier=qwen3-route:8b");
    EXPECT_EQ(config.tasksDb, "/tmp/x/tasks.db");
    EXPECT_EQ(config.ipcDir, "/tmp/x/ipc");
    EXPECT_EQ(config.workRoot, "/home/me/Projects/phosphor-works");
    EXPECT_EQ(config.claudeConfigDir, "/home/me/.claude-phee");
    EXPECT_EQ(config.preharnessRules, "/etc/nocti/preharness-rules.json");
    EXPECT_FALSE(config.fleetRefresh);
    // The defaults.
    const Config plain = parseConfig(base);
    EXPECT_EQ(plain.account, "");
    EXPECT_EQ(plain.preharnessRules, "");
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
    EXPECT_NE(refused("NOCTI_IPC_DIR", "ipc").find("absolute"), std::string::npos);
    EXPECT_NE(refused("NOCTI_WORK_ROOT", "~/Projects").find("absolute"), std::string::npos);
    EXPECT_NE(refused("NOCTI_CLAUDE_CONFIG_DIR", "~/.claude-phee").find("absolute"), std::string::npos);
    EXPECT_NE(refused("NOCTI_PREHARNESS_RULES", "preharness-rules.json").find("absolute"), std::string::npos);
    EXPECT_NE(refused("NOCTI_FLEET_REFRESH", "yes").find("NOCTI_FLEET_REFRESH"), std::string::npos);
}

TEST(NoctiConfig, TheFluxerBridgeKeysAndSecretFileChecks)
{
    const std::map<std::string, std::string> base = {{"NOCTI_TOKEN", "t"}, {"NOCTI_OWNER", "42"}};
    auto good = base;
    good["NOCTI_BRIDGE_URL"] = "https://bridge.example:8766/";
    good["NOCTI_BRIDGE_SECRET"] = "/tmp/bridge.secret";
    const Config parsed = parseConfig(good);
    EXPECT_EQ(parsed.bridgeUrl, "https://bridge.example:8766");
    EXPECT_EQ(parsed.bridgeSecretPath, "/tmp/bridge.secret");

    auto loopback = base;
    loopback["NOCTI_BRIDGE_URL"] = "http://127.0.0.1:8766/";
    loopback["NOCTI_BRIDGE_SECRET"] = "/tmp/bridge.secret";
    EXPECT_EQ(parseConfig(loopback).bridgeUrl, "http://127.0.0.1:8766");

    // Must set both or neither.
    auto urlOnly = base;
    urlOnly["NOCTI_BRIDGE_URL"] = "https://bridge.example:8766";
    EXPECT_NE(failure([&] {
                  parseConfig(urlOnly);
              }).find("NOCTI_BRIDGE_SECRET"),
              std::string::npos);
    auto secretOnly = base;
    secretOnly["NOCTI_BRIDGE_SECRET"] = "/tmp/bridge.secret";
    EXPECT_NE(failure([&] {
                  parseConfig(secretOnly);
              }).find("NOCTI_BRIDGE_URL"),
              std::string::npos);

    // Remote plain HTTP or paths are rejected.
    auto plainHttp = good;
    plainHttp["NOCTI_BRIDGE_URL"] = "http://bridge.example:8766";
    EXPECT_NE(failure([&] {
                  parseConfig(plainHttp);
              }).find("NOCTI_BRIDGE_URL"),
              std::string::npos);
    auto withPath = good;
    withPath["NOCTI_BRIDGE_URL"] = "https://bridge.example:8766/bridged";
    EXPECT_NE(failure([&] {
                  parseConfig(withPath);
              }).find("NOCTI_BRIDGE_URL"),
              std::string::npos);
    auto relative = good;
    relative["NOCTI_BRIDGE_SECRET"] = "bridge.secret";
    EXPECT_NE(failure([&] {
                  parseConfig(relative);
              }).find("absolute"),
              std::string::npos);

    // loadConfig verifies 0600 permissions and >= 32 bytes.
    const TestDir dir("bridge-config");
    const std::string secretFile = dir.file("bridge.secret");
    const std::string envFile = dir.file("nocti.env");
    const std::string envText = std::format(
        "NOCTI_TOKEN=t\nNOCTI_OWNER=42\nNOCTI_BRIDGE_URL=https://bridge.example:8766\nNOCTI_BRIDGE_SECRET={}\n",
        secretFile);
    dir.write("nocti.env", envText);
    ::chmod(envFile.c_str(), 0600);
    dir.write("bridge.secret", std::string(64, 'k') + "\n");
    ::chmod(secretFile.c_str(), 0600);
    const Config loaded = loadConfig(envFile);
    EXPECT_EQ(loaded.bridgeSecret, std::string(64, 'k'));

    ::chmod(secretFile.c_str(), 0640);
    EXPECT_NE(failure([&] {
                  loadConfig(envFile);
              }).find("mode 640"),
              std::string::npos);

    dir.write("bridge.secret", "too-short\n");
    ::chmod(secretFile.c_str(), 0600);
    EXPECT_NE(failure([&] {
                  loadConfig(envFile);
              }).find("32"),
              std::string::npos);
}
