// The line to the player's launcher on this PC: we ask, it answers. The only
// way an item is ever made, also used for ratings, duels, stats and Looking to
// Play.

#include "stdafx.h"
#include "mint_bridge.h"
#include "config.h"
#include "gc_shared.h"
#include "keyvalue.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketHandle = SOCKET;
static constexpr SocketHandle InvalidSocketHandle = INVALID_SOCKET;
#define CloseSocket closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using SocketHandle = int;
static constexpr SocketHandle InvalidSocketHandle = -1;
#define CloseSocket close
#endif

namespace
{

constexpr const char *MintBridgeConfigPath = "csgo_gc/mint_bridge.txt";
// M34: undelivered notices, one per line: action<TAB>body with its newlines
// written as '|' (the bodies are key=value lines and never contain '|').
constexpr const char *MintOutboxPath = "csgo_gc/mint_outbox.txt";
// 7 Oct 2026: where the outbox is set aside while its notices are being sent
// again (see DrainOutbox). It is only removed once every one of them has been
// tried, so a crash half way through loses none of them.
constexpr const char *MintOutboxSendingPath = "csgo_gc/mint_outbox_sending.txt";

// The launcher terminates every message with this on a line of its own, so a
// short read is distinguishable from a complete answer without a length prefix.
constexpr const char *MessageTerminator = "END";

// Splits text into lines.
std::vector<std::string> SplitLines(const std::string &text)
{
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size())
    {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        std::string line = text.substr(start, end - start);
        while (!line.empty() && (line.back() == '\r'))
        {
            line.pop_back();
        }
        lines.push_back(std::move(line));
        if (end == text.size())
        {
            break;
        }
        start = end + 1;
    }
    return lines;
}

} // namespace

MintBridge &MintBridge::Instance()
{
    static MintBridge instance;
    return instance;
}

MintBridge::~MintBridge()
{
    Shutdown();
}

std::string MintBridge::Response::Value(const char *key) const
{
    const std::string prefix = std::string(key) + "=";
    for (const std::string &line : lines)
    {
        if (line.rfind(prefix, 0) == 0)
        {
            return line.substr(prefix.size());
        }
    }
    return {};
}

// Every "GCITEM\t" line, in order. The launcher answers the GAME in GC terms;
// the launcher-form "ITEM" line the host also returns is consumed by the
// launcher itself and never reaches here.
std::vector<std::string> MintBridge::Response::GcItemLines() const
{
    std::vector<std::string> items;
    for (const std::string &line : lines)
    {
        if (line.rfind("GCITEM\t", 0) == 0)
        {
            items.push_back(line);
        }
    }
    return items;
}

MintBridge::Response MintBridge::ParseResponse(const std::vector<uint8_t> &buffer)
{
    Response response;
    response.lines = SplitLines(std::string(buffer.begin(), buffer.end()));
    response.ok = response.Value("ok") == "1";
    response.error = response.Value("error");
    response.outcomeUnknown = response.Value("unknown") == "1";  // M40
    if (!response.ok && response.error.empty())
    {
        response.error = "the launcher did not say why";
    }
    return response;
}

bool MintBridge::ReadConfigFile()
{
    // Plain key=value rather than KeyValue: the launcher writes this file with
    // its own line writer, and it must be readable before anything else in the
    // GC is initialised.
    FILE *file = fopen(MintBridgeConfigPath, "rb");
    if (!file)
    {
        return false;
    }

    std::string contents;
    char chunk[512];
    size_t got = 0;
    while ((got = fread(chunk, 1, sizeof(chunk), file)) > 0)
    {
        contents.append(chunk, got);
    }
    fclose(file);

    uint16_t port = 0;
    std::string secret;
    for (const std::string &line : SplitLines(contents))
    {
        if (line.rfind("port=", 0) == 0)
        {
            port = static_cast<uint16_t>(strtoul(line.c_str() + 5, nullptr, 10));
        }
        else if (line.rfind("secret=", 0) == 0)
        {
            secret = line.substr(7);
        }
    }

    if (!port || secret.empty())
    {
        return false;
    }

    m_port = port;
    m_secret = std::move(secret);
    m_configured = true;
    return true;
}

