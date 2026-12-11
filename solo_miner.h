#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <thread>
#include <atomic>
#include <mutex>
#include <deque>
#include <chrono>
#include <sstream>
#include <filesystem>
#include "stratum.h"
#include "bitcoin_address.h"
#include "payout_verify.h"
#include "solo_work.h"

class SoloMiner {
    friend struct SoloMinerTestAccess;
public:
    enum class Phase { Stopped, Connecting, Authorizing, Authorized, Mining, Error };
    struct Find {
        enum class Outcome { Pending, Accepted, Rejected, Detected, SendUnknown };
        uint32_t id;
        bool blockCandidate;
        std::string hash;
        Outcome outcome = Outcome::Pending;
        std::string detail;
    };
    struct Snapshot {
        std::string status = "Solo stopped";
        Phase phase = Phase::Stopped;
        uint64_t pending = 0;
        uint64_t hashes = 0, accepted = 0, rejected = 0, submitted = 0, jobs = 0;
        uint64_t blockCandidates = 0, blockCandidateResponses = 0, blockCandidateAccepted = 0;
        uint64_t cpuHashes = 0, gpuHashes = 0;
        uint64_t bytesSent = 0, bytesReceived = 0, messagesDropped = 0;
        bool candidateJournalFailed = false;
        std::chrono::steady_clock::time_point lastReceive{};
        std::vector<uint64_t> workerHashes;
        uint32_t nonce = 0;
        bool hasBest = false;
        stratum::Hash best{}, target{};
        std::deque<std::string> messages;
        std::deque<Find> finds;
        std::array<nonce_model::Trial, 2> trials{};
    };

private:
    using Clock = std::chrono::steady_clock;
    std::thread thread;
    std::atomic<bool> cancel{false}, active{false};
    mutable std::mutex mutex;
    std::mutex candidateJournalMutex;
    Snapshot state;

