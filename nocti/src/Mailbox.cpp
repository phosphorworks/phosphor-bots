// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Mailbox.h"

#include "Config.h"
#include "Files.h"
#include "Time.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <limits>
#include <sstream>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace Nocti {

using Json = nlohmann::json;

namespace {

constexpr std::size_t MaxPeerCwdBytes = 1024;

void ensurePrivateDir(const std::filesystem::path& dir)
{
    if (dir.empty())
        throw MailboxError("IPC directory is empty");
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    if (error)
        throw MailboxError(std::format("IPC directory {}: {}", dir.string(), error.message()));
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all, error);
    if (error)
        throw MailboxError(std::format("IPC directory {}: {}", dir.string(), error.message()));
}

void fsyncDir(const std::filesystem::path& dir)
{
    const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return;
    (void)::fsync(fd);
    ::close(fd);
}

bool writeAll(int fd, std::string_view data)
{
    std::size_t written = 0;
    while (written < data.size()) {
        const ssize_t n = ::write(fd, data.data() + written, data.size() - written);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (n == 0) {
            errno = EIO;
            return false;
        }
        written += static_cast<std::size_t>(n);
    }
    return true;
}

void writeAtomicFile(const std::filesystem::path& path, const std::string& content)
{
    const std::filesystem::path tmp = path.string() + ".tmp";
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
        throw MailboxError(std::format("{}: {}", tmp.string(), std::strerror(errno)));
    const bool ok = writeAll(fd, content) && ::fchmod(fd, 0600) == 0 && ::fsync(fd) == 0;
    const int savedErr = errno;
    const int closed = ::close(fd);
    if (!ok || closed != 0) {
        const int err = !ok ? savedErr : errno;
        ::unlink(tmp.c_str());
        throw MailboxError(std::format("{}: {}", tmp.string(), std::strerror(err)));
    }
    if (::rename(tmp.c_str(), path.c_str()) != 0) {
        const int err = errno;
        ::unlink(tmp.c_str());
        throw MailboxError(std::format("{}: {}", path.string(), std::strerror(err)));
    }
    fsyncDir(path.parent_path());
}

/// RAII advisory flock (LOCK_EX or LOCK_SH) retrying on EINTR.
class FileLock
{
public:
    FileLock(const std::filesystem::path& lockPath, bool shared)
    {
        ensurePrivateDir(lockPath.parent_path());
        m_fd = ::open(lockPath.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (m_fd < 0)
            throw MailboxError(std::format("{}: {}", lockPath.string(), std::strerror(errno)));
        (void)::fchmod(m_fd, 0600);
        const int op = shared ? LOCK_SH : LOCK_EX;
        while (::flock(m_fd, op) != 0) {
            if (errno != EINTR) {
                const int err = errno;
                ::close(m_fd);
                m_fd = -1;
                throw MailboxError(std::format("{}: {}", lockPath.string(), std::strerror(err)));
            }
        }
    }
    ~FileLock()
    {
        if (m_fd >= 0) {
            (void)::flock(m_fd, LOCK_UN);
            ::close(m_fd);
        }
    }
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

private:
    int m_fd = -1;
};

std::string cleanToken(std::string_view value, std::size_t maxBytes)
{
    std::string out;
    out.reserve(std::min(value.size(), maxBytes));
    for (const char ch : value) {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20 || byte == 0x7f)
            continue;
        out += ch;
        if (out.size() >= maxBytes)
            break;
    }
    return out;
}

std::string validateKind(const std::string& raw)
{
    std::string kind = raw.empty() ? std::string("note") : raw;
    if (kind.size() > MaxMailKindBytes)
        throw MailboxError(std::format("kind is longer than {} bytes", MaxMailKindBytes));
    for (const char ch : kind) {
        const auto byte = static_cast<unsigned char>(ch);
        if (!(std::isalnum(byte) || ch == '-' || ch == '_' || ch == '.'))
            throw MailboxError(std::format("kind \"{}\" is not a clean token", kind));
    }
    return kind;
}

std::string sanitizeBody(const std::string& raw)
{
    if (raw.size() > MaxMailBodyBytes)
        throw MailboxError(std::format("body is longer than {} bytes", MaxMailBodyBytes));
    std::string cleaned;
    cleaned.reserve(raw.size());
    for (const char ch : raw) {
        const auto byte = static_cast<unsigned char>(ch);
        if (ch == '\n' || ch == '\t' || (byte >= 0x20 && byte != 0x7f))
            cleaned += ch;
    }
    const auto first = cleaned.find_first_not_of(" \t\n");
    if (first == std::string::npos)
        throw MailboxError("body is needed");
    const auto last = cleaned.find_last_not_of(" \t\n");
    return cleaned.substr(first, last - first + 1);
}

