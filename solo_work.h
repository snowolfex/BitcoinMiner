#pragma once

#include "gpu_miner.h"
#include "nonce_model.h"
#include "solver_process.h"
#include <condition_variable>
#include <memory>
#include <thread>
#include <mutex>
#include <deque>
#include <random>
#include <chrono>
#include <functional>

enum class ExperimentalNonce { None, Genesis, Clock, History };

inline uint32_t clockNonce(uint64_t ticks) {
    ticks += 0x9e3779b97f4a7c15ULL;
    ticks = (ticks ^ (ticks >> 30)) * 0xbf58476d1ce4e5b9ULL;
    ticks = (ticks ^ (ticks >> 27)) * 0x94d049bb133111ebULL;
    return static_cast<uint32_t>(ticks ^ (ticks >> 31));
}

class NonceRange {
    uint64_t next = 0, remaining = 0;
public:
    void reset(uint32_t start, bool fullCycle) {
        next = start;
        remaining = fullCycle ? (uint64_t(1) << 32) : (uint64_t(1) << 32) - start;
    }
    bool take(uint32_t limit, uint32_t& first, uint32_t& count) {
        if (!limit) throw std::invalid_argument("Nonce batch limit must be positive");
        if (!remaining) return false;
        first = static_cast<uint32_t>(next);
        count = static_cast<uint32_t>(std::min<uint64_t>(
            limit, std::min<uint64_t>(remaining, (uint64_t(1) << 32) - next)));
        next = (next + count) & UINT32_MAX;
        remaining -= count;
        return true;
    }
};

struct MiningOptions {
    unsigned cpuThreads = 1;
    bool useGpu = false;
    unsigned gpuIndex = 0;
    bool randomNonceStart = true;
    uint32_t fixedNonceStart = 0;
    ExperimentalNonce experimentalNonce = ExperimentalNonce::None;
    bool fullNonceCycle = false;
    bool quickWorkSwitch = false;
    bool parallelHistoryComparison = false;
    bool solverExperiment = false;
    solver_process::Options solver;
    std::shared_ptr<const nonce_model::Model> historyModel;
};

class SoloWork {
    friend struct SoloWorkTestAccess;
public:
    struct Candidate {
        stratum::Job job;
        std::vector<uint8_t> extra2;
        uint32_t nonce;
        stratum::Hash hash;
        uint64_t generation;
    };
    struct Progress {
        uint64_t cpuHashes = 0, gpuHashes = 0;
        std::vector<uint64_t> workerHashes;
        uint32_t nonce = 0;
        bool hasBest = false;
        stratum::Hash best{};
        std::array<nonce_model::Trial, 2> trials{};
        std::deque<std::string> solverMessages;
    };

private:
    struct Batch {
        stratum::Job job;
        std::vector<uint8_t> extra2;
        std::array<uint8_t, 80> header;
        uint32_t first, count;
        uint64_t generation;
        unsigned trial = 0;
    };
    struct ComparisonArm {
        nonce_model::Range ranked;
        NonceRange random;
        std::vector<uint8_t> extra2;
        std::array<uint8_t, 80> header{};
    };
    static constexpr uint32_t batchSize = 4096;
    static constexpr uint32_t gpuBatchSize = 16384;
    static constexpr uint32_t gpuQuickBatchSize = 4096;
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::thread> workers;
    bool stopping = false, haveWork = false;
    uint64_t generation = 0;
    NonceRange nonceRange;
    nonce_model::Range historyRange;
    std::array<ComparisonArm, 2> comparisonArms;
    std::shared_ptr<const nonce_model::Model> historyModel;
    unsigned currentTrial = 1;
    stratum::Subscription subscription;
    stratum::Job job;
    std::vector<uint8_t> extra2;
    std::array<uint8_t, 80> header{};
    std::deque<Candidate> candidates;
    std::function<void(const Candidate&)> onBlockCandidate;
    std::deque<std::string> solverMessages;
    Batch solverBatch{};
    bool solverEnabled = false;
    solver_process::Options solverOptions;
    Progress progress;
    std::string error;
    bool randomNonceStart = true;
    uint32_t fixedNonceStart = 0;
    ExperimentalNonce experimentalNonce = ExperimentalNonce::None;
    bool fullNonceCycle = false, quickWorkSwitch = false;
    bool parallelHistoryComparison = false;
    unsigned cpuWorkerCount = 0;
    std::mt19937_64 randomEngine;