// Reads csgo_gc/mint_bridge.txt. Called once per ClientGC; safe to call again (a
// relaunched launcher rewrites the file with a new port/secret, and every
// request re-reads it if the last one failed to connect).
void MintBridge::Configure()
{
    std::lock_guard<std::mutex> lock{ m_mutex };
    if (!ReadConfigFile())
    {
        Platform::Print("MintBridge: %s is missing or incomplete - this game was not started by a "
                        "launcher that hosts the mint bridge. Unboxing, contracts, store purchases "
                        "and gifts will FAIL VISIBLY until it is.\n",
            MintBridgeConfigPath);
        return;
    }

    Platform::Print("MintBridge: launcher listening on 127.0.0.1:%u\n",
        static_cast<unsigned>(m_port));
}

bool MintBridge::Available()
{
    std::lock_guard<std::mutex> lock{ m_mutex };
    if (!m_configured)
    {
        // A launcher that started after the game (or restarted) rewrites the
        // file; re-read rather than making the player restart the game.
        ReadConfigFile();
    }
    return m_configured;
}

// Queues one request. `requestId` comes back verbatim as the GCEvent's id.
// Returns false only when the bridge is unavailable, in which case the caller
// must fail the action immediately (nothing is queued).
bool MintBridge::Send(SharedGC *gc, uint64_t requestId, const char *action, const std::string &body)
{
    if (!gc || !Available())
    {
        return false;
    }

    std::lock_guard<std::mutex> lock{ m_mutex };

    if (!m_threadStarted)
    {
        m_threadStarted = true;
        m_stopping = false;
        m_thread = std::thread{ &MintBridge::ThreadMain, this };
    }

    const size_t depth = m_queue.size();
    Request &request = m_queue.emplace_back();
    request.gc = gc;
    request.requestId = requestId;
    request.action = action;
    request.body = body;
    request.queuedAt = std::chrono::steady_clock::now();
    request.queueDepthAtEnqueue = depth;

    m_cv.notify_one();
    return true;
}

// A NOTICE, not a question (M21, 2026-09-06): the same wire, the same retry-if-
// sent rule, but no GCEvent comes back and nothing in this process waits.
bool MintBridge::Notify(const char *action, const std::string &body)
{
    if (!Available())
    {
        // M34: kept for later rather than dropped. A ping is not worth
        // keeping -- it carries nothing.
        // 10 Nov 2026: nor a voucher_refresh -- it is only worth anything now,
        // while a server is waiting on it
        if (strcmp(action, "ping") != 0 && strcmp(action, "voucher_refresh") != 0)
        {
            AppendOutbox(action, body);
        }
        return false;
    }

    std::lock_guard<std::mutex> lock{ m_mutex };

    if (!m_threadStarted)
    {
        m_threadStarted = true;
        m_stopping = false;
        m_thread = std::thread{ &MintBridge::ThreadMain, this };
    }

    // gc == nullptr is what marks a notice: ThreadMain delivers nothing for
    // it. The request id is only a log handle.
    const size_t depth = m_queue.size();
    Request &request = m_queue.emplace_back();
    request.gc = nullptr;
    request.requestId = 0;
    request.action = action;
    request.body = body;
    request.queuedAt = std::chrono::steady_clock::now();
    request.queueDepthAtEnqueue = depth;

    m_cv.notify_one();
    return true;
}

