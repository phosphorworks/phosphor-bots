// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Mailbox.h"

#include "TestDir.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include <sys/types.h>

using namespace Nocti;

namespace {

std::vector<std::string> readLines(const std::string& path)
{
    std::ifstream in(path);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);)
        lines.push_back(line);
    return lines;
}

} // namespace

TEST(Mailbox, SendReadAndPermissions)
{
    const TestDir dir("mailbox");
    const std::string ipc = dir.file("ipc");

    const MailMessage m1 = sendMail(ipc, "aster", "phee", "  build ready\nwith\ttabs\x07  ", "handoff", 42, 1000);
    EXPECT_EQ(m1.seq, 1U);
    EXPECT_EQ(m1.at, 1000);
    EXPECT_EQ(m1.from, "aster");
    EXPECT_EQ(m1.to, "phee");
    EXPECT_EQ(m1.kind, "handoff");
    EXPECT_EQ(m1.task, 42);
    EXPECT_EQ(m1.body, "build ready\nwith\ttabs");

    const MailMessage m2 = sendMail(ipc, "nocti", "phee", "second note", "", 0, 1010);
    EXPECT_EQ(m2.seq, 2U);
    EXPECT_EQ(m2.kind, "note");

    const auto others = std::filesystem::perms::group_all | std::filesystem::perms::others_all;
    EXPECT_EQ(std::filesystem::status(ipc).permissions() & others, std::filesystem::perms::none);
    EXPECT_EQ(std::filesystem::status(ipc + "/phee.jsonl").permissions() & others, std::filesystem::perms::none);

    const ReadMailResult all = readMail(ipc, "phee");
    EXPECT_EQ(all.ackSeq, 0U);
    EXPECT_EQ(all.lastSeq, 2U);
    ASSERT_EQ(all.messages.size(), 2U);
    EXPECT_EQ(all.messages[0].seq, 1U);
    EXPECT_EQ(all.messages[0].body, "build ready\nwith\ttabs");
    EXPECT_EQ(all.messages[1].seq, 2U);

    // Filter by afterSeq and limit.
    const ReadMailResult after1 = readMail(ipc, "phee", {1, false, 1});
    ASSERT_EQ(after1.messages.size(), 1U);
    EXPECT_EQ(after1.messages[0].seq, 2U);
}

TEST(Mailbox, ValidationRejectsInvalidInputs)
{
    const TestDir dir("mailbox");
    const std::string ipc = dir.file("ipc");

    EXPECT_THROW(sendMail(ipc, "Aster", "phee", "hi"), MailboxError);
    EXPECT_THROW(sendMail(ipc, "aster", "../phee", "hi"), MailboxError);
    EXPECT_THROW(sendMail(ipc, "aster", "phee", "hi", "bad kind"), MailboxError);
    EXPECT_THROW(sendMail(ipc, "aster", "phee", "hi", std::string(MaxMailKindBytes + 1, 'a')), MailboxError);
    EXPECT_THROW(sendMail(ipc, "aster", "phee", "hi", "note", -1), MailboxError);
    EXPECT_THROW(sendMail(ipc, "aster", "phee", "   \n\t  "), MailboxError);
    EXPECT_THROW(sendMail(ipc, "aster", "phee", std::string(MaxMailBodyBytes + 1, 'x')), MailboxError);
    EXPECT_THROW(readMail(ipc, "BadBot"), MailboxError);
    EXPECT_THROW(ackMail(ipc, "BadBot", 1), MailboxError);
}

TEST(Mailbox, SkipsCorruptAndTruncatedTrailingLinesSafely)
{
    const TestDir dir("mailbox");
    const std::string ipc = dir.file("ipc");

    sendMail(ipc, "aster", "nocti", "first valid", "note", 1, 100);
    // Simulate a crash leaving a truncated JSON line with no trailing newline.
    {
        std::ofstream out(ipc + "/nocti.jsonl", std::ios::app | std::ios::binary);
        out << "{\"seq\":2,\"from\":\"aster\",\"body\":\"trun";
    }
    const ReadMailResult mid = readMail(ipc, "nocti");
    ASSERT_EQ(mid.messages.size(), 1U);
    EXPECT_EQ(mid.messages[0].seq, 1U);
    EXPECT_EQ(mid.lastSeq, 1U);

    // Appending after a truncated trailing line without '\n' must start on a fresh line and keep seq monotonic.
    const MailMessage next = sendMail(ipc, "phee", "nocti", "recovered cleanly", "note", 2, 200);
    EXPECT_EQ(next.seq, 2U);

    const ReadMailResult after = readMail(ipc, "nocti");
    ASSERT_EQ(after.messages.size(), 2U);
    EXPECT_EQ(after.messages[0].seq, 1U);
    EXPECT_EQ(after.messages[1].seq, 2U);
    EXPECT_EQ(after.messages[1].body, "recovered cleanly");
}