    uint32_t nonceStart() {
        if (experimentalNonce == ExperimentalNonce::Genesis) return 2083236893u;
        if (experimentalNonce == ExperimentalNonce::Clock) {
            auto ticks = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            return clockNonce(static_cast<uint64_t>(ticks));
        }
        if (!randomNonceStart) return fixedNonceStart;
        std::uniform_int_distribution<uint32_t> dist(0, UINT32_MAX);
        return dist(randomEngine);
    }

    uint32_t resetRange() {
        if (experimentalNonce == ExperimentalNonce::History) {
            currentTrial ^= 1;
            return historyRange.reset(*historyModel, currentTrial != 0,
                static_cast<uint32_t>(randomEngine()), randomEngine);
        }
        uint32_t start = nonceStart();
        nonceRange.reset(start, fullNonceCycle);
        return start;
    }

    bool takeRange(uint32_t limit, uint32_t& first, uint32_t& count) {
        return experimentalNonce == ExperimentalNonce::History
            ? historyRange.take(limit, first, count) : nonceRange.take(limit, first, count);
    }

    uint32_t resetComparisonArm(unsigned trial) {
        auto& arm = comparisonArms[trial];
        arm.extra2 = extra2;
        arm.header = stratum::header(job, subscription, extra2);
        uint32_t start = static_cast<uint32_t>(randomEngine());
        if (trial == 0) return arm.ranked.reset(*historyModel, false, start, randomEngine);
        arm.random.reset(start, true);
        return start;
    }