// Stops the line to the launcher. A question that is still waiting is cut short,
// so the game can close.
void MintBridge::Shutdown()
{
    {
        std::lock_guard<std::mutex> lock{ m_mutex };
        if (!m_threadStarted)
        {
            return;
        }
        m_stopping = true;
        // 7 Oct 2026: a request that is waiting on the launcher's answer is
        // cut short here, so stopping does not wait out its whole time limit
        // (up to 20 seconds, twice). Its notice, if it was one, is kept in
        // the outbox by the thread on its way out.
        if (m_activeSocketValid)
        {
            shutdown(static_cast<SocketHandle>(m_activeSocket), 2); // 2 = both directions
        }
        m_cv.notify_all();
    }

    if (m_thread.joinable())
    {
        m_thread.join();
    }

    std::lock_guard<std::mutex> lock{ m_mutex };
    m_threadStarted = false;
}

void MintBridge::ForgetGC(SharedGC *gc)
{
    std::lock_guard<std::mutex> lock{ m_mutex };
    m_queue.erase(std::remove_if(m_queue.begin(), m_queue.end(),
                      [gc](const Request &request) { return request.gc == gc; }),
        m_queue.end());
    if (m_inFlightGc == gc)
    {
        m_inFlightGc = nullptr;
    }
}