    void recordCandidate(const SoloWork::Candidate& candidate, const std::string& address,
                         const std::filesystem::path& journal) {
        std::string hash = stratum::hexText(candidate.hash.data(), candidate.hash.size());
        {
            std::lock_guard<std::mutex> lock(mutex);
            ++state.blockCandidates;
            if (state.finds.size() == 200) state.finds.pop_front();
            state.finds.push_back({0, true, hash, Find::Outcome::Detected, ""});
        }
        log("POSSIBLE BLOCK FOUND; submission and pool acceptance are not yet confirmed. Hash: " + hash);
        if (journal.empty()) {
            log("Candidate block hash: " + hash);
            log("Candidate reward association: " + hash + " " + address);
            return;
        }

        std::lock_guard<std::mutex> journalLock(candidateJournalMutex);
        SYSTEMTIME time;
        GetLocalTime(&time);
        char timestamp[32];
        snprintf(timestamp, sizeof(timestamp), "[%04u-%02u-%02u %02u:%02u:%02u] ",
            time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
        std::string prefix(timestamp);
        std::string text = prefix + "Candidate block hash: " + hash + "\r\n" +
            prefix + "Candidate reward association: " + hash + " " + address + "\r\n" +
            prefix + "Candidate nonce: " + stratum::wordText(candidate.nonce) +
            "; job: " + candidate.job.id + "\r\n";
        HANDLE file = CreateFileW(journal.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
        DWORD error = ERROR_SUCCESS;
        if (file == INVALID_HANDLE_VALUE) error = GetLastError();
        else {
            DWORD written = 0;
            if (!WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr))
                error = GetLastError();
            else if (written != text.size()) error = ERROR_WRITE_FAULT;
            if (error == ERROR_SUCCESS && !FlushFileBuffers(file)) error = GetLastError();
            if (!CloseHandle(file) && error == ERROR_SUCCESS) error = GetLastError();
        }
        if (error != ERROR_SUCCESS) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                state.candidateJournalFailed = true;
            }
            log("Candidate block hash: " + hash);
            log("Candidate reward association: " + hash + " " + address);
            log("POSSIBLE BLOCK HISTORY SAVE FAILED (Windows error " + std::to_string(error) +
                "). Submission will still be attempted; copy the displayed hash.");
        }
    }

    void log(const std::string& message) {
        std::string safe = message.substr(0, 512);
        for (char& c : safe) if (static_cast<unsigned char>(c) < 32) c = ' ';
        std::lock_guard<std::mutex> lock(mutex);
        if (state.messages.size() == 200) {
            state.messages.pop_front();
            ++state.messagesDropped;
        }
        state.messages.push_back(safe);
    }
    void status(const std::string& message, Phase phase) {
        std::lock_guard<std::mutex> lock(mutex);
        state.status = message;
        state.phase = phase;
    }
    static std::string rejectionDetail(const stratum::Json& error) {
        if (error.type != stratum::Json::Type::Array || error.array.size() < 2)
            return "No reason supplied by service.";
        std::string detail;
        if (error.at(0).type == stratum::Json::Type::Number) {
            std::ostringstream code;
            code << error.at(0).numeric();
            detail = "code " + code.str() + ": ";
        }
        if (error.at(1).type == stratum::Json::Type::String)
            return detail + error.at(1).string();
        return detail + "No reason supplied by service.";
    }
    void checkCancel() const {
        if (cancel.load()) throw std::runtime_error("Stopped by user");
    }
    static std::runtime_error socketError(const std::string& action) {
        return std::runtime_error(action + " (Windows socket error " + std::to_string(WSAGetLastError()) + ")");
    }

    struct Connection {
        SOCKET socket = INVALID_SOCKET;
        bool initialized = false;
        Connection() {
            WSADATA data{};
            int error = WSAStartup(MAKEWORD(2, 2), &data);
            if (error) throw std::runtime_error("Winsock startup failed: " + std::to_string(error));
            initialized = true;
        }
        ~Connection() {
            if (socket != INVALID_SOCKET) closesocket(socket);
            if (initialized) WSACleanup();
        }
    };

    bool ready(SOCKET socket, bool write, long micros) {
        checkCancel();
        fd_set readSet, writeSet, errorSet;
        FD_ZERO(&readSet); FD_ZERO(&writeSet); FD_ZERO(&errorSet);
        if (write) FD_SET(socket, &writeSet); else FD_SET(socket, &readSet);
        FD_SET(socket, &errorSet);
        timeval timeout{0, micros};
        int result = select(0, &readSet, &writeSet, &errorSet, &timeout);
        if (result == SOCKET_ERROR) throw socketError("Network wait failed");
        if (FD_ISSET(socket, &errorSet) && !write) throw std::runtime_error("Socket connection failed");
        return result > 0;
    }

    void connect(Connection& connection, const std::string& host, const std::string& port) {
        std::wstring name(host.begin(), host.end()), service(port.begin(), port.end());
        ADDRINFOEXW hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        PADDRINFOEXW addresses = nullptr;
        HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event) throw std::runtime_error("Could not create DNS cancellation event");
        OVERLAPPED overlapped{};
        overlapped.hEvent = event;
        HANDLE lookup = nullptr;
        timeval dnsTimeout{10, 0};
        int result = GetAddrInfoExW(name.c_str(), service.c_str(), NS_ALL, nullptr, &hints,
                                   &addresses, &dnsTimeout, &overlapped, nullptr, &lookup);
        bool aborted = false;
        if (result == WSA_IO_PENDING) {
            auto deadline = Clock::now() + std::chrono::seconds(10);
            while (WaitForSingleObject(event, 100) == WAIT_TIMEOUT) {
                if (cancel.load() || Clock::now() >= deadline) {
                    aborted = true;
                    GetAddrInfoExCancel(&lookup);
                    break;
                }
            }
            // The OVERLAPPED storage must remain alive until cancellation completes.
            WaitForSingleObject(event, INFINITE);
            result = GetAddrInfoExOverlappedResult(&overlapped);
        }
        CloseHandle(event);
        if (result || aborted) {
            if (addresses) FreeAddrInfoExW(addresses);
            checkCancel();
            throw std::runtime_error("DNS lookup failed or timed out: " + std::to_string(result));
        }
        struct AddressGuard {
            PADDRINFOEXW value;
            ~AddressGuard() { if (value) FreeAddrInfoExW(value); }
        } guard{addresses};
        auto deadline = Clock::now() + std::chrono::seconds(10);
        for (auto address = addresses; address; address = address->ai_next) {
            checkCancel();
            if (connection.socket != INVALID_SOCKET) closesocket(connection.socket);
            connection.socket = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
            if (connection.socket == INVALID_SOCKET) continue;
            u_long nonblocking = 1;
            if (ioctlsocket(connection.socket, FIONBIO, &nonblocking)) throw socketError("Nonblocking setup failed");
            int connected = ::connect(connection.socket, address->ai_addr, static_cast<int>(address->ai_addrlen));
            if (!connected) return;
            if (WSAGetLastError() != WSAEWOULDBLOCK) continue;
            while (Clock::now() < deadline) {
                if (ready(connection.socket, true, 100000)) {
                    int error = 0, size = sizeof(error);
                    if (getsockopt(connection.socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size))
                        throw socketError("Connection status failed");
                    if (!error) return;
                    break;
                }
            }
        }
        throw std::runtime_error("Could not connect to solo service within 10 seconds. Check internet/firewall and try again.");
    }

    void sendLine(SOCKET socket, const std::string& text) {
        size_t sent = 0;
        auto deadline = Clock::now() + std::chrono::seconds(10);
        while (sent < text.size()) {
            checkCancel();
            if (Clock::now() >= deadline) throw std::runtime_error("Sending to solo service timed out");
            int result = send(socket, text.data() + sent, static_cast<int>(text.size() - sent), 0);
            if (result > 0) {
                sent += result;
                std::lock_guard<std::mutex> lock(mutex);
                state.bytesSent += static_cast<uint64_t>(result);
            }
            else if (result == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)
                ready(socket, true, 100000);
            else throw socketError("Sending to solo service failed");
        }
    }

    void sendCandidate(SOCKET socket, uint32_t submissionId, const std::string& address,
                       const SoloWork::Candidate& candidate) {
        if (candidate.hash <= candidate.job.networkTarget) {
            std::string hash = stratum::hexText(candidate.hash.data(), candidate.hash.size());
            std::lock_guard<std::mutex> lock(mutex);
            for (auto& item : state.finds) {
                if (item.blockCandidate && item.hash == hash && item.outcome == Find::Outcome::Detected) {
                    item.id = submissionId;
                    item.outcome = Find::Outcome::SendUnknown;
                    break;
                }
            }
        }
        sendLine(socket, stratum::submit(submissionId, address, candidate.job, candidate.extra2, candidate.nonce));
    }

    void session(const std::string& address, const std::string& host, const std::string& port,
                 const MiningOptions& options, const std::filesystem::path& journal) {
        SoloWork work(options, [this, &address, &journal](const SoloWork::Candidate& candidate) {
            recordCandidate(candidate, address, journal);
        });
        Connection connection;
        status("Connecting to solo service...", Phase::Connecting);
        log("Connecting to " + host + ":" + port + " using unencrypted Stratum V1.");
        connect(connection, host, port);
        SOCKET socket = connection.socket;
        sendLine(socket, "{\"id\":1,\"method\":\"mining.subscribe\",\"params\":[\"BitcoinMiner/solo-1\"]}\n");
        sendLine(socket, "{\"id\":2,\"method\":\"mining.authorize\",\"params\":[" + stratum::quote(address) + ",\"x\"]}\n");
        status("Connected; waiting for authorization and work...", Phase::Authorizing);

        bool subscribed = false, authorized = false, haveJob = false, workReady = false;
        const auto payoutScript = bitcoinAddressScript(std::wstring(address.begin(), address.end()));
        double difficulty = 1;
        stratum::Subscription sub;
        stratum::Job job;
        uint32_t nextId = 4;
        struct Pending { Clock::time_point sent; bool blockCandidate; };
        std::map<uint32_t, Pending> pending;
        std::string buffer;
        auto started = Clock::now(), lastMessage = started, partialSince = started;
        auto prepare = [&]() {
            if (!subscribed || !authorized || !haveJob) return;
            uint64_t payout = payout_verify::verifyJob(job, sub, payoutScript);
            log("Pool job pays selected address " + std::to_string(payout) +
                " satoshis. This checks the proposed output, not block acceptance or fee fairness.");
            uint32_t startNonce = work.replace(job, sub);
            log("New job starting nonce: " + std::to_string(startNonce) +
                ". Starting numbers do not predict a winning hash.");
            workReady = true;
            status("SOLO: hashing real work (no payout yet)", Phase::Mining);
            std::lock_guard<std::mutex> lock(mutex);
            state.target = job.networkTarget;
            ++state.jobs;
        };

        while (!cancel.load()) {
            std::deque<SoloWork::Candidate> candidates;
            auto progress = work.poll(candidates);
            for (const auto& message : progress.solverMessages) log(message);
            {
                std::lock_guard<std::mutex> lock(mutex);
                state.cpuHashes = progress.cpuHashes;
                state.gpuHashes = progress.gpuHashes;
                state.hashes = progress.cpuHashes + progress.gpuHashes;
                state.workerHashes = progress.workerHashes;
                state.nonce = progress.nonce;
                state.hasBest = progress.hasBest;
                state.best = progress.best;
                state.trials = progress.trials;
            }
            for (const auto& candidate : candidates) {
                bool block = candidate.hash <= candidate.job.networkTarget;
                if (pending.size() >= 32 || nextId == UINT32_MAX)
                    throw std::runtime_error("Too many unacknowledged submissions; stop and reconnect");
                uint32_t submissionId = nextId++;
                std::string hash = stratum::hexText(candidate.hash.data(), candidate.hash.size());
                sendCandidate(socket, submissionId, address, candidate);
                pending.emplace(submissionId, Pending{Clock::now(), block});
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    ++state.submitted;
                    state.pending = pending.size();
                    if (block) {
                        for (auto& item : state.finds)
                            if (item.id == submissionId && item.blockCandidate)
                                item.outcome = Find::Outcome::Pending;
                    } else {
                        if (state.finds.size() == 200) state.finds.pop_front();
                        state.finds.push_back({submissionId, false, hash});
                    }
                }
                log((block ? "NETWORK-TARGET CANDIDATE" : "Share") +
                    std::string(" submission #") + std::to_string(submissionId) +
                    " sent; awaiting service response. Not a confirmed payment.");
            }
            if (ready(socket, false, 10000)) {
                char incoming[8192];
                int received = recv(socket, incoming, sizeof(incoming), 0);
                if (received == 0) throw std::runtime_error("Solo service disconnected. Mining stopped; press Start Solo to retry.");
                if (received < 0) {
                    if (WSAGetLastError() != WSAEWOULDBLOCK) throw socketError("Receiving solo work failed");
                } else {
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        state.bytesReceived += static_cast<uint64_t>(received);
                        state.lastReceive = Clock::now();
                    }
                    if (buffer.empty()) partialSince = Clock::now();
                    buffer.append(incoming, received);
                    size_t end;
                    while ((end = buffer.find('\n')) != std::string::npos) {
                        std::string line = buffer.substr(0, end);
                        buffer.erase(0, end + 1);
                        if (line.empty() || line == "\r") continue;
                        stratum::Json message = stratum::parse(line);
                        lastMessage = Clock::now();
                        partialSince = lastMessage;
                        if (message.type != stratum::Json::Type::Object)
                            throw std::runtime_error("Stratum message is not an object");
                        auto method = message.object.find("method");
                        if (method != message.object.end() && !method->second.null()) {
                            std::string name = method->second.string();
                            const auto& params = message.at("params");
                            if (name == "mining.set_difficulty") {
                                difficulty = params.at(0).numeric();
                                stratum::difficultyTarget(difficulty);
                                log("Service share difficulty: " + std::to_string(difficulty) + " (applies to next job).");
                            } else if (name == "mining.notify") {
                                job = stratum::job(params, difficulty);
                                haveJob = true;
                                workReady = false;
                                prepare();
                                log("New real Bitcoin job received. Old work replaced.");
                            } else if (name == "mining.set_extranonce") {
                                throw std::runtime_error("Service changed subscription extranonce; restart solo mining.");
                            } else if (name == "client.reconnect") {
                                throw std::runtime_error("Service requested reconnect. Stopped; press Start Solo to reconnect to the configured endpoint.");
                            } else if (name == "client.show_message") {
                                log("Service message: " + params.at(0).string());
                            } else {
                                auto id = message.object.find("id");
                                if (id != message.object.end() && !id->second.null()) {
                                    std::string token;
                                    if (id->second.type == stratum::Json::Type::String) token = stratum::quote(id->second.string());
                                    else {
                                        double value = id->second.numeric();
                                        if (value < 0 || value > UINT32_MAX || std::floor(value) != value)
                                            throw std::runtime_error("Unsupported service request identifier");
                                        token = std::to_string(static_cast<uint32_t>(value));
                                    }
                                    sendLine(socket, "{\"id\":" + token + ",\"result\":null,\"error\":[-32601,\"Unsupported method\",null]}\n");
                                }
                                log("Ignored unsupported service method: " + name);
                            }
                        } else {
                            const auto& idValue = message.at("id");
                            if (idValue.null()) continue;
                            double numericId = idValue.numeric();
                            if (numericId < 1 || numericId > UINT32_MAX || std::floor(numericId) != numericId)
                                throw std::runtime_error("Invalid response identifier");
                            uint32_t id = static_cast<uint32_t>(numericId);
                            const auto& error = message.at("error");
                            if (id == 3) {
                                log(error.null() ? "Difficulty preference sent; service chooses actual difficulty."
                                                 : "Service declined optional difficulty preference; using assigned difficulty.");
                                continue;
                            }
                            const auto& result = message.at("result");
                            if (id == 1) {
                                if (!error.null()) throw std::runtime_error("Subscription rejected: " + rejectionDetail(error));
                                if (subscribed) throw std::runtime_error("Subscription duplicated");
                                sub = stratum::subscription(result);
                                subscribed = true;
                                log("Stratum subscription established.");
                                prepare();
                            } else if (id == 2) {
                                if (!error.null()) throw std::runtime_error("Payout address authorization rejected: " + rejectionDetail(error));
                                if (!result.flag()) throw std::runtime_error("Payout address authorization rejected: no reason supplied by service.");
                                if (authorized) throw std::runtime_error("Payout address authorization duplicated");
                                authorized = true;
                                status("Authorized; waiting for mining work...", Phase::Authorized);
                                log("Payout address authorized. Authorization is not a payment.");
                                sendLine(socket, "{\"id\":3,\"method\":\"mining.suggest_difficulty\",\"params\":[1]}\n");
                                log("Requested share difficulty 1 after authorization; service chooses the actual difficulty.");
                                prepare();
                            } else {
                                auto found = pending.find(id);
                                if (found == pending.end()) throw std::runtime_error("Unexpected submission response");
                                if (error.null() && result.type != stratum::Json::Type::Boolean)
                                    throw std::runtime_error("Malformed submission acknowledgement; result unknown");
                                bool accepted = error.null() && result.type == stratum::Json::Type::Boolean && result.boolean;
                                {
                                    std::lock_guard<std::mutex> lock(mutex);
                                    if (accepted) ++state.accepted; else ++state.rejected;
                                    if (found->second.blockCandidate) {
                                        ++state.blockCandidateResponses;
                                        if (accepted) ++state.blockCandidateAccepted;
                                    }
                                    for (auto& item : state.finds) {
                                        if (item.id == id) {
                                            item.outcome = accepted ? Find::Outcome::Accepted : Find::Outcome::Rejected;
                                            if (!accepted) item.detail = rejectionDetail(error);
                                            break;
                                        }
                                    }
                                    state.pending = pending.size() - 1;
                                }
                                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    Clock::now() - found->second.sent).count();
                                log(std::string(found->second.blockCandidate ? "Network-target candidate #" : "Share #") +
                                    std::to_string(id) + (accepted ? " accepted" : " rejected") +
                                    " by service after " + std::to_string(elapsed) + " ms." +
                                    (accepted ? " Not a confirmed block or payment." : " " + rejectionDetail(error)));
                                if (found->second.blockCandidate)
                                    log("Network-target candidate response received. Verify block acceptance and reward independently; no confirmed payout is claimed.");
                                pending.erase(found);
                            }
                        }
                    }
                    if (buffer.size() > 262144) throw std::runtime_error("Solo service message exceeds size limit");
                }
            }
            auto now = Clock::now();
            if (!workReady && now - started > std::chrono::seconds(30))
                throw std::runtime_error("No authorized mining work within 30 seconds; stopped.");
            if (now - lastMessage > std::chrono::seconds(180))
                throw std::runtime_error("No service messages for 3 minutes; stopped to avoid stale mining.");
            if (!buffer.empty() && now - partialSince > std::chrono::seconds(30))
                throw std::runtime_error("Incomplete service message timed out");
            for (const auto& entry : pending)
                if (now - entry.second.sent > std::chrono::seconds(30))
                    throw std::runtime_error("Submission acknowledgement timed out; result unknown. Stopped.");
        }
    }

