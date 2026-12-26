// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SlotWatch.h"

#include "TestDir.h"

#include <gtest/gtest.h>

#include <sqlite3.h>

using namespace Nocti;
using Json = nlohmann::json;

namespace {

constexpr std::int64_t Now = 1'000'000;

/// A task list with one bot, and a run-slot that prints @p slots.
struct World : TestDir
{
    std::int64_t clock = Now;
    TaskList list;
    Json slots = Json::array();
    bool answers = true;
    std::vector<std::vector<std::string>> calls;

    World()
        : TestDir("slots")
        , list(file("tasks.db"), [this] {
            return clock;
        })
    {
        list.registerBot({"nocti", "claude-1", "claude", "", "", "", 0, {}, 0, {}});
    }
    CommandRunner runner()
    {
        return [this](const std::vector<std::string>& argv) -> std::optional<std::string> {
            calls.push_back(argv);
            if (!answers)
                return std::nullopt;
            return Json{{"slots", slots}, {"waiters", Json::array()}}.dump();
        };
    }
    bool watch()
    {
        return watchSlots(list, runner(), "/pw", clock);
    }
    std::vector<Notice> slotNotices()
    {
        std::vector<Notice> out;
        for (const auto& notice : list.notices())
            if (notice.kind == "slot")
                out.push_back(notice);
        return out;
    }
    static Json held(int slot, std::int64_t since, const std::string& holder, std::int64_t pid = 4242)
    {
        return {{"slot", slot},
                {"state", "held"},
                {"pid", pid},
                {"pid_start", 77},
                {"holder", holder},
                {"command", {"cmake", "--build", "build", "-j12"}},
                {"since", double(since) + 0.25},
                {"idle_seconds", 0}};
    }
};

} // namespace

TEST(SlotWatch, ASlotHeldOver15MinutesIsOneNotice)
{
    World world;
    world.slots = {World::held(1, Now - 900, "nocti"), {{"slot", 2}, {"state", "free"}}};
    // At 15 minutes it is not yet over the limit.
    EXPECT_FALSE(world.watch());
    EXPECT_TRUE(world.slotNotices().empty());
    EXPECT_EQ(world.calls.at(0), (std::vector<std::string>{"/pw/workspace/tools/run-slot", "--status", "--json"}));
    world.clock = Now + 2;
    EXPECT_TRUE(world.watch());
    auto notices = world.slotNotices();
    ASSERT_EQ(notices.size(), 1U);
    EXPECT_EQ(notices[0].key, "slot:1:4242:77");
    EXPECT_EQ(notices[0].bot, "nocti");
    EXPECT_NE(notices[0].text.find("slot 1: nocti holds it for over 15 minutes"), std::string::npos) << notices[0].text;
    EXPECT_NE(notices[0].text.find("cmake --build build -j12"), std::string::npos);
    // The next passes change nothing while the same run holds the slot.
    world.clock += 600;
    EXPECT_FALSE(world.watch());
    EXPECT_EQ(world.slotNotices().size(), 1U);
    EXPECT_EQ(world.slotNotices()[0].id, notices[0].id);
}

TEST(SlotWatch, TheNoticeGoesWhenTheSlotIsFreeAndANewRunIsANewNotice)
{
    World world;
    world.slots = {World::held(1, Now - 1000, "float-max"), World::held(2, Now - 2000, "", 5000)};
    EXPECT_TRUE(world.watch());
    auto notices = world.slotNotices();
    ASSERT_EQ(notices.size(), 2U);
    // A holder that is no bot of the list gives a notice with no bot, and a run with no name says so.
    for (const auto& notice : notices) {
        EXPECT_EQ(notice.bot, "");
        if (notice.key == "slot:2:5000:77") {
            EXPECT_NE(notice.text.find("a run with no name holds it"), std::string::npos) << notice.text;
        }
    }
    // Slot 1 is free, and another run holds slot 2 for long.
    world.slots = {{{"slot", 1}, {"state", "free"}}, World::held(2, Now - 950, "nocti", 6000)};
    EXPECT_TRUE(world.watch());
    notices = world.slotNotices();
    ASSERT_EQ(notices.size(), 1U);
    EXPECT_EQ(notices[0].key, "slot:2:6000:77");
    // A slot that is held with no record has no start time: no notice.
    world.slots = {{{"slot", 1}, {"state", "unknown"}}, {{"slot", 2}, {"state", "free"}}};
    EXPECT_TRUE(world.watch());
    EXPECT_TRUE(world.slotNotices().empty());
}