// The thread that asks the launcher and waits for its answers, one question at a
// time.
void MintBridge::ThreadMain()
{
    GC_THREAD_NAME("gc.mintbridge"); // profiling build only
    for (;;)
    {
        Request request;

        {
            std::unique_lock<std::mutex> lock{ m_mutex };
            m_cv.wait(lock, [this] { return m_stopping || !m_queue.empty(); });

            // 7 Oct 2026: when told to stop, nothing more is sent. It used to
            // work through everything still waiting first, one network round
            // trip each, while the game was trying to close. Notices still
            // waiting go into the outbox for the next launcher instead;
            // requests that wanted an answer are dropped (never sent, so
            // nothing was used).
            if (m_stopping)
            {
                std::vector<Request> left;
                left.swap(m_queue);
                lock.unlock();
                for (const Request &waiting : left)
                {
                    if (waiting.gc == nullptr && waiting.action != "ping" && waiting.action != "voucher_refresh")
                    {
                        AppendOutbox(waiting.action, waiting.body);
                    }
                }
                return;
            }

            if (m_queue.empty())
            {
                continue;
            }

            request = std::move(m_queue.front());
            m_queue.erase(m_queue.begin());
            m_inFlightGc = request.gc;
        }

        // ---- the lost answer ----------------------------------------------
        //
        // This used to be one Exchange and a comment claiming that on failure
        // "nothing was consumed: the host either never saw the request or
        // answered no". That was true for the second case and a lie for the
        // first whenever the request HAD reached the host and only the answer
        // was late: the host had consumed the case and minted the item, the
        // launcher had adopted it, and the player was told "nothing was
        // consumed - try again". Trying again sent a fresh uid, the host said
        // the case no longer existed, and the player was left holding an item
        // in the launcher they had been told they never got.
        //
        // The uid in `body` is the idempotency key, and the host answers a
        // repeated uid with the ORIGINAL result and consumes nothing new. So a
        // request that was sent but not answered is simply sent again, as-is.
        // Whichever attempt the host actually processed, the player gets
        // exactly one item and loses exactly one case.
        //
        // Only a request that was fully SENT is retried. One that never left
        // this process -- no launcher, connection refused -- was never seen by
        // anyone, and reporting it as "nothing consumed" is true.
        // M40: two attempts, not three. Each one now waits up to
        // mint_timeout_ms (20 s by default, was 5 s), and a launcher with the
        // mint journal makes the second attempt wait for the first rather than
        // race it, so a third only added a third wait for a launcher that is
        // not answering at all.
        constexpr int MaxAttempts = 2;
        std::string response;
        std::string error;
        bool sent = false;
        bool ok = false;
        // Phase 0 (M24): where this request's time went.
        const auto dequeuedAt = std::chrono::steady_clock::now();
        const auto msBetween = [](std::chrono::steady_clock::time_point a, std::chrono::steady_clock::time_point b) {
            return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count());
        };
        const long long queuedMs = msBetween(request.queuedAt, dequeuedAt);
        int attemptsUsed = 0;
        for (int attempt = 1; attempt <= MaxAttempts; attempt++)
        {
            attemptsUsed = attempt;
            ok = Exchange(request, response, error, sent);
            if (ok || !sent)
            {
                break;
            }
            Platform::Print("MintBridge: %s request %llu sent but not answered (%s), retrying "
                            "with the same uid (%d/%d)\n",
                request.action.c_str(), static_cast<unsigned long long>(request.requestId),
                error.c_str(), attempt, MaxAttempts);
        }
        if (request.gc != nullptr)
        {
            // One line per mint, whatever happened: queue wait, attempts,
            // exchange time, and whether the host answered with a REPLAY of
            // an earlier attempt's result (replay=1) -- each replay in the
            // log is one answer that was lost on the way back.
            const long long exchangeMs = msBetween(dequeuedAt, std::chrono::steady_clock::now());
            const bool replay = response.find("replay=1\n") != std::string::npos;
            Platform::Print("MintBridge timing: %s request %llu queued %lldms behind %u, %d attempt(s), "
                            "exchange %lldms, %s%s\n",
                request.action.c_str(), static_cast<unsigned long long>(request.requestId), queuedMs,
                static_cast<unsigned>(request.queueDepthAtEnqueue), attemptsUsed, exchangeMs,
                ok ? "ok" : (sent ? "unanswered" : "not sent"), replay ? ", REPLAY" : "");
        }

        if (request.gc == nullptr)
        {
            // A notice (Notify): nobody is waiting. Say how it went and move on.
            if (!ok)
            {
                Platform::Print("MintBridge: %s notice not delivered (%s)%s\n", request.action.c_str(),
                    error.c_str(),
                    sent ? " - it reached the launcher, so it may still have been applied" : "");
                // M34: into the outbox, ping excepted. Re-sending one that
                // did reach the launcher is harmless (see the header).
                if (request.action != "ping" && request.action != "voucher_refresh")
                {
                    AppendOutbox(request.action, request.body);
                }
            }
            else
            {
                DrainOutbox();  // the launcher is answering: anything kept back goes now
            }
            continue;
        }
        if (ok)
        {
            DrainOutbox();
        }

        if (!ok)
        {
            if (sent)
            {
                // Every attempt reached the launcher and none came back. The
                // outcome is UNKNOWN from here, and the message must say so
                // rather than promise the player something this process cannot
                // know.
                response = "ok=0\nunknown=1\nerror=" + error + "\n";
            }
            else
            {
                response = "ok=0\nerror=" + error + "\n";
            }
        }

        {
            // Delivered under the lock, so ForgetGC cannot slip in between
            // the check and the post.
            std::lock_guard<std::mutex> lock{ m_mutex };
            if (m_inFlightGc != request.gc)
            {
                Platform::Print("MintBridge: %s request %llu answered after its GC closed; not delivered\n",
                    request.action.c_str(), static_cast<unsigned long long>(request.requestId));
                continue;
            }
            m_inFlightGc = nullptr;
            Deliver(request, response);
        }
    }
}

// M34: the outbox file. Both run on the IO thread except AppendOutbox from
// Notify when the bridge is unavailable; the file is guarded by m_mutex.
void MintBridge::AppendOutbox(const std::string &action, const std::string &body)
{
    std::lock_guard<std::mutex> lock{ m_mutex };
    std::string line = action;
    line += '\t';
    for (const char c : body)
    {
        line += c == '\n' ? '|' : c;
    }
    line += '\n';
    if (FILE *file = fopen(MintOutboxPath, "ab"))
    {
        fwrite(line.data(), 1, line.size(), file);
        fclose(file);
        Platform::Print("MintBridge: %s notice kept in %s for the next launcher\n", action.c_str(), MintOutboxPath);
    }
}