public:
    ~SoloMiner() { stop(); }
    bool running() const { return active.load(); }
    Snapshot snapshot() {
        std::lock_guard<std::mutex> lock(mutex);
        Snapshot out = state;
        state.messages.clear();
        return out;
    }
    void start(const std::string& address, const std::string& host = "stratum.ckpool.org",
               const std::string& port = "3333", const MiningOptions& options = {},
               const std::filesystem::path& journal = {}) {
        stop();
        if (!isValidBitcoinMainnetAddress(std::wstring(address.begin(), address.end())))
            throw std::runtime_error("A valid Bitcoin mainnet payout address is required");
        if (options.cpuThreads > std::max(1u, std::thread::hardware_concurrency()) ||
            (!options.cpuThreads && !options.useGpu))
            throw std::runtime_error("Select at least one CPU thread or enable a GPU");
        {
            std::lock_guard<std::mutex> lock(mutex);
            state = Snapshot{};
            state.status = "Starting solo connection...";
            state.phase = Phase::Connecting;
        }
        cancel.store(false);
        active.store(true);
        try {
            thread = std::thread([this, address, host, port, options, journal]() {
                if (!SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL))
                    log("Warning: Windows could not lower the solo hashing thread priority.");
                try {
                    log("Selected " + std::to_string(options.cpuThreads) + " CPU workers" +
                        (options.useGpu ? " plus DirectCompute GPU hashing." : "; GPU hashing disabled."));
                    session(address, host, port, options, journal);
                    status("Solo stopped", Phase::Stopped);
                    log("Solo mining stopped.");
                } catch (const std::exception& error) {
                    if (cancel.load()) {
                        status("Solo stopped", Phase::Stopped);
                        log("Solo mining stopped by user.");
                    } else {
                        status("SOLO ERROR - see log", Phase::Error);
                        log(std::string("SOLO ERROR: ") + error.what());
                    }
                }
                uint64_t unconfirmed = 0;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    unconfirmed = state.pending;
                }
                if (unconfirmed)
                    log(std::to_string(unconfirmed) + " submission(s) have no confirmed response; outcome unknown.");
                active.store(false);
            });
        } catch (const std::system_error&) {
            active.store(false);
            throw;
        }
    }
    void stop() {
        cancel.store(true);
        if (thread.joinable()) thread.join();
        active.store(false);
    }
};