    bool acquire(Batch& batch, uint32_t maxCount, unsigned workerOrdinal) {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [&] { return stopping || haveWork; });
        if (stopping) return false;
        uint32_t first = 0, count = 0;
        if (parallelHistoryComparison) {
            unsigned trial = (workerOrdinal + currentTrial) % 2;
            auto& arm = comparisonArms[trial];
            auto take = [&] {
                return trial == 0 ? arm.ranked.take(maxCount, first, count)
                                  : arm.random.take(maxCount, first, count);
            };
            if (!take()) {
                if (!stratum::incrementExtra(extra2))
                    throw std::runtime_error("Extranonce space exhausted; restart solo mining");
                resetComparisonArm(trial);
                if (!take()) throw std::runtime_error("Could not allocate a comparison nonce range");
            }
            batch = {job, arm.extra2, arm.header, first, count, generation, trial};
            return true;
        }
        if (!takeRange(maxCount, first, count)) {
            if (!stratum::incrementExtra(extra2))
                throw std::runtime_error("Extranonce space exhausted; restart solo mining");
            header = stratum::header(job, subscription, extra2);
            resetRange();
            if (!takeRange(maxCount, first, count))
                throw std::runtime_error("Could not allocate a nonce range");
        }
        batch = {job, extra2, header, first, count, generation, currentTrial};
        return true;
    }

    void worker(unsigned index, bool gpu, unsigned adapter) {
        try {
            if (!SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL))
                throw std::runtime_error("Windows could not lower mining worker priority");
            std::unique_ptr<GpuMiner> device;
            if (gpu) device = std::make_unique<GpuMiner>(adapter);
            Batch batch;
            std::vector<stratum::Hash> hashes;
            std::vector<Candidate> found;
            uint32_t workerBatchSize = gpu
                ? (quickWorkSwitch ? gpuQuickBatchSize : gpuBatchSize)
                : (quickWorkSwitch ? 256 : batchSize);
            while (acquire(batch, workerBatchSize, gpu ? cpuWorkerCount : index)) {
                auto started = std::chrono::steady_clock::now();
                stratum::Hash best{};
                best.fill(0xff);
                found.clear();
                found.reserve(8);
                if (gpu) {
                    auto result = device->scan(batch.header, batch.first, batch.count,
                                               batch.job.shareTarget, batch.job.networkTarget);
                    best = result.best;
                    Sha256d80Context verifyContext{};
                    initSha256d80Context(batch.header.data(), verifyContext);
                    for (const auto& hit : result.hits) {
                        uint8_t verifiedDigest[32];
                        sha256d80WithContext(verifyContext, hit.nonce, verifiedDigest);
                        stratum::Hash verified{};
                        std::copy(verifiedDigest, verifiedDigest + 32, verified.begin());
                        std::reverse(verified.begin(), verified.end());
                        if (verified != hit.hash ||
                            (verified > batch.job.shareTarget && verified > batch.job.networkTarget))
                            throw std::runtime_error("GPU candidate failed CPU verification; mining stopped");
                        found.push_back({batch.job, batch.extra2, hit.nonce, verified, batch.generation});
                    }
                } else {
                    Sha256d80Context cpuContext{};
                    initSha256d80Context(batch.header.data(), cpuContext);
                    hashes.clear();
                    hashes.reserve(batch.count);
                    for (uint32_t i = 0; i < batch.count; ++i) {
                        uint8_t digest[32];
                        sha256d80WithContext(cpuContext, batch.first + i, digest);
                        stratum::Hash hash{};
                        std::copy(digest, digest + 32, hash.begin());
                        std::reverse(hash.begin(), hash.end());
                        hashes.push_back(hash);
                    }
                    for (uint32_t i = 0; i < batch.count; ++i) {
                        const auto& hash = hashes.at(i);
                        if (hash < best) best = hash;
                        if (hash <= batch.job.shareTarget || hash <= batch.job.networkTarget) {
                            found.push_back({batch.job, batch.extra2, batch.first + i, hash, batch.generation});
                        }
                    }
                }
                for (const auto& candidate : found)
                    if (candidate.hash <= candidate.job.networkTarget && onBlockCandidate)
                        onBlockCandidate(candidate);
                std::lock_guard<std::mutex> lock(mutex);
                if (stopping) return;
                if (experimentalNonce == ExperimentalNonce::History) {
                    auto& trial = progress.trials[batch.trial];
                    trial.hashes += batch.count;
                    trial.hits += found.size();
                    trial.workerSeconds += std::chrono::duration<double>(
                        std::chrono::steady_clock::now() - started).count();
                    const auto& target = std::max(batch.job.shareTarget, batch.job.networkTarget);
                    // Convert the big-endian target to (T+1)/2^256.
                    long double probability = 0;
                    for (size_t i = 0; i < target.size(); ++i)
                        probability += std::ldexp(static_cast<long double>(target[i]), -8 * static_cast<int>(i + 1));
                    probability += std::ldexp(1.0L, -256);
                    trial.expectedHits += static_cast<double>(probability * batch.count);
                }
                if (gpu) progress.gpuHashes += batch.count;
                else {
                    progress.cpuHashes += batch.count;
                    progress.workerHashes.at(index) += batch.count;
                }
                progress.nonce = batch.first + batch.count - 1;
                if (!progress.hasBest || best < progress.best) {
                    progress.best = best;
                    progress.hasBest = true;
                }
                for (auto& candidate : found) {
                    if (batch.generation != generation && candidate.hash > candidate.job.networkTarget) continue;
                    if (candidates.size() >= 128)
                        throw std::runtime_error("Mining candidate queue is full; stopped rather than losing submissions");
                    candidates.push_back(std::move(candidate));
                }
            }
        } catch (const std::exception& exception) {
            std::lock_guard<std::mutex> lock(mutex);
            if (error.empty()) error = exception.what();
            stopping = true;
            changed.notify_all();
        }
    }

    void solverWorker() {
        try {
            uint64_t seen = 0;
            for (;;) {
                Batch batch;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    changed.wait(lock, [&] { return stopping || (haveWork && generation != seen); });
                    if (stopping) return;
                    batch = solverBatch;
                    seen = batch.generation;
                }
                const auto& target = std::max(batch.job.shareTarget, batch.job.networkTarget);
                auto result = solver_process::run(batch.header, target, batch.first,
                    batch.first + batch.count - 1, solverOptions, [&] {
                        std::lock_guard<std::mutex> lock(mutex);
                        return stopping || generation != batch.generation;
                    });
                if (result.status == "sat" && result.hash <= batch.job.networkTarget && onBlockCandidate)
                    onBlockCandidate({batch.job, batch.extra2, result.nonce, result.hash, batch.generation});
                std::lock_guard<std::mutex> lock(mutex);
                if (stopping) return;
                if (batch.generation != generation &&
                    (result.status != "sat" || result.hash > batch.job.networkTarget)) continue;
                if (result.status == "error") {
                    std::string detail = result.reason;
                    if (!result.standardError.empty()) detail += "; " + result.standardError;
                    throw std::runtime_error("Solver experiment failed: " + detail);
                }
                if (result.status == "sat") {
                    if (candidates.size() >= 128)
                        throw std::runtime_error("Mining candidate queue is full; stopped rather than losing submissions");
                    candidates.push_back({batch.job, batch.extra2, result.nonce, result.hash, batch.generation});
                }
                if (solverMessages.size() >= 200)
                    throw std::runtime_error("Solver diagnostics queue is full; mining stopped");
                solverMessages.push_back("Solver research: " + result.status +
                    (result.reason.empty() ? "" : " (" + result.reason + ")") +
                    ". Normal hashing continues; solver work is not included in A/B hash counts.");
            }
        } catch (const std::exception& exception) {
            std::lock_guard<std::mutex> lock(mutex);
            if (error.empty()) error = exception.what();
            stopping = true;
            changed.notify_all();
        }
    }