void MintBridge::DrainOutbox()
{
    // Take the file's contents under the lock, deliver without it (Exchange
    // is a network round trip), then write back whatever still failed.
    std::vector<std::pair<std::string, std::string>> pending;
    {
        std::lock_guard<std::mutex> lock{ m_mutex };
        // 7 Oct 2026: the outbox used to be deleted right here, before any of
        // its notices had been sent again, so a crash in the next second or
        // two lost them all. It is now set aside under another name and that
        // file is removed only after every notice has been tried (the ones
        // that fail again go back into the outbox, as before). If a set-aside
        // file is still here from a run that stopped half way, it is sent
        // first; a notice the launcher gets twice does no harm (see the
        // header).
        std::string text = LoadFile(MintOutboxSendingPath);
        if (text.empty())
        {
            if (LoadFile(MintOutboxPath).empty())
            {
                return;
            }
            remove(MintOutboxSendingPath); // an empty leftover would block the rename on Windows
            if (rename(MintOutboxPath, MintOutboxSendingPath) != 0)
            {
                return; // could not set it aside: leave it where it is and try again later
            }
            text = LoadFile(MintOutboxSendingPath);
        }
        size_t start = 0;
        while (start < text.size())
        {
            size_t end = text.find('\n', start);
            if (end == std::string::npos)
            {
                end = text.size();
            }
            const std::string line = text.substr(start, end - start);
            start = end + 1;
            const size_t tab = line.find('\t');
            if (tab == std::string::npos || tab == 0)
            {
                continue;
            }
            std::string body = line.substr(tab + 1);
            for (char &c : body)
            {
                if (c == '|')
                {
                    c = '\n';
                }
            }
            pending.emplace_back(line.substr(0, tab), body);
        }
    }
    if (pending.empty())
    {
        std::lock_guard<std::mutex> lock{ m_mutex };
        remove(MintOutboxSendingPath);
        return;
    }
    Platform::Print("MintBridge: replaying %u kept notice(s)\n", static_cast<unsigned>(pending.size()));
    for (const auto &[action, body] : pending)
    {
        Request request;
        request.gc = nullptr;
        request.action = action;
        request.body = body;
        std::string response;
        std::string error;
        bool sent = false;
        if (!Exchange(request, response, error, sent))
        {
            Platform::Print("MintBridge: kept %s notice still not delivered (%s); keeping it\n", action.c_str(),
                error.c_str());
            AppendOutbox(action, body);
        }
    }

    // every notice has been delivered or put back in the outbox
    std::lock_guard<std::mutex> lock{ m_mutex };
    remove(MintOutboxSendingPath);
}

void MintBridge::Deliver(const Request &request, const std::string &payload)
{
    request.gc->PostToGC(GCEvent::MintResponse, request.requestId,
        payload.data(), static_cast<uint32_t>(payload.size()));
}

