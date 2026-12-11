#include "monitor_history.h"
#include <cstdio>

static int failures = 0;
static void check(const char* label, bool result) {
    std::printf("[%s] %s\n", result ? "PASS" : "FAIL", label);
    if (!result) ++failures;
}

int main() {
    using namespace monitor_history;
    wchar_t temporary[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, temporary)) return 1;
    auto directory = std::filesystem::path(temporary) /
        (L"bitcoin-monitor-test-" + std::to_wstring(GetCurrentProcessId()));
    if (!std::filesystem::create_directory(directory)) return 1;
    const int64_t current = 1750000000;
    try {
        Sample first{current - 60, 100, 50, 2, 4, 1, 2, 0};
        Sample second{current, 200, 30, 2, 5, 1, 0, 1};
        {
            Store history(directory);
            history.load(current);
            history.append(first);
            history.append(second);
            bool locked = false;
            try { Store competing(directory); } catch (const std::exception&) { locked = true; }
            check("another instance cannot write the same history", locked);
        }
        {
            Store history(directory);
            history.load(current);
            check("samples survive reload", history.data().size() == 2 &&
                history.data()[0].cpuRate == 100 && history.data()[1].candidates == 1);
            auto graph = buckets(history.data(), current, 3600, 60);
            check("history buckets preserve values and gaps", graph.size() == 60 &&
                graph[58] == 150 && graph[59] == 230 && std::isnan(graph[57]));
            bool blocked = false;
            try { history.exportCsv(directory / L"export.csv", current); }
            catch (const std::exception&) { blocked = true; }
            check("export cannot overwrite stored history", blocked);
            auto exportPath = directory.parent_path() / (directory.filename().wstring() + L".csv");
            history.exportCsv(exportPath, current);
            std::ifstream exported(exportPath, std::ios::binary);
            std::string csv((std::istreambuf_iterator<char>(exported)), std::istreambuf_iterator<char>());
            check("CSV export contains the expected header and sample values",
                csv == std::string(header) + "\r\n" + row(first) + "\r\n" + row(second) + "\r\n");
            history.load(current + retentionSeconds);
            check("30-day cutoff includes exact boundary only", history.data().size() == 1 &&
                history.data()[0].time == current);
            history.load(current + retentionSeconds + 86400);
            auto date = day(current);
            check("expired daily history is pruned", history.data().empty() &&
                !std::filesystem::exists(directory / (L"history-" +
                    std::wstring(date.begin(), date.end()) + L".csv")));
            auto old = day(current - 32 * 86400);
            auto corrupt = directory / (L"history-" + std::wstring(old.begin(), old.end()) + L".csv");
            {
                std::ofstream out(corrupt, std::ios::binary);
                out << header << "\r\nbad row\r\n";
            }
            bool reported = false;
            try { history.load(current); } catch (const std::exception&) { reported = true; }
            check("corrupt expired files are reported and not deleted",
                reported && std::filesystem::exists(corrupt));
            std::filesystem::remove(corrupt);
        }
        bool bad = false;
        try { parseRow(row(first) + ","); } catch (const std::exception&) { bad = true; }
        check("malformed rows are rejected", bad);
        Workers workers;
        workers.observe({10}, true, 20, 100);
        auto progress = workers.observe({110}, true, 20, 110);
        auto stalled = workers.observe({110}, true, 20, 170);
        auto repeated = workers.observe({110}, true, 20, 171);
        auto recovered = workers.observe({120}, true, 21, 172);
        auto stalledAgain = workers.observe({120}, true, 21, 232);
        check("worker rates and one-shot stall alerts recover correctly",
            progress.size() == 2 && progress[0].rate == 10 && stalled[0].newAlert &&
            stalled[1].newAlert && !repeated[0].newAlert && !recovered[0].stalled &&
            stalledAgain[0].newAlert);
    } catch (const std::exception& error) {
        std::printf("[FAIL] unexpected exception: %s\n", error.what());
        ++failures;
    }
    auto exportPath = directory.parent_path() / (directory.filename().wstring() + L".csv");
    std::filesystem::remove(exportPath);
    std::filesystem::remove(directory / L"history.lock");
    if (!std::filesystem::remove(directory))
        std::printf("[INFO] Test history remains at %ls\n", directory.c_str());
    return failures ? 1 : 0;
}
