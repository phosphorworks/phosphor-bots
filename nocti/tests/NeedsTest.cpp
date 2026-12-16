// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Needs.h"

#include "Status.h"
#include "TestDir.h"

#include <gtest/gtest.h>

using namespace Nocti;
using Json = nlohmann::json;

namespace {

NewTask request(const std::string& text)
{
    NewTask task;
    task.request = text;
    task.source = "cli";
    return task;
}

} // namespace

TEST(Needs, NothingWaitsInANewList)
{
    const TestDir dir("needs");
    TaskList list(dir.file("tasks.db"));
    EXPECT_EQ(needsOwner(list), Json::array());
    EXPECT_EQ(needsText(needsOwner(list)), "nothing waits for the owner\n");
}

TEST(Needs, AQuestionHasOneActionForEachOption)
{
    const TestDir dir("needs");
    std::int64_t clock = 5000;
    TaskList list(dir.file("tasks.db"), [&] {
        return clock;
    });
    list.add(request("a task"));
    list.claim(1, "aster", "agy");
    const Question asked = list.ask(1, "aster", "Which base?", {"main", "--force it"});
    const Json needs = needsOwner(list);
    ASSERT_EQ(needs.size(), 1U);
    const Json& item = needs[0];
    EXPECT_EQ(item["kind"], "question");
    EXPECT_EQ(item["bot"], "aster");
    EXPECT_EQ(item["task"], "T-1");
    EXPECT_EQ(item["text"], "Which base?");
    EXPECT_EQ(item["since"], 5000);
    EXPECT_EQ(item["question"], asked.id);
    EXPECT_EQ(item["options"], Json::array({"main", "--force it"}));
    const Json prefix = {"nocti", "tasks", "answer", "T-1", "--question", std::to_string(asked.id), "--"};
    EXPECT_EQ(item["answer_argv"], prefix);
    ASSERT_EQ(item["actions"].size(), 2U);
    EXPECT_EQ(item["actions"][0]["label"], "main");
    Json first = prefix;
    first.push_back("main");
    EXPECT_EQ(item["actions"][0]["argv"], first);
    EXPECT_EQ(item["actions"][1]["argv"].back(), "--force it");
    EXPECT_EQ(needsText(needs), clockText(5000) + " question aster T-1: Which base? [main | --force it]\n");
    // The program of the command lines is the caller's choice.
    EXPECT_EQ(needsOwner(list, "/opt/bin/nocti")[0]["actions"][0]["argv"][0], "/opt/bin/nocti");

    // An answered question, and the question of a task that ended, wait no more.
    list.answer(1, "main");
    EXPECT_TRUE(needsOwner(list).empty());
    list.ask(1, "aster", "And the name?", {});
    ASSERT_EQ(needsOwner(list).size(), 1U);
    EXPECT_TRUE(needsOwner(list)[0]["actions"].empty());
    // The item is of the bot that has the task now, which gets the answer.
    list.give(1, "phee");
    EXPECT_EQ(needsOwner(list)[0]["bot"], "phee");
    // A task that has no bot now keeps the bot that asked.
    list.route(1, "big");
    EXPECT_EQ(list.get(1)->bot, "");
    EXPECT_EQ(needsOwner(list)[0]["bot"], "aster");
    EXPECT_TRUE(list.pendingAnswers("aster").empty());
    list.cancel(1);
    EXPECT_TRUE(needsOwner(list).empty());
}

TEST(Needs, ASlotNoticeAndAStoppedCallAreItemsOfTheBotsTask)
{
    const TestDir dir("needs");
    std::int64_t clock = 100;
    TaskList list(dir.file("tasks.db"), [&] {
        return clock;
    });
    list.add(request("a task"));
    list.claim(1, "nocti", "claude-1");
    clock = 200;
    list.notice("slot", "slot 1: nocti holds it for over 15 minutes, since 10:00: cmake --build build", 0, "nocti",
                "slot:1:4242:77");
    list.notice("route", "T-9 stays open: no bot is free", 0, {}, "wait-T-9");
    clock = 150;
    EXPECT_TRUE(
        list.recordAsk("phee", "session-1", "/w", "git tag v1.0.0", "a tag: only on the owner's word", "call-1"));
    clock = 300;
    const Json needs = needsOwner(list);
    ASSERT_EQ(needs.size(), 2U) << needs.dump(2);
    // The oldest first.
    EXPECT_EQ(needs[0]["kind"], "ask");
    EXPECT_EQ(needs[0]["bot"], "phee");
    EXPECT_TRUE(needs[0]["task"].is_null()); // phee has no task
    EXPECT_EQ(needs[0]["text"], "a tag: only on the owner's word");
    EXPECT_EQ(needs[0]["reason"], "a tag: only on the owner's word");
    EXPECT_EQ(needs[0]["command"], "git tag v1.0.0");
    EXPECT_EQ(needs[0]["session"], "session-1");
    EXPECT_EQ(needs[0]["call"], "call-1");
    EXPECT_EQ(needs[0]["directory"], "/w");
    EXPECT_EQ(needs[0]["since"], 150);
    EXPECT_EQ(needs[0]["actions"], Json::array());
    EXPECT_EQ(needs[1]["kind"], "slot");
    EXPECT_EQ(needs[1]["bot"], "nocti");
    EXPECT_EQ(needs[1]["task"], "T-1");
    EXPECT_EQ(needs[1]["slot"], 1);
    EXPECT_EQ(needs[1]["key"], "slot:1:4242:77");
    EXPECT_EQ(needs[1]["actions"], Json::array());
    const std::string text = needsText(needs);
    EXPECT_NE(text.find("ask phee: a tag: only on the owner's word (git tag v1.0.0)\n"), std::string::npos) << text;
    EXPECT_NE(text.find("slot nocti T-1: slot 1: nocti holds it"), std::string::npos) << text;
}