TEST(Mailbox, CompactsAtMaxMailboxMessagesKeepingMonotonicSeq)
{
    const TestDir dir("mailbox");
    const std::string ipc = dir.file("ipc");

    constexpr std::size_t Total = MaxMailboxMessages + 5;
    for (std::size_t i = 1; i <= Total; ++i) {
        const MailMessage sent =
            sendMail(ipc, "aster", "vesper", std::format("msg {}", i), "note", 0, static_cast<std::int64_t>(1000 + i));
        EXPECT_EQ(sent.seq, i);
    }

    const auto rawLines = readLines(ipc + "/vesper.jsonl");
    EXPECT_EQ(rawLines.size(), MaxMailboxMessages);

    const ReadMailResult all = readMail(ipc, "vesper", {0, false, MaxMailboxMessages});
    EXPECT_EQ(all.lastSeq, Total);
    ASSERT_EQ(all.messages.size(), MaxMailboxMessages);
    EXPECT_EQ(all.messages.front().seq, Total - MaxMailboxMessages + 1);
    EXPECT_EQ(all.messages.back().seq, Total);
}

TEST(Mailbox, UnreadAndMonotonicAck)
{
    const TestDir dir("mailbox");
    const std::string ipc = dir.file("ipc");

    sendMail(ipc, "aster", "nocti", "one", "note", 0, 100);
    sendMail(ipc, "aster", "nocti", "two", "note", 0, 101);
    sendMail(ipc, "aster", "nocti", "three", "note", 0, 102);

    EXPECT_EQ(ackMail(ipc, "nocti", 2), 2U);
    // Monotonic: acking a smaller seq must not lower ack_seq.
    EXPECT_EQ(ackMail(ipc, "nocti", 1), 2U);

    const ReadMailResult unread = readMail(ipc, "nocti", {0, true, 50});
    EXPECT_EQ(unread.ackSeq, 2U);
    EXPECT_EQ(unread.lastSeq, 3U);
    ASSERT_EQ(unread.messages.size(), 1U);
    EXPECT_EQ(unread.messages[0].seq, 3U);
    EXPECT_EQ(unread.messages[0].body, "three");
}

TEST(Mailbox, ParsesProcStatStartTimeWithSpacesAndParens)
{
    // Field 22 is 987654321; comm contains spaces and nested parentheses.
    const std::string stat =
        "4242 (Web Content (worker) 1) S 1 4242 4242 0 -1 4194304 100 0 0 0 10 20 0 0 20 0 4 0 "
        "987654321 123456 789 18446744073709551615 0 0 0 0 0 0 0 0 0 0 0 0 17 3 0 0 0 0 0\n";
    EXPECT_EQ(parseProcStatStartTime(stat), 987654321ULL);

    const std::string simple = "1 (systemd) S 0 1 1 0 -1 4194560 1 2 3 4 5 6 7 8 9 10 11 12 55 0 0";
    EXPECT_EQ(parseProcStatStartTime(simple), 55ULL);

    EXPECT_FALSE(parseProcStatStartTime(""));
    EXPECT_FALSE(parseProcStatStartTime("4242 no-parens S 1 2 3"));
    EXPECT_FALSE(parseProcStatStartTime("4242 (short) S 1 2 3"));
    EXPECT_FALSE(parseProcStatStartTime("4242 (bad) S 0 1 1 0 -1 0 1 2 3 4 5 6 7 8 9 10 11 12 notanumber"));
}