TEST(SlotWatch, OffItStartsNoCommandAndClosesItsNotices)
{
    World world;
    world.slots = Json::array({World::held(1, Now - 1000, "nocti")});
    EXPECT_TRUE(world.watch());
    ASSERT_EQ(world.slotNotices().size(), 1U);
    world.list.setSetting("slot-ask", "off");
    world.calls.clear();
    EXPECT_TRUE(world.watch());
    EXPECT_TRUE(world.calls.empty());
    EXPECT_TRUE(world.slotNotices().empty());
    EXPECT_FALSE(world.watch());
    world.list.setSetting("slot-ask", "on");
    EXPECT_TRUE(world.watch());
    EXPECT_EQ(world.slotNotices().size(), 1U);
}

TEST(SlotWatch, AStoredValueThatIsNotOnOrOffCountsAsTheDefault)
{
    World world;
    world.slots = Json::array({World::held(1, Now - 1000, "nocti")});
    world.list.setSetting("slot-ask", "off");
    // A value that `tasks set` refuses can come only from a hand that wrote the file.
    sqlite3* db = nullptr;
    ASSERT_EQ(sqlite3_open(world.file("tasks.db").c_str(), &db), SQLITE_OK);
    ASSERT_EQ(sqlite3_exec(db, "UPDATE settings SET value = 'ON' WHERE key = 'slot-ask'", nullptr, nullptr, nullptr),
              SQLITE_OK);
    sqlite3_close(db);
    EXPECT_TRUE(world.watch());
    EXPECT_EQ(world.slotNotices().size(), 1U);
}

TEST(SlotWatch, NoAnswerOfRunSlotLeavesTheNotices)
{
    World world;
    world.slots = Json::array({World::held(1, Now - 1000, "nocti")});
    EXPECT_TRUE(world.watch());
    world.answers = false;
    EXPECT_FALSE(world.watch());
    EXPECT_EQ(world.slotNotices().size(), 1U);
    // With no folder of the repositories it starts no command.
    world.calls.clear();
    EXPECT_FALSE(watchSlots(world.list, world.runner(), "", world.clock));
    EXPECT_TRUE(world.calls.empty());
    // An answer that is no JSON of run-slot, and values of other types, change nothing and do not stop it.
    world.answers = true;
    world.slots = "none";
    EXPECT_FALSE(world.watch());
    world.slots = {7, {{"slot", "one"}, {"state", "held"}, {"since", "long"}}, {{"state", 3}}};
    EXPECT_TRUE(world.watch());
    EXPECT_TRUE(world.slotNotices().empty());
}

TEST(SlotWatch, TheKeyNamesTheSlotAndItsRun)
{
    const auto key = parseSlotKey("slot:2:6000:77");
    ASSERT_TRUE(key);
    EXPECT_EQ(key->slot, 2);
    EXPECT_EQ(key->pid, 6000);
    EXPECT_EQ(key->pidStart, 77);
    for (const char* wrong : {"", "slot:", "slot:1", "slot:1:2", "slot:1:2:3:4", "slot:a:2:3", "wait-T-1",
                              "slot:1:2:3x", "slot:-1:2:3", "slot:99999:2:3"})
        EXPECT_FALSE(parseSlotKey(wrong)) << wrong;
}

TEST(SlotWatch, HolderWithWorktreeAttributesToBot)
{
    EXPECT_EQ(slotHolderBot("aster"), "aster");
    EXPECT_EQ(slotHolderBot("aster: harden-ipc-systems-244"), "aster");
    EXPECT_EQ(slotHolderBot(" aster: task"), "aster");
    EXPECT_EQ(slotHolderBot("\taster/workspace"), "aster");
    EXPECT_EQ(slotHolderBot("aster/workspace"), "aster");
    EXPECT_EQ(slotHolderBot("phee build"), "phee");
    EXPECT_EQ(slotHolderBot("nocti-2: test"), "nocti-2");
    for (const char* nonBot : {"", ": task", "-bad: task", "Aster: task", "nocti_extra"})
        EXPECT_EQ(slotHolderBot(nonBot), "") << nonBot;

    World world;
    world.slots = Json::array({World::held(1, Now - 1000, "nocti: harden-ipc-systems-244")});
    EXPECT_TRUE(world.watch());
    const auto notices = world.slotNotices();
    ASSERT_EQ(notices.size(), 1U);
    EXPECT_EQ(notices[0].bot, "nocti");
    EXPECT_NE(notices[0].text.find("nocti: harden-ipc-systems-244"), std::string::npos) << notices[0].text;
}