std::optional<MailMessage> parseMailLine(std::string_view line)
{
    if (line.empty())
        return std::nullopt;
    const Json obj = Json::parse(line, nullptr, false);
    if (obj.is_discarded() || !obj.is_object())
        return std::nullopt;
    const auto seqIt = obj.find("seq");
    if (seqIt == obj.end() || (!seqIt->is_number_unsigned() && !seqIt->is_number_integer()))
        return std::nullopt;
    std::uint64_t seq = 0;
    if (seqIt->is_number_unsigned()) {
        seq = seqIt->get<std::uint64_t>();
    } else {
        const auto signedSeq = seqIt->get<std::int64_t>();
        if (signedSeq <= 0)
            return std::nullopt;
        seq = static_cast<std::uint64_t>(signedSeq);
    }
    if (seq == 0)
        return std::nullopt;
    const auto strField = [&](const char* key) -> std::string {
        const auto it = obj.find(key);
        return it != obj.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    const auto intField = [&](const char* key) -> std::int64_t {
        const auto it = obj.find(key);
        return it != obj.end() && it->is_number_integer() ? it->get<std::int64_t>() : 0;
    };
    MailMessage msg;
    msg.seq = seq;
    msg.at = intField("at");
    msg.from = strField("from");
    msg.to = strField("to");
    msg.kind = strField("kind");
    if (msg.kind.empty())
        msg.kind = "note";
    msg.task = std::max<std::int64_t>(0, intField("task"));
    msg.body = strField("body");
    if (!validBot(msg.from) || !validBot(msg.to))
        return std::nullopt;
    return msg;
}

std::string serializeMailLine(const MailMessage& msg)
{
    return toJson(msg).dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::uint64_t readAckUnlocked(const std::filesystem::path& ackPath)
{
    const auto text = Bots::readFile(ackPath.string());
    if (!text)
        return 0;
    const Json parsed = Json::parse(*text, nullptr, false);
    if (!parsed.is_discarded() && parsed.is_object()) {
        const auto it = parsed.find("ack_seq");
        if (it != parsed.end()) {
            if (it->is_number_unsigned())
                return it->get<std::uint64_t>();
            if (it->is_number_integer() && it->get<std::int64_t>() > 0)
                return static_cast<std::uint64_t>(it->get<std::int64_t>());
        }
    }
    return 0;
}

std::optional<PeerInfo> parsePeerJson(const std::string& text)
{
    const Json obj = Json::parse(text, nullptr, false);
    if (obj.is_discarded() || !obj.is_object())
        return std::nullopt;
    const auto strField = [&](const char* key) -> std::string {
        const auto it = obj.find(key);
        return it != obj.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    const auto intField = [&](const char* key) -> std::int64_t {
        const auto it = obj.find(key);
        return it != obj.end() && it->is_number_integer() ? it->get<std::int64_t>() : 0;
    };
    std::uint64_t pidStart = 0;
    if (const auto it = obj.find("pid_start"); it != obj.end()) {
        if (it->is_number_unsigned())
            pidStart = it->get<std::uint64_t>();
        else if (it->is_number_integer() && it->get<std::int64_t>() > 0)
            pidStart = static_cast<std::uint64_t>(it->get<std::int64_t>());
    }
    PeerInfo peer;
    peer.bot = strField("bot");
    if (!validBot(peer.bot))
        return std::nullopt;
    peer.pid = intField("pid");
    peer.pidStart = pidStart;
    peer.cwd = cleanToken(strField("cwd"), MaxPeerCwdBytes);
    peer.task = std::max<std::int64_t>(0, intField("task"));
    peer.updatedAt = intField("updated_at");
    return peer;
}

bool defaultPeerProbe(std::int64_t pid, std::uint64_t pidStart)
{
    if (pid <= 0 || pid > static_cast<std::int64_t>(std::numeric_limits<pid_t>::max()))
        return false;
#ifdef __linux__
    const auto currentStart = processStartTime(pid);
    if (!currentStart)
        return false;
    if (pidStart > 0 && *currentStart != pidStart)
        return false;
    return true;
#else
    (void)pidStart;
    return ::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
#endif
}

} // namespace

std::string defaultIpcDir()
{
    if (const char* named = std::getenv("NOCTI_IPC_DIR"); named && *named) {
        if (named[0] != '/')
            throw MailboxError("NOCTI_IPC_DIR must be an absolute path");
        return named;
    }
    if (const char* state = std::getenv("XDG_STATE_HOME"); state && *state)
        return std::string(state) + "/phosphor-bots/ipc";
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::string(home) + "/.local/state/phosphor-bots/ipc";
    throw MailboxError("HOME is not set: name the IPC directory with --ipc-dir or NOCTI_IPC_DIR");
}

MailMessage sendMail(const std::string& dir, const std::string& from, const std::string& to, const std::string& body,
                     const std::string& kind, std::int64_t task, std::int64_t now)
{
    if (!validBot(from))
        throw MailboxError(std::format("from \"{}\" is not a valid bot id", from));
    if (!validBot(to))
        throw MailboxError(std::format("to \"{}\" is not a valid bot id", to));
    if (task < 0)
        throw MailboxError("task must be non-negative");
    const std::string cleanKind = validateKind(kind);
    const std::string cleanBody = sanitizeBody(body);

    const std::filesystem::path base(dir);
    ensurePrivateDir(base);
    const FileLock lock(base / (to + ".lock"), false);

    const std::filesystem::path boxPath = base / (to + ".jsonl");
    std::uint64_t maxSeq = 0;
    std::size_t totalLines = 0;
    std::vector<std::string> validLines;
    bool needsLeadingNewline = false;
    bool existed = false;

    std::error_code existsEc;
    const bool boxExists = std::filesystem::exists(boxPath, existsEc);
    if (existsEc)
        throw MailboxError(std::format("{}: {}", boxPath.string(), existsEc.message()));
    if (boxExists) {
        existed = true;
        std::string readErr;
        const auto raw = Bots::readFile(boxPath.string(), &readErr);
        if (!raw && !readErr.empty())
            throw MailboxError(std::format("{}: {}", boxPath.string(), readErr));
        if (raw) {
            needsLeadingNewline = !raw->empty() && raw->back() != '\n';
            std::istringstream stream(*raw);
            for (std::string line; std::getline(stream, line);) {
                ++totalLines;
                if (const auto parsed = parseMailLine(line)) {
                    maxSeq = std::max(maxSeq, parsed->seq);
                    validLines.push_back(serializeMailLine(*parsed));
                }
            }
        }
    }

    if (maxSeq == std::numeric_limits<std::uint64_t>::max())
        throw MailboxError("mailbox sequence number overflow");

    MailMessage msg;
    msg.seq = maxSeq + 1;
    msg.at = now ? now : Bots::unixNow();
    msg.from = from;
    msg.to = to;
    msg.kind = cleanKind;
    msg.task = task;
    msg.body = cleanBody;

    const std::string encoded = serializeMailLine(msg);
    if (totalLines >= MaxMailboxMessages) {
        std::string compacted;
        const std::size_t keep = std::min(validLines.size(), MaxMailboxMessages - 1);
        const std::size_t start = validLines.size() - keep;
        for (std::size_t i = start; i < validLines.size(); ++i) {
            compacted += validLines[i];
            compacted += '\n';
        }
        compacted += encoded;
        compacted += '\n';
        writeAtomicFile(boxPath, compacted);
    } else {
        const int fd = ::open(boxPath.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd < 0)
            throw MailboxError(std::format("{}: {}", boxPath.string(), std::strerror(errno)));
        std::string payload;
        if (needsLeadingNewline)
            payload += '\n';
        payload += encoded;
        payload += '\n';
        const bool ok = ::fchmod(fd, 0600) == 0 && writeAll(fd, payload) && ::fsync(fd) == 0;
        const int savedErr = errno;
        const int closed = ::close(fd);
        if (!ok || closed != 0)
            throw MailboxError(std::format("{}: {}", boxPath.string(), std::strerror(!ok ? savedErr : errno)));
        if (!existed)
            fsyncDir(base);
    }
    return msg;
}

ReadMailResult readMail(const std::string& dir, const std::string& bot, const ReadMailOptions& options)
{
    if (!validBot(bot))
        throw MailboxError(std::format("bot \"{}\" is not a valid bot id", bot));
    const std::size_t limit =
        std::clamp(options.limit == 0 ? DefaultMailLimit : options.limit, std::size_t(1), MaxMailboxMessages);
    const std::filesystem::path base(dir);
    std::error_code ec;
    if (dir.empty())
        return {};
    const bool dirExists = std::filesystem::exists(base, ec);
    if (ec)
        throw MailboxError(std::format("{}: {}", base.string(), ec.message()));
    if (!dirExists)
        return {};

    const std::filesystem::path boxPath = base / (bot + ".jsonl");
    const std::filesystem::path ackPath = base / (bot + ".ack");
    const bool boxExists = std::filesystem::exists(boxPath, ec);
    if (ec)
        throw MailboxError(std::format("{}: {}", boxPath.string(), ec.message()));
    const bool ackExists = std::filesystem::exists(ackPath, ec);
    if (ec)
        throw MailboxError(std::format("{}: {}", ackPath.string(), ec.message()));
    if (!boxExists && !ackExists)
        return {};

    const FileLock lock(base / (bot + ".lock"), true);
    ReadMailResult result;
    result.ackSeq = readAckUnlocked(ackPath);
    const std::uint64_t minSeq = options.unreadOnly ? std::max(options.afterSeq, result.ackSeq) : options.afterSeq;

    std::string readErr;
    const auto raw = Bots::readFile(boxPath.string(), &readErr);
    if (!raw && !readErr.empty())
        throw MailboxError(std::format("{}: {}", boxPath.string(), readErr));
    if (raw) {
        std::istringstream stream(*raw);
        for (std::string line; std::getline(stream, line);) {
            const auto parsed = parseMailLine(line);
            if (!parsed)
                continue;
            result.lastSeq = std::max(result.lastSeq, parsed->seq);
            if (parsed->seq > minSeq && result.messages.size() < limit)
                result.messages.push_back(*parsed);
        }
    }
    return result;
}

std::uint64_t ackMail(const std::string& dir, const std::string& bot, std::uint64_t seq)
{
    if (!validBot(bot))
        throw MailboxError(std::format("bot \"{}\" is not a valid bot id", bot));
    const std::filesystem::path base(dir);
    ensurePrivateDir(base);
    const FileLock lock(base / (bot + ".lock"), false);

    const std::filesystem::path ackPath = base / (bot + ".ack");
    const std::uint64_t current = readAckUnlocked(ackPath);
    const std::uint64_t next = std::max(current, seq);
    std::error_code ec;
    if (next > current || !std::filesystem::exists(ackPath, ec))
        writeAtomicFile(ackPath, Json{{"ack_seq", next}}.dump() + "\n");
    return next;
}

std::optional<std::uint64_t> parseProcStatStartTime(std::string_view statLine)
{
    const auto rparen = statLine.rfind(')');
    if (rparen == std::string_view::npos)
        return std::nullopt;
    std::string_view rest = statLine.substr(rparen + 1);
    // Field 3 (state) is the first token after ')'. Field 22 (starttime) is the 20th token after ')'.
    constexpr int TargetFieldAfterComm = 20;
    int field = 0;
    std::size_t pos = 0;
    while (pos < rest.size()) {
        while (pos < rest.size() && (rest[pos] == ' ' || rest[pos] == '\t' || rest[pos] == '\n' || rest[pos] == '\r'))
            ++pos;
        if (pos >= rest.size())
            break;
        std::size_t end = pos;
        while (end < rest.size() && rest[end] != ' ' && rest[end] != '\t' && rest[end] != '\n' && rest[end] != '\r')
            ++end;
        ++field;
        if (field == TargetFieldAfterComm) {
            const std::string_view token = rest.substr(pos, end - pos);
            std::uint64_t startTime = 0;
            const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), startTime);
            if (ec != std::errc() || ptr != token.data() + token.size())
                return std::nullopt;
            return startTime;
        }
        pos = end;
    }
    return std::nullopt;
}