TEST(Mailbox, LivePeersFiltersDeadAndReusedPidsAndPreservesUnrelatedFiles)
{
    const TestDir dir("mailbox");
    const std::string ipc = dir.file("ipc");

    registerPeer(ipc, {"aster", 1001, 500, "/work/a", 10, 1000});
    registerPeer(ipc, {"phee", 1002, 600, "/work/b", 11, 1000});
    registerPeer(ipc, {"vesper", 1003, 700, "/work/c", 12, 1000});
    registerPeer(ipc, {"nocti", 0, 0, "/work/d", 0, 950});
    registerPeer(ipc, {"tavi", 0, 0, "/work/e", 0, 500});

    // Drop an unrelated file into peers/ and verify livePeers leaves it untouched.
    const std::string unrelated = ipc + "/peers/README.txt";
    {
        std::ofstream out(unrelated);
        out << "keep me\n";
    }

    // Mock probe: pid 1001 matches pid_start 500 (alive), pid 1002 dead, pid 1003 reused with different start time.
    const PeerProbe probe = [](std::int64_t pid, std::uint64_t pidStart) {
        if (pid == 1001 && pidStart == 500)
            return true;
        if (pid == 1003 && pidStart == 999)
            return true;
        return false;
    };

    const auto peers = livePeers(ipc, 1100, probe, /*pruneDead=*/false);
    ASSERT_EQ(peers.size(), 2U);
    EXPECT_EQ(peers[0].bot, "aster");
    EXPECT_EQ(peers[0].pid, 1001);
    EXPECT_EQ(peers[0].task, 10);
    EXPECT_EQ(peers[1].bot, "nocti");
    // With pruneDead=false, dead peer files remain on disk.
    EXPECT_TRUE(std::filesystem::exists(ipc + "/peers/phee.json"));
    EXPECT_TRUE(std::filesystem::exists(ipc + "/peers/vesper.json"));
    EXPECT_TRUE(std::filesystem::exists(ipc + "/peers/tavi.json"));

    // With pruneDead=true, dead and reused-PID peer files are removed while unrelated files stay.
    const auto pruned = livePeers(ipc, 1100, probe, /*pruneDead=*/true);
    ASSERT_EQ(pruned.size(), 2U);
    EXPECT_TRUE(std::filesystem::exists(ipc + "/peers/aster.json"));
    EXPECT_TRUE(std::filesystem::exists(ipc + "/peers/nocti.json"));
    EXPECT_FALSE(std::filesystem::exists(ipc + "/peers/phee.json"));
    EXPECT_FALSE(std::filesystem::exists(ipc + "/peers/vesper.json"));
    EXPECT_FALSE(std::filesystem::exists(ipc + "/peers/tavi.json"));
    EXPECT_TRUE(std::filesystem::exists(unrelated));

    // Negative and out-of-range PIDs are rejected.
    EXPECT_THROW(registerPeer(ipc, {"aster", -1, 0, "/work", 0, 1000}), MailboxError);
    if constexpr (sizeof(std::int64_t) > sizeof(pid_t)) {
        const std::int64_t tooLarge = static_cast<std::int64_t>(std::numeric_limits<pid_t>::max()) + 1;
        EXPECT_THROW(registerPeer(ipc, {"aster", tooLarge, 0, "/work", 0, 1000}), MailboxError);
        EXPECT_FALSE(processStartTime(tooLarge));
    }
    EXPECT_FALSE(processStartTime(-5));

    // Symlink peer files are skipped without following or removing their target.
    const std::string target = dir.file("outside.json");
    {
        std::ofstream out(target);
        out << R"({"bot":"rhea","pid":1001,"pid_start":500,"cwd":"/","task":0,"updated_at":1000})" << "\n";
    }
    std::filesystem::create_symlink(target, ipc + "/peers/rhea.json");
    const auto afterLink = livePeers(ipc, 1100, probe, /*pruneDead=*/true);
    EXPECT_EQ(afterLink.size(), 2U);
    EXPECT_TRUE(std::filesystem::exists(target));

    // Symlink mailbox files are refused by O_NOFOLLOW.
    const std::string mailTarget = dir.file("mail-target.jsonl");
    {
        std::ofstream out(mailTarget);
        out << "";
    }
    std::filesystem::create_symlink(mailTarget, ipc + "/rhea.jsonl");
    EXPECT_THROW(sendMail(ipc, "aster", "rhea", "should not follow symlink", "note", 0, 1100), MailboxError);

    // unregisterPeer respects expectedPid.
    EXPECT_FALSE(unregisterPeer(ipc, "aster", 9999));
    EXPECT_TRUE(std::filesystem::exists(ipc + "/peers/aster.json"));
    EXPECT_TRUE(unregisterPeer(ipc, "aster", 1001));
    EXPECT_FALSE(std::filesystem::exists(ipc + "/peers/aster.json"));
}

TEST(Mailbox, DefaultIpcDirHonorsEnvOverride)
{
    struct EnvGuard
    {
        std::string oldVal;
        bool had = false;
        EnvGuard()
        {
            if (const char* v = std::getenv("NOCTI_IPC_DIR")) {
                oldVal = v;
                had = true;
            }
        }
        ~EnvGuard()
        {
            if (had)
                ::setenv("NOCTI_IPC_DIR", oldVal.c_str(), 1);
            else
                ::unsetenv("NOCTI_IPC_DIR");
        }
    } guard;

    const TestDir dir("mailbox-env");
    const std::string custom = dir.file("custom-ipc");
    ::setenv("NOCTI_IPC_DIR", custom.c_str(), 1);
    EXPECT_EQ(defaultIpcDir(), custom);

    ::setenv("NOCTI_IPC_DIR", "relative/ipc", 1);
    EXPECT_THROW(defaultIpcDir(), MailboxError);
}