// One round trip to the launcher. `sentOut` is true once the whole request has
// been written -- the line between "the host never saw this" (safe to report as
// nothing consumed) and "the host may have acted on it and the answer was lost"
// (which must be RETRIED with the same uid, never reported as nothing consumed,
// because that is a lie half the time).
bool MintBridge::Exchange(const Request &request, std::string &responseOut, std::string &errorOut,
    bool &sentOut)
{
    responseOut.clear();
    errorOut.clear();
    sentOut = false;

    uint16_t port = 0;
    std::string secret;
    {
        std::lock_guard<std::mutex> lock{ m_mutex };
        // 7 Oct 2026: nothing new is started once the bridge is stopping
        if (m_stopping)
        {
            errorOut = "the game is closing";
            return false;
        }
        if (!m_configured && !ReadConfigFile())
        {
            errorOut = "the launcher is not running";
            return false;
        }
        port = m_port;
        secret = m_secret;
    }

#if defined(_WIN32)
    // The game already initialised Winsock long before we get here (it is a
    // networked game), but WSAStartup is refcounted and calling it again is
    // both correct and cheap.
    WSADATA wsaData{};
    static bool winsockReady = (WSAStartup(MAKEWORD(2, 2), &wsaData) == 0);
    if (!winsockReady)
    {
        errorOut = "winsock is unavailable";
        return false;
    }
#endif

    const int timeoutMs = GetConfig().MintTimeoutMs();

    SocketHandle handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (handle == InvalidSocketHandle)
    {
        errorOut = "no socket";
        return false;
    }

    // 7 Oct 2026: Shutdown needs to know which connection is open so it can
    // cut it short. It is noted here and un-noted, under the lock, just
    // before every close below, so Shutdown can never touch a closed one.
    {
        std::lock_guard<std::mutex> lock{ m_mutex };
        m_activeSocket = static_cast<uintptr_t>(handle);
        m_activeSocketValid = true;
    }
    const auto closeSocket = [this, handle]() {
        {
            std::lock_guard<std::mutex> lock{ m_mutex };
            m_activeSocketValid = false;
        }
        CloseSocket(handle);
    };

#if defined(_WIN32)
    DWORD timeoutValue = static_cast<DWORD>(timeoutMs);
    setsockopt(handle, SOL_SOCKET, SO_RCVTIMEO,
        reinterpret_cast<const char *>(&timeoutValue), sizeof(timeoutValue));
    setsockopt(handle, SOL_SOCKET, SO_SNDTIMEO,
        reinterpret_cast<const char *>(&timeoutValue), sizeof(timeoutValue));
#else
    timeval timeoutValue{};
    timeoutValue.tv_sec = timeoutMs / 1000;
    timeoutValue.tv_usec = (timeoutMs % 1000) * 1000;
    setsockopt(handle, SOL_SOCKET, SO_RCVTIMEO, &timeoutValue, sizeof(timeoutValue));
    setsockopt(handle, SOL_SOCKET, SO_SNDTIMEO, &timeoutValue, sizeof(timeoutValue));
#endif

    int noDelay = 1;
    setsockopt(handle, IPPROTO_TCP, TCP_NODELAY,
        reinterpret_cast<const char *>(&noDelay), sizeof(noDelay));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (connect(handle, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0)
    {
        closeSocket();
        {
            // The port is stale (launcher restarted, or shut down). Force a
            // re-read on the next attempt rather than failing forever.
            std::lock_guard<std::mutex> lock{ m_mutex };
            m_configured = false;
        }
        errorOut = "the launcher is not accepting mint requests";
        return false;
    }

    std::string message;
    message.reserve(request.body.size() + 128);
    message += "MINTREQ\t";
    message += std::to_string(request.requestId);
    message += '\t';
    message += request.action;
    message += '\n';
    message += "secret=";
    message += secret;
    message += '\n';
    message += request.body;
    if (!message.empty() && message.back() != '\n')
    {
        message += '\n';
    }
    message += MessageTerminator;
    message += '\n';

    size_t sent = 0;
    while (sent < message.size())
    {
        const int wrote = static_cast<int>(send(handle, message.data() + sent,
            static_cast<int>(message.size() - sent), 0));
        if (wrote <= 0)
        {
            closeSocket();
            errorOut = "the launcher closed the connection";
            return false;
        }
        sent += static_cast<size_t>(wrote);
    }
    // From here on the launcher has the whole request and may act on it.
    sentOut = true;

    std::string received;
    received.reserve(1024);
    char buffer[1024];
    bool complete = false;
    for (;;)
    {
        const int got = static_cast<int>(recv(handle, buffer, sizeof(buffer), 0));
        if (got <= 0)
        {
            break;
        }
        received.append(buffer, static_cast<size_t>(got));

        // Complete when the terminator arrives on a line of its own.
        const std::string terminator = std::string("\n") + MessageTerminator + "\n";
        if (received.size() >= terminator.size()
            && received.compare(received.size() - terminator.size(), terminator.size(), terminator) == 0)
        {
            received.resize(received.size() - terminator.size() + 1);
            complete = true;
            break;
        }

        if (received.size() > (1u << 20))
        {
            closeSocket();
            errorOut = "the launcher sent an implausibly large answer";
            return false;
        }
    }

    closeSocket();

    // `complete`, not `!received.empty()`. The old test returned a PARTIAL
    // answer as a success whenever the socket timed out between two chunks --
    // and a partial answer that happened to contain "ok=1" but not all of its
    // GCITEM lines is a success with the item missing from it.
    if (!complete)
    {
        errorOut = received.empty() ? "the launcher did not answer in time"
                                    : "the launcher's answer was cut off";
        return false;
    }

    responseOut = std::move(received);
    return true;
}

// ---------------------------------------------------------------------------

namespace
{

std::vector<std::string> SplitTabs(const std::string &line)
{
    std::vector<std::string> parts;
    size_t start = 0;
    for (;;)
    {
        const size_t tab = line.find('\t', start);
        if (tab == std::string::npos)
        {
            parts.push_back(line.substr(start));
            break;
        }
        parts.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
    return parts;
}

// Reads a list of numbers with commas between them.
template<typename T>
std::vector<T> SplitCsvNumbers(const std::string &text)
{
    std::vector<T> values;
    size_t start = 0;
    while (start < text.size())
    {
        size_t end = text.find(',', start);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        const std::string piece = text.substr(start, end - start);
        if (!piece.empty())
        {
            values.push_back(static_cast<T>(strtod(piece.c_str(), nullptr)));
        }
        start = end + 1;
    }
    return values;
}

} // namespace

// Turns one line from the host into an item.
bool HostMintedItem::Parse(const std::string &line, HostMintedItem &out)
{
    const std::vector<std::string> parts = SplitTabs(line);
    if (parts.size() < 18 || parts[0] != "GCITEM")
    {
        return false;
    }

    out = HostMintedItem{};
    out.defIndex = static_cast<uint32_t>(strtoul(parts[1].c_str(), nullptr, 10));
    out.paintKit = static_cast<uint32_t>(strtoul(parts[2].c_str(), nullptr, 10));
    out.paintSeed = static_cast<uint32_t>(strtoul(parts[3].c_str(), nullptr, 10));
    out.wear = static_cast<float>(strtod(parts[4].c_str(), nullptr));
    out.rarity = static_cast<uint32_t>(strtoul(parts[5].c_str(), nullptr, 10));
    out.quality = static_cast<uint32_t>(strtoul(parts[6].c_str(), nullptr, 10));
    out.origin = static_cast<uint32_t>(strtoul(parts[7].c_str(), nullptr, 10));
    out.statTrakCount = static_cast<int32_t>(strtol(parts[8].c_str(), nullptr, 10));
    out.tournamentEventId = static_cast<uint32_t>(strtoul(parts[9].c_str(), nullptr, 10));
    out.souvenir = strtol(parts[10].c_str(), nullptr, 10) != 0;
    out.stickerKits = SplitCsvNumbers<uint32_t>(parts[11]);
    out.stickerWears = SplitCsvNumbers<float>(parts[12]);
    out.musicDefIndex = static_cast<uint32_t>(strtoul(parts[13].c_str(), nullptr, 10));
    out.sprayTintId = static_cast<uint32_t>(strtoul(parts[14].c_str(), nullptr, 10));
    out.unacknowledgedType = static_cast<uint32_t>(strtoul(parts[15].c_str(), nullptr, 10));
    out.clientUid = parts[16];
    out.dbItemId = strtoull(parts[17].c_str(), nullptr, 10);

    // The host is trusted, but a mangled line is still a mangled line and an
    // item built out of one would be a forged item with a legitimate pedigree.
    if (!out.defIndex || out.rarity > 99 || out.paintSeed > 1000)
    {
        return false;
    }
    if (out.stickerKits.size() > 6)
    {
        out.stickerKits.resize(6);
    }
    out.stickerWears.resize(out.stickerKits.size(), 0.0f);

    return true;
}