std::optional<std::uint64_t> processStartTime(std::int64_t pid)
{
    if (pid <= 0 || pid > static_cast<std::int64_t>(std::numeric_limits<pid_t>::max()))
        return std::nullopt;
#ifdef __linux__
    const auto stat = Bots::readFile(std::format("/proc/{}/stat", pid));
    if (!stat)
        return std::nullopt;
    return parseProcStatStartTime(*stat);
#else
    return std::nullopt;
#endif
}

PeerInfo registerPeer(const std::string& dir, const PeerInfo& input)
{
    if (!validBot(input.bot))
        throw MailboxError(std::format("bot \"{}\" is not a valid bot id", input.bot));
    if (input.pid < 0 || input.pid > static_cast<std::int64_t>(std::numeric_limits<pid_t>::max()))
        throw MailboxError("pid is out of range");
    if (input.task < 0)
        throw MailboxError("task must be non-negative");

    PeerInfo peer = input;
    peer.cwd = cleanToken(peer.cwd, MaxPeerCwdBytes);
    if (peer.updatedAt == 0)
        peer.updatedAt = Bots::unixNow();
    if (peer.pid > 0 && peer.pidStart == 0)
        peer.pidStart = processStartTime(peer.pid).value_or(0);

    const std::filesystem::path base(dir);
    const std::filesystem::path peersDir = base / "peers";
    ensurePrivateDir(base);
    ensurePrivateDir(peersDir);
    const FileLock lock(base / "peers.lock", false);
    writeAtomicFile(peersDir / (peer.bot + ".json"), toJson(peer).dump() + "\n");
    return peer;
}

