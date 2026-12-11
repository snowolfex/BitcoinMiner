// Run with a dedicated scratch directory argument; no network or miner process is used.
#include "winning_history.h"
#include <cstdio>
#include <fstream>
#include <numeric>

using namespace winning_history;
static int failures = 0;
static void check(const char* label, bool ok) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok) ++failures;
}
static Header from_hex(const char* s) {
    Header result{};
    auto nibble = [](char c) -> unsigned { return c <= '9' ? unsigned(c - '0') : unsigned(c - 'a' + 10); };
    for (size_t i = 0; i < 80; ++i) result[i] = uint8_t(nibble(s[2*i]) * 16 + nibble(s[2*i+1]));
    return result;
}
static void write_file(const std::wstring& path, const std::vector<Header>& headers, bool truncated = false) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    for (const Header& h : headers) out.write(reinterpret_cast<const char*>(h.data()), 80);
    if (truncated) out.put('x');
    if (!out) throw std::runtime_error("Cannot write test fixture");
}
template<class F> static bool throws(F f) {
    try { f(); return false; } catch (const std::runtime_error&) { return true; }
}
template<class F> static bool throws_containing(F f, const char* text) {
    try { f(); return false; }
    catch (const std::runtime_error& e) { return std::string(e.what()).find(text) != std::string::npos; }
}
static void fixture_sql(const std::wstring& path, const char* sql) {
    HMODULE library = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library) throw std::runtime_error("Cannot load test SQLite");
    auto open = reinterpret_cast<decltype(&sqlite3_open16)>(GetProcAddress(library, "sqlite3_open16"));
    auto exec = reinterpret_cast<decltype(&sqlite3_exec)>(GetProcAddress(library, "sqlite3_exec"));
    auto close = reinterpret_cast<decltype(&sqlite3_close)>(GetProcAddress(library, "sqlite3_close"));
    sqlite3* database = nullptr;
    if (!open || !exec || !close || open(path.c_str(), &database) != SQLITE_OK ||
        exec(database, sql, nullptr, nullptr, nullptr) != SQLITE_OK) {
        if (database && close) close(database);
        FreeLibrary(library);
        throw std::runtime_error("Cannot mutate SQLite test fixture");
    }
    close(database);
    FreeLibrary(library);
}
static uint64_t file_size(const std::wstring& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error("Cannot inspect staging fixture");
    return uint64_t(in.tellg());
}
int wmain(int argc, wchar_t** argv) {
    if (argc != 2 && argc != 3) { std::printf("Expected dedicated test directory and optional live flag\n"); return 2; }
    const std::wstring dir(argv[1]);
    const std::wstring db = dir + L"\\winning-history-fixture.sqlite";
    const std::wstring file = dir + L"\\winning-history-fixture.headers";
    const std::wstring stage = dir + L"\\winning-history-fixture.stage";
    const std::wstring live_db = dir + L"\\winning-history-live.sqlite";
    const std::wstring live_file = dir + L"\\winning-history-live.headers";
    if (GetFileAttributesW(db.c_str()) != INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW(stage.c_str()) != INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW(live_db.c_str()) != INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW(live_file.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::printf("Refusing to overwrite an existing fixture\n");
        return 2;
    }
    const Header genesis = from_hex(
        "010000000000000000000000000000000000000000000000000000000000000000000000"
        "3ba3edfd7a7b12b27ac72c3e67768f617fc81bc3888a51323a9fb8aa4b1e5e4a"
        "29ab5f49ffff001d1dac2b7c");
    const Header block1 = from_hex(
        "010000006fe28c0ab6f1b372c1a6a246ae63f74f931e8365e15a089c68d6190000000000"
        "982051fd1e4ba744bbbe680e1fee14677ba1a3c3540bf7b1cdb606e857233e0e"
        "61bc6649ffff001d01e36299");
    const Header period_first = from_hex(
        "01000000e6bf7fd7f7790a63786faa878d0dc7fd8f2ff365732e45862c66075100000000"
        "700d342f65c7b6834dffb615358a1897016f0448913372190cbe3d27a4b53355"
        "b1512b4bffff001dbfb02519");
    const Header period_last = from_hex(
        "0100000049c1daab3b6536ff1b2633c3a316a6e06ec287676cdeec4ca7baae6b00000000"
        "ac10b36b8f354b3353207de15940a5edbc05bb8364af75b4b5409e7823f2b489"
        "23ec3a4bffff001dbd5fa412");
    const Header period_next = from_hex(
        "010000004b0360d834a330ec7833e30e1f523ee05a0793361e29a73421964f9800000000"
        "27b64a020af294e903feed93768705336a20090612a043f47af462a2f5e5b564"
        "f8ee3a4b6ad8001dd3a43707");
    const std::string genesis_hash = "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f";
    const std::string block1_hash = "00000000839a8e6886ab5951d76f411475428afc90947ee320161bbf18eb6048";
    try {
        check("genuine first difficulty adjustment",
              retarget(le32(period_last.data()+72), le32(period_first.data()+68),
                       le32(period_last.data()+68)) == le32(period_next.data()+72) &&
              le32(period_next.data()+72) == 0x1d00d86a);
        check("retarget bounds", retarget(0x1d00ffff, 10000000, 10000001) == 0x1c3fffc0 &&
              retarget(0x1d00ffff, 1, 20000000) == 0x1d00ffff);
        check("invalid compact targets rejected",
              throws([]{ compact_target(0x1d80ffff); }) &&
              throws([]{ compact_target(0x23010000); }) &&
              throws([]{ compact_target(0); }));
        {
            History history(db);
            check("new database empty", history.summary().rows == 0 && history.summary().height == -1);
            write_file(file, {genesis});
            uint64_t completed = 0;
            history.import_file(file, genesis_hash, nullptr,
                                [&](uint64_t current, uint64_t total) { if (current == total) completed = current; });
            check("genesis anchored and progress reported", history.summary().hash == genesis_hash && completed == 1);
            Summary manual = history.summary();
            check("manual snapshot provenance and timestamp", manual.source == "manual import" &&
                  manual.anchor_hash == genesis_hash && manual.anchor_observed_at == 0 && manual.updated_at > 0);
            write_file(file, {genesis, block1});
            history.import_file(file, block1_hash);
            Summary s = history.summary();
            auto recent = history.recent(5);
            check("incremental import and indexed recent query", s.rows == 2 && s.height == 1 &&
                  s.hash == block1_hash && recent.size() == 2 && recent[0].height == 1 &&
                  recent[0].hash == block1_hash && recent[0].previous_hash == genesis_hash &&
                  recent[0].nonce == le32(block1.data()+76) && recent[0].bits == 0x1d00ffff &&
                  recent[0].target == "00000000ffff0000000000000000000000000000000000000000000000000000" &&
                  recent[0].header == block1);
            check("height lookup returns exact record and rejects missing heights",
                  history.at_height(0).hash == genesis_hash && history.at_height(1).header == block1 &&
                  throws([&]{ history.at_height(2); }) && throws([&]{ history.at_height(UINT64_MAX); }));
            auto bins = history.nonce_bins(2, 8);
            check("recent nonce bins", bins.size() == 256 &&
                  std::accumulate(bins.begin(), bins.end(), uint64_t(0)) == 2 &&
                  bins[le32(block1.data()+76) >> 24] > 0);
            check("reject invalid bin widths", throws([&]{ history.nonce_bins(2, 0); }) &&
                  throws([&]{ history.nonce_bins(2, 17); }));
            write_file(file, {genesis, block1}, true);
            check("reject truncated input", throws([&]{ history.import_file(file, block1_hash); }));
            Header bad = block1;
            bad[4] ^= 1;
            write_file(file, {genesis, bad});
            check("reject broken link", throws([&]{ history.import_file(file, block1_hash); }));
            bad = block1;
            bad[76] ^= 1;
            write_file(file, {genesis, bad});
            check("reject invalid proof of work", throws([&]{ history.import_file(file, block1_hash); }));
            bad = block1;
            memcpy(bad.data() + 68, genesis.data() + 68, 4);
            write_file(file, {genesis, bad});
            check("reject timestamp equal to median time past",
                  throws_containing([&]{ history.import_file(file, block1_hash); }, "median time past"));
            write_file(file, {genesis});
            check("reject mismatched external anchor", throws([&]{ history.import_file(file, block1_hash); }));
            std::atomic_bool cancelled{true};
            check("cancelled HTTPS transfer makes no request", throws([&]{
                https_get_checked(L"example.invalid", L"/", 80, &cancelled);
            }));
            check("cancel import", throws([&]{ history.import_file(file, genesis_hash, &cancelled); }));
            check("failed operations preserve prior history", history.summary().hash == block1_hash &&
                  history.summary().rows == 2);
            // Explicitly trusting an earlier anchor is a rollback, not automatic
            // discovery of the best/current chain.
            history.import_file(file, genesis_hash);
            check("anchored replacement removes old tail atomically", history.summary().rows == 1 &&
                  history.summary().hash == genesis_hash);
            write_file(file, {genesis, block1});
            fixture_sql(db, "CREATE TRIGGER test_rollback BEFORE INSERT ON winning_headers "
                            "BEGIN SELECT RAISE(ROLLBACK,'forced primary failure'); END");
            check("rollback failure preserves both error messages",
                  throws_containing([&]{ history.import_file(file, block1_hash); }, "forced primary failure; rollback also failed"));
            fixture_sql(db, "DROP TRIGGER test_rollback");
            check("callback failure rolls back inserted records", throws([&]{
                history.import_file(file, block1_hash, nullptr,
                    [](uint64_t current, uint64_t) { if (current == 2) throw std::runtime_error("test interruption"); });
            }) && history.summary().rows == 1);
            history.import_file(file, block1_hash);
            int batch_requests = 0;
            auto fetch = [&](const std::wstring& host, const std::wstring& path, size_t) {
                if (host == L"blockstream.info") {
                    std::string answer = path == L"/api/blocks/tip/height" ? "1" :
                        path == L"/api/block-height/0" ? genesis_hash : block1_hash;
                    return std::vector<uint8_t>(answer.begin(), answer.end());
                }
                ++batch_requests;
                std::vector<uint8_t> batch(genesis.begin(), genesis.end());
                if (batch_requests > 1) batch.insert(batch.end(), block1.begin(), block1.end());
                return batch;
            };
            std::atomic_bool sync_cancel{false};
            check("sync cancellation retains partial staging but not partial commit",
                  throws([&] { history.sync_rest(stage, &sync_cancel,
                      [&](uint64_t current, uint64_t total) {
                          if (current == 1 && total == 2) sync_cancel = true;
                      }, fetch); }) && history.summary().hash == block1_hash && batch_requests == 1);
            sync_cancel = false;
            history.sync_rest(stage, &sync_cancel, {}, fetch);
            check("sync resumes staged download and validates imported anchor",
                  history.summary().rows == 2 && history.summary().hash == block1_hash && batch_requests == 2);
            Summary synced = history.summary();
            check("sync provenance distinguishes externally anchored snapshot", synced.anchor_hash == block1_hash &&
                  synced.anchor_observed_at > 0 && synced.updated_at >= synced.anchor_observed_at &&
                  synced.source == "bitcoin-rest.bitcoin.ninja; anchor blockstream.info");
            auto bad_fetch = [&](const std::wstring& host, const std::wstring& path, size_t) {
                if (host == L"blockstream.info") {
                    std::string answer = path == L"/api/blocks/tip/height" ? "1" : genesis_hash;
                    return std::vector<uint8_t>(answer.begin(), answer.end());
                }
                return std::vector<uint8_t>();
            };
            check("sync refuses explorer disagreement", throws([&] { history.sync_rest(stage, nullptr, {}, bad_fetch); }) &&
                  history.summary().hash == block1_hash);
            check("sync refuses database as staging path", throws([&] { history.sync_rest(db, nullptr, {}, fetch); }));
            write_file(file, {genesis});
            history.import_file(file, genesis_hash);
            bad = block1;
            bad[76] ^= 1;
            write_file(stage, {genesis, block1, bad, bad, bad, bad, bad, bad});
            unsigned height_probes = 0;
            auto fork_fetch = [&](const std::wstring& host, const std::wstring& path, size_t) {
                if (host != L"blockstream.info") return std::vector<uint8_t>();
                std::string answer;
                if (path == L"/api/blocks/tip/height") answer = "7";
                else {
                    ++height_probes;
                    answer = path == L"/api/block-height/0" ? genesis_hash :
                        path == L"/api/block-height/1" ? block1_hash : std::string(64, '0');
                }
                return std::vector<uint8_t>(answer.begin(), answer.end());
            };
            check("fork search rewinds staging to common ancestor without touching database",
                  throws([&]{ history.sync_rest(stage, nullptr, {}, fork_fetch); }) &&
                  file_size(stage) == 160 && history.summary().hash == genesis_hash &&
                  height_probes <= 7);
            write_file(stage, {genesis, bad});
            unsigned tip_checks = 0;
            auto changing = [&](const std::wstring& host, const std::wstring& path, size_t) {
                if (host != L"blockstream.info") return std::vector<uint8_t>();
                std::string answer;
                if (path == L"/api/blocks/tip/height") answer = "1";
                else if (path == L"/api/block-height/0") answer = genesis_hash;
                else answer = ++tip_checks == 1 ? block1_hash : genesis_hash;
                return std::vector<uint8_t>(answer.begin(), answer.end());
            };
            check("changing anchor refuses staging rewind",
                  throws_containing([&]{ history.sync_rest(stage, nullptr, {}, changing); }, "tip changed") &&
                  file_size(stage) == 160 && history.summary().hash == genesis_hash);
            sync_cancel = false;
            check("reorg replacement remains uncommitted on cancellation",
                  throws([&]{ history.sync_rest(stage, &sync_cancel,
                    [&](uint64_t current, uint64_t total) {
                        if (current == total) sync_cancel = true;
                    }, fetch); }) && history.summary().hash == genesis_hash);
            sync_cancel = false;
            history.sync_rest(stage, &sync_cancel, {}, fetch);
            check("ordinary reorg automatically rewinds and resumes",
                  history.summary().hash == block1_hash && history.summary().rows == 2);
        }
        {
            History reopened(db);
            check("history persists across connections", reopened.summary().rows == 2 &&
                  reopened.summary().hash == block1_hash &&
                  reopened.summary().source == "bitcoin-rest.bitcoin.ninja; anchor blockstream.info" &&
                  reopened.summary().updated_at > 0 && reopened.summary().anchor_observed_at > 0);
            fixture_sql(db, "DELETE FROM winning_history_meta");
            check("queries reject missing provenance on an open database",
                  throws([&]{ reopened.recent(1); }) && throws([&]{ reopened.at_height(0); }));
        }
        check("nonempty database without provenance cannot be opened", throws([&]{ History invalid(db); }));
        if (argc == 3 && std::wstring(argv[2]) == L"live") {
            unsigned requests = 0;
            auto bounded = [&](const std::wstring& host, const std::wstring& path, size_t max_bytes) {
                if (host == L"blockstream.info" && path == L"/api/blocks/tip/height")
                    return std::vector<uint8_t>{'2','0','1','6'};
                if (host == L"bitcoin-rest.bitcoin.ninja") ++requests;
                return https_get(host, path, max_bytes);
            };
            History live(live_db);
            live.sync_rest(live_file, nullptr, {}, bounded);
            check("live REST sync through first retarget",
                  live.summary().rows == 2017 && live.summary().height == 2016 && requests == 2);
            std::string anchor = live.summary().hash;
            bool rejected_all = true;
            for (uint64_t at : {uint64_t(11), uint64_t(12), uint64_t(2016)}) {
                std::fstream f(live_file, std::ios::binary | std::ios::in | std::ios::out);
                std::array<uint32_t, 11> times{};
                Header h{};
                for (uint64_t i = 0; i < 11; ++i) {
                    f.seekg(std::streamoff((at - 11 + i) * 80));
                    f.read(reinterpret_cast<char*>(h.data()), 80);
                    times[size_t(i)] = le32(h.data() + 68);
                }
                f.seekg(std::streamoff(at * 80));
                f.read(reinterpret_cast<char*>(h.data()), 80);
                if (!f) throw std::runtime_error("Cannot read live median-time fixture");
                std::sort(times.begin(), times.end());
                Header original = h;
                uint32_t median = times[5];
                for (unsigned i = 0; i < 4; ++i) h[68 + i] = uint8_t(median >> (8 * i));
                f.seekp(std::streamoff(at * 80));
                f.write(reinterpret_cast<const char*>(h.data()), 80);
                f.close();
                if (!f) throw std::runtime_error("Cannot mutate live median-time fixture");
                bool rejected = throws_containing([&]{ live.import_file(live_file, anchor); }, "median time past");
                rejected_all = rejected_all && rejected;
                std::fstream restore(live_file, std::ios::binary | std::ios::in | std::ios::out);
                restore.seekp(std::streamoff(at * 80));
                restore.write(reinterpret_cast<const char*>(original.data()), 80);
                restore.close();
                if (!restore) throw std::runtime_error("Cannot restore live median-time fixture");
            }
            check("median-time boundary rejects genuine 11-header windows",
                  rejected_all && live.summary().rows == 2017 && live.summary().hash == anchor);
        }
    } catch (const std::exception& e) {
        std::printf("Unexpected error: %s\n", e.what());
        ++failures;
    }
    DeleteFileW(file.c_str());
    DeleteFileW(stage.c_str());
    DeleteFileW(live_file.c_str());
    DeleteFileW(live_db.c_str());
    DeleteFileW((live_db + L"-wal").c_str());
    DeleteFileW((live_db + L"-shm").c_str());
    DeleteFileW(db.c_str());
    DeleteFileW((db + L"-wal").c_str());
    DeleteFileW((db + L"-shm").c_str());
    return failures ? 1 : 0;
}
