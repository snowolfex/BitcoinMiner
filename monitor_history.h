#pragma once

#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <locale>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace monitor_history {
constexpr int64_t retentionSeconds = 30LL * 24 * 60 * 60;
constexpr const char* header = "utc_epoch,cpu_hashes_per_second,gpu_hashes_per_second,cpu_workers,accepted,rejected,pending,possible_blocks";

struct Sample {
    int64_t time = 0;
    double cpuRate = 0, gpuRate = 0;
    uint32_t cpuWorkers = 0;
    uint64_t accepted = 0, rejected = 0, pending = 0, candidates = 0;
};

inline int64_t now() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

inline std::string day(int64_t epoch) {
    if (epoch < 0 || epoch > 253402300799LL) throw std::runtime_error("Invalid history timestamp");
    ULONGLONG ticks = (static_cast<ULONGLONG>(epoch) + 11644473600ULL) * 10000000ULL;
    FILETIME fileTime{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    SYSTEMTIME time{};
    if (!FileTimeToSystemTime(&fileTime, &time)) throw std::runtime_error("Could not convert history timestamp");
    char text[16];
    snprintf(text, sizeof(text), "%04u%02u%02u", time.wYear, time.wMonth, time.wDay);
    return text;
}

inline std::string row(const Sample& s) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << s.time << ',' << std::setprecision(17) << s.cpuRate << ',' << s.gpuRate << ','
        << s.cpuWorkers << ',' << s.accepted << ',' << s.rejected << ',' << s.pending << ',' << s.candidates;
    return out.str();
}

inline Sample parseRow(const std::string& line) {
    std::istringstream fields(line);
    std::vector<std::string> tokens;
    std::string token;
    while (std::getline(fields, token, ',')) tokens.push_back(token);
    if (tokens.size() != 8 || line.empty() || line.back() == ',')
        throw std::runtime_error("Invalid mining history row");
    for (size_t i : {size_t(0), size_t(3), size_t(4), size_t(5), size_t(6), size_t(7)})
        if (tokens[i].empty() || !std::all_of(tokens[i].begin(), tokens[i].end(),
            [](char c) { return c >= '0' && c <= '9'; }))
            throw std::runtime_error("Invalid mining history row");
    std::istringstream in(line);
    in.imbue(std::locale::classic());
    Sample s;
    char commas[7]{};
    if (!(in >> s.time >> commas[0] >> s.cpuRate >> commas[1] >> s.gpuRate >> commas[2] >>
        s.cpuWorkers >> commas[3] >> s.accepted >> commas[4] >> s.rejected >> commas[5] >>
        s.pending >> commas[6] >> s.candidates) ||
        !std::all_of(std::begin(commas), std::end(commas), [](char c) { return c == ','; }) ||
        (in >> std::ws && !in.eof()) || s.time < 0 || s.time > 253402300799LL ||
        !std::isfinite(s.cpuRate) || !std::isfinite(s.gpuRate) || s.cpuRate < 0 || s.gpuRate < 0)
        throw std::runtime_error("Invalid mining history row");
    return s;
}

inline std::vector<double> buckets(const std::vector<Sample>& samples, int64_t current, int64_t span, size_t count) {
    std::vector<double> sums(count, 0), result(count, std::numeric_limits<double>::quiet_NaN());
    std::vector<size_t> counts(count, 0);
    if (!count || span <= 0) return result;
    for (const auto& s : samples) {
        int64_t age = current - s.time;
        if (age < 0 || age >= span) continue;
        size_t index = count - 1 - static_cast<size_t>(age * static_cast<int64_t>(count) / span);
        sums[index] += s.cpuRate + s.gpuRate;
        ++counts[index];
    }
    for (size_t i = 0; i < count; ++i) if (counts[i]) result[i] = sums[i] / counts[i];
    return result;
}

struct WorkerReading {
    std::wstring name;
    double rate = 0;
    int64_t idleSeconds = 0;
    bool stalled = false, newAlert = false;
};

class Workers {
    struct Previous { uint64_t hashes; int64_t lastProgress; bool alerted; };
    std::vector<Previous> previous;
    int64_t lastTime = 0;
public:
    void reset() { previous.clear(); lastTime = 0; }
    std::vector<WorkerReading> observe(const std::vector<uint64_t>& cpu, bool useGpu,
                                       uint64_t gpu, int64_t seconds) {
        std::vector<uint64_t> totals = cpu;
        if (useGpu) totals.push_back(gpu);
        std::vector<WorkerReading> readings;
        if (previous.size() != totals.size() || seconds <= lastTime) {
            previous.clear();
            for (auto value : totals) previous.push_back({value, seconds, false});
            lastTime = seconds;
            return readings;
        }
        double elapsed = static_cast<double>(seconds - lastTime);
        for (size_t i = 0; i < totals.size(); ++i) {
            auto& prev = previous[i];
            WorkerReading reading;
            reading.name = i < cpu.size() ? L"CPU worker " + std::to_wstring(i + 1) : L"GPU worker";
            if (totals[i] < prev.hashes) {
                prev.lastProgress = seconds;
                prev.alerted = false;
            } else if (totals[i] > prev.hashes) {
                reading.rate = (totals[i] - prev.hashes) / elapsed;
                prev.lastProgress = seconds;
                prev.alerted = false;
            }
            reading.idleSeconds = seconds - prev.lastProgress;
            reading.stalled = reading.idleSeconds >= 60;
            reading.newAlert = reading.stalled && !prev.alerted;
            if (reading.newAlert) prev.alerted = true;
            prev.hashes = totals[i];
            readings.push_back(reading);
        }
        lastTime = seconds;
        return readings;
    }
};