bool unregisterPeer(const std::string& dir, const std::string& bot, std::int64_t expectedPid)
{
    if (!validBot(bot))
        throw MailboxError(std::format("bot \"{}\" is not a valid bot id", bot));
    const std::filesystem::path base(dir);
    const std::filesystem::path peersDir = base / "peers";
    std::error_code ec;
    if (dir.empty() || !std::filesystem::exists(peersDir, ec) || ec)
        return false;

    const FileLock lock(base / "peers.lock", false);
    const std::filesystem::path peerPath = peersDir / (bot + ".json");
    if (!std::filesystem::exists(peerPath, ec) || ec)
        return false;
    if (expectedPid > 0) {
        if (const auto raw = Bots::readFile(peerPath.string())) {
            if (const auto parsed = parsePeerJson(*raw); parsed && parsed->pid != expectedPid)
                return false;
        }
    }
    if (::unlink(peerPath.c_str()) != 0)
        return false;
    fsyncDir(peersDir);
    return true;
}

std::vector<PeerInfo> livePeers(const std::string& dir, std::int64_t now, PeerProbe probe, bool pruneDead)
{
    const std::filesystem::path base(dir);
    const std::filesystem::path peersDir = base / "peers";
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(peersDir, ec) || ec)
        return {};
    if (now == 0)
        now = Bots::unixNow();
    if (!probe)
        probe = defaultPeerProbe;

    const FileLock lock(base / "peers.lock", !pruneDead);
    std::vector<PeerInfo> live;
    bool prunedAny = false;
    for (std::filesystem::directory_iterator it(peersDir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fileEc;
        if (it->is_symlink(fileEc) || fileEc)
            continue;
        if (!it->is_regular_file(fileEc) || fileEc)
            continue;
        const std::filesystem::path entryPath = it->path();
        if (entryPath.extension() != ".json")
            continue;
        const std::string stem = entryPath.stem().string();
        if (!validBot(stem))
            continue;
        const auto raw = Bots::readFile(entryPath.string());
        if (!raw)
            continue;
        const auto parsed = parsePeerJson(*raw);
        if (!parsed || parsed->bot != stem)
            continue;
        bool alive = false;
        if (parsed->pid > 0) {
            alive = probe(parsed->pid, parsed->pidStart);
        } else {
            alive = parsed->updatedAt > 0 && now >= parsed->updatedAt && (now - parsed->updatedAt) <= PeerStaleSeconds;
        }
        if (alive) {
            live.push_back(*parsed);
        } else if (pruneDead) {
            if (::unlink(entryPath.c_str()) == 0)
                prunedAny = true;
        }
    }
    if (prunedAny)
        fsyncDir(peersDir);
    std::sort(live.begin(), live.end(), [](const PeerInfo& a, const PeerInfo& b) {
        return a.bot < b.bot;
    });
    return live;
}

Json toJson(const MailMessage& message)
{
    return {{"seq", message.seq},   {"at", message.at},     {"from", message.from}, {"to", message.to},
            {"kind", message.kind}, {"task", message.task}, {"body", message.body}};
}

Json toJson(const PeerInfo& peer)
{
    return {{"bot", peer.bot}, {"pid", peer.pid},   {"pid_start", peer.pidStart},
            {"cwd", peer.cwd}, {"task", peer.task}, {"updated_at", peer.updatedAt}};
}

} // namespace Nocti