public:
    explicit SoloWork(const MiningOptions& options,
                      std::function<void(const Candidate&)> candidateCallback = {})
        : onBlockCandidate(std::move(candidateCallback)) {
        unsigned maximum = std::max(1u, std::thread::hardware_concurrency());
        if (options.cpuThreads > maximum || (!options.cpuThreads && !options.useGpu))
            throw std::runtime_error("Select CPU threads within your logical processor count, or enable a GPU");
        randomNonceStart = options.randomNonceStart;
        fixedNonceStart = options.fixedNonceStart;
        experimentalNonce = options.experimentalNonce;
        historyModel = options.historyModel;
        if (experimentalNonce == ExperimentalNonce::History && !historyModel)
            throw std::runtime_error("History experiment requires a verified historical model");
        parallelHistoryComparison = options.parallelHistoryComparison;
        cpuWorkerCount = options.cpuThreads;
        if (parallelHistoryComparison &&
            (experimentalNonce != ExperimentalNonce::History ||
             options.cpuThreads + (options.useGpu ? 1u : 0u) < 2))
            throw std::runtime_error("Simultaneous comparison requires history mode and at least two CPU/GPU workers");
        solverEnabled = options.solverExperiment;
        solverOptions = options.solver;
        if (solverEnabled && (experimentalNonce != ExperimentalNonce::History ||
                              solverOptions.executable.empty() || solverOptions.script.empty()))
            throw std::runtime_error("Solver experiment requires history mode, Python and the solver script");
        fullNonceCycle = options.fullNonceCycle;
        quickWorkSwitch = options.quickWorkSwitch;
        randomEngine.seed(static_cast<uint64_t>(GetTickCount64()) ^
            (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(this)) << 16));
        currentTrial = static_cast<unsigned>(randomEngine() & 1);
        progress.workerHashes.resize(options.cpuThreads);
        try {
            for (unsigned i = 0; i < options.cpuThreads; ++i)
                workers.emplace_back([this, i] { worker(i, false, 0); });
            if (options.useGpu)
                workers.emplace_back([this, options] { worker(0, true, options.gpuIndex); });
            if (solverEnabled)
                workers.emplace_back([this] { solverWorker(); });
        } catch (const std::exception&) {
            stop();
            throw;
        }
    }
    ~SoloWork() { stop(); }
    SoloWork(const SoloWork&) = delete;
    SoloWork& operator=(const SoloWork&) = delete;

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
        }
        changed.notify_all();
        for (auto& thread : workers) if (thread.joinable()) thread.join();
    }
    uint32_t replace(const stratum::Job& newJob, const stratum::Subscription& sub) {
        std::lock_guard<std::mutex> lock(mutex);
        job = newJob;
        subscription = sub;
        if (extra2.empty()) extra2.assign(sub.extra2Size, 0);
        else if (!stratum::incrementExtra(extra2))
            throw std::runtime_error("Extranonce space exhausted; restart solo mining");
        if (solverEnabled) {
            if (extra2.empty())
                throw std::runtime_error("Solver experiment requires a nonempty pool extranonce");
            // Reserve a distinct header so an overlapping solver result cannot duplicate a worker submission.
            auto solverExtra = extra2;
            auto solverHeader = stratum::header(job, sub, solverExtra);
            if (!stratum::incrementExtra(extra2))
                throw std::runtime_error("Extranonce space exhausted; restart solo mining");
            uint32_t offset = static_cast<uint32_t>(randomEngine()) & 0x00ff0000u;
            uint32_t first = (uint32_t(historyModel->order[0]) << 24) | offset;
            solverBatch = {job, solverExtra, solverHeader, first, 65536, generation + 1, 0};
        }
        uint32_t start;
        if (parallelHistoryComparison) {
            if (extra2.empty())
                throw std::runtime_error("Simultaneous comparison requires a nonempty pool extranonce");
            start = resetComparisonArm(0);
            if (!stratum::incrementExtra(extra2))
                throw std::runtime_error("Extranonce space exhausted; restart solo mining");
            resetComparisonArm(1);
            currentTrial ^= 1;
        } else {
            header = stratum::header(job, sub, extra2);
            start = resetRange();
        }
        ++generation;
        candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
            [](const Candidate& candidate) { return candidate.hash > candidate.job.networkTarget; }),
            candidates.end());
        haveWork = true;
        changed.notify_all();
        return start;
    }
    Progress poll(std::deque<Candidate>& out) {
        std::lock_guard<std::mutex> lock(mutex);
        if (!error.empty()) throw std::runtime_error(error);
        out.swap(candidates);
        Progress snapshot = progress;
        snapshot.solverMessages.swap(solverMessages);
        return snapshot;
    }
};