class Store {
    std::filesystem::path directory;
    std::vector<Sample> samples;
    std::string cleanedDay;
    HANDLE lock = INVALID_HANDLE_VALUE;
    static bool historyName(const std::string& name) {
        return name.size() == 20 && name.compare(0, 8, "history-") == 0 &&
            name.compare(16, 4, ".csv") == 0 &&
            std::all_of(name.begin() + 8, name.begin() + 16, [](char c) { return c >= '0' && c <= '9'; });
    }
    static void validateHeader(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::string line;
        if (!in || !std::getline(in, line)) throw std::runtime_error("Cannot read mining history: " + path.string());
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line != header) throw std::runtime_error("Unexpected mining history format: " + path.string());
    }
public:
    explicit Store(std::filesystem::path folder) : directory(std::move(folder)) {
        std::filesystem::create_directories(directory);
        auto lockPath = directory / L"history.lock";
        lock = CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
            OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN, nullptr);
        if (lock == INVALID_HANDLE_VALUE)
            throw std::runtime_error("Could not lock mining history; it may be in use by another instance (Windows error " +
                std::to_string(GetLastError()) + ")");
    }
    ~Store() { if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock); }
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;
    const std::filesystem::path& path() const { return directory; }
    const std::vector<Sample>& data() const { return samples; }

    void load(int64_t current) {
        std::filesystem::create_directories(directory);
        samples.clear();
        const std::string cutoff = day(std::max<int64_t>(0, current - retentionSeconds));
        for (const auto& entry : std::filesystem::directory_iterator(directory)) {
            std::string name = entry.path().filename().string();
            if (!historyName(name)) continue;
            if (entry.is_symlink() || !entry.is_regular_file())
                throw std::runtime_error("Unexpected mining history file type: " + entry.path().string());
            validateHeader(entry.path());
            bool expired = name.substr(8, 8) < cutoff;
            std::ifstream in(entry.path(), std::ios::binary);
            std::string line;
            std::getline(in, line);
            while (std::getline(in, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                Sample sample = parseRow(line);
                if (day(sample.time) != name.substr(8, 8))
                    throw std::runtime_error("Mining history date does not match its file");
                if (!expired && sample.time >= current - retentionSeconds) samples.push_back(sample);
            }
            if (in.bad()) throw std::runtime_error("Could not read all mining history: " + entry.path().string());
            in.close();
            if (expired && !std::filesystem::remove(entry.path()))
                throw std::runtime_error("Could not remove expired mining history: " + entry.path().string());
        }
        std::sort(samples.begin(), samples.end(), [](const Sample& a, const Sample& b) { return a.time < b.time; });
        cleanedDay = day(current);
    }

    void append(const Sample& sample) {
        if (day(sample.time) != cleanedDay) load(sample.time);
        auto path = directory / (L"history-" + std::wstring(cleanedDay.begin(), cleanedDay.end()) + L".csv");
        bool exists = std::filesystem::exists(path);
        if (exists) validateHeader(path);
        std::ofstream out(path, std::ios::binary | std::ios::app);
        if (!out) throw std::runtime_error("Could not open mining history for writing: " + path.string());
        if (!exists) out << header << "\r\n";
        out << row(sample) << "\r\n";
        out.close();
        if (!out) throw std::runtime_error("Could not save mining history: " + path.string());
        samples.push_back(sample);
        samples.erase(std::remove_if(samples.begin(), samples.end(), [&](const Sample& item) {
            return item.time < sample.time - retentionSeconds;
        }), samples.end());
    }

    void exportCsv(const std::filesystem::path& path, int64_t current) const {
        std::error_code error;
        auto parent = std::filesystem::weakly_canonical(path.parent_path(), error);
        if (error) throw std::runtime_error("Could not inspect export destination");
        auto source = std::filesystem::weakly_canonical(directory, error);
        if (error) throw std::runtime_error("Could not inspect mining history directory");
        if (parent == source) throw std::runtime_error("Choose a destination outside the mining history folder");
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("Could not open CSV export");
        out << header << "\r\n";
        for (const auto& sample : samples)
            if (sample.time >= current - retentionSeconds && sample.time <= current)
                out << row(sample) << "\r\n";
        out.close();
        if (!out) throw std::runtime_error("Could not complete CSV export");
    }
};
}
