#pragma once

// Bitcoin mainnet header history. The imported data is header-only, not full
// block/transaction validation. An explorer's tip is not a consensus proof.
#include "sha256.h"
#include <windows.h>
#include <winhttp.h>
#include <winsqlite/winsqlite3.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <ctime>
#include <exception>
#include <fstream>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include <algorithm>
#include <chrono>

#pragma comment(lib, "winhttp.lib")

namespace winning_history {
using Bytes32 = std::array<uint8_t, 32>;
using Header = std::array<uint8_t, 80>;

struct HeaderRecord {
    uint64_t height = 0;
    Header header{};
    std::string hash, previous_hash, target;
    uint32_t nonce = 0, bits = 0, timestamp = 0;
};
struct Summary {
    uint64_t rows = 0;
    int64_t height = -1;
    std::string hash;
    std::string source, anchor_hash;
    // Unix seconds UTC. Zero anchor_observed_at means the anchor's age is unknown.
    uint64_t anchor_observed_at = 0, updated_at = 0;
};
// Host, absolute path, maximum response bytes. Tests may supply a fake.
using Fetch = std::function<std::vector<uint8_t>(const std::wstring&, const std::wstring&, size_t)>;

inline std::vector<uint8_t> https_get_checked(const std::wstring& host, const std::wstring& path,
                                            size_t max_bytes, std::atomic_bool* cancel) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    auto check_transfer = [&] {
        if (cancel && cancel->load()) throw std::runtime_error("Header HTTPS transfer cancelled");
        if (std::chrono::steady_clock::now() >= deadline)
            throw std::runtime_error("Header HTTPS transfer exceeded 30-second deadline");
    };
    check_transfer();
    struct Handle {
        HINTERNET value = nullptr;
        ~Handle() { if (value) WinHttpCloseHandle(value); }
    };
    Handle session{WinHttpOpen(L"BitcoinMiner header history/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.value) throw std::runtime_error("Cannot initialize HTTPS for header sync");
    if (!WinHttpSetTimeouts(session.value, 5000, 5000, 5000, 5000))
        throw std::runtime_error("Cannot set HTTPS timeouts");
    Handle connection{WinHttpConnect(session.value, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection.value) throw std::runtime_error("Cannot connect for header sync");
    Handle request{WinHttpOpenRequest(connection.value, L"GET", path.c_str(), nullptr,
                                      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      WINHTTP_FLAG_SECURE)};
    if (!request.value) throw std::runtime_error("Cannot initialize header HTTPS request");
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)))
        throw std::runtime_error("Cannot pin header HTTPS source");
    check_transfer();
    if (!WinHttpSendRequest(request.value, L"Cache-Control: no-cache\r\n", static_cast<DWORD>(-1),
                                              WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr))
        throw std::runtime_error("HTTPS header request failed or timed out");
    check_transfer();
    DWORD status = 0, status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX))
        throw std::runtime_error("Cannot read header HTTPS status");
    if (status != 200) throw std::runtime_error("Header HTTPS source returned HTTP " + std::to_string(status));
    std::vector<uint8_t> body;
    for (;;) {
        check_transfer();
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.value, &available))
            throw std::runtime_error("HTTPS header response failed");
        if (!available) break;
        if (available > max_bytes - body.size())
            throw std::runtime_error("HTTPS header response exceeds limit");
        size_t old = body.size();
        body.resize(old + available);
        DWORD read = 0;
        if (!WinHttpReadData(request.value, body.data() + old, available, &read) || !read)
            throw std::runtime_error("HTTPS header response was truncated");
        body.resize(old + read);
    }
    check_transfer();
    return body;
}

inline std::vector<uint8_t> https_get(const std::wstring& host, const std::wstring& path, size_t max_bytes) {
    return https_get_checked(host, path, max_bytes, nullptr);
}

inline uint32_t le32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline std::string display(const uint8_t* little, size_t n) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(n * 2);
    for (size_t i = n; i; --i) {
        uint8_t b = little[i - 1];
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 15]);
    }
    return out;
}
inline Bytes32 digest(const Header& header) {
    Bytes32 out{};
    sha256d80(header.data(), out.data());
    return out;
}
inline int compare(const Bytes32& a, const Bytes32& b) {
    for (size_t i = 32; i; --i)
        if (a[i - 1] != b[i - 1]) return a[i - 1] < b[i - 1] ? -1 : 1;
    return 0;
}
inline Bytes32 compact_target(uint32_t bits) {
    unsigned size = bits >> 24;
    uint32_t word = bits & 0x007fffffU;
    if (!word || (bits & 0x00800000U) ||
        size > 34 || (word > 0xff && size > 33) || (word > 0xffff && size > 32))
        throw std::runtime_error("Invalid compact target");
    Bytes32 out{};
    if (size <= 3) {
        word >>= 8 * (3 - size);
        for (unsigned i = 0; i < 3; ++i) out[i] = uint8_t(word >> (8 * i));
    } else {
        for (unsigned i = 0; i < 3; ++i) {
            unsigned pos = size - 3 + i;
            if (pos < 32) out[pos] = uint8_t(word >> (8 * i));
        }
    }
    if (std::all_of(out.begin(), out.end(), [](uint8_t b) { return b == 0; }))
        throw std::runtime_error("Zero compact target");
    return out;
}
inline uint32_t target_compact(const Bytes32& target) {
    unsigned size = 32;
    while (size && !target[size - 1]) --size;
    if (!size) return 0;
    uint32_t word = 0;
    if (size <= 3) {
        for (unsigned i = 0; i < size; ++i) word |= uint32_t(target[i]) << (8 * i);
        word <<= 8 * (3 - size);
    } else {
        for (unsigned i = 0; i < 3; ++i) word |= uint32_t(target[size - 3 + i]) << (8 * i);
    }
    if (word & 0x00800000U) { word >>= 8; ++size; }
    return (size << 24) | word;
}
inline uint32_t retarget(uint32_t previous_bits, uint32_t first_time, uint32_t last_time) {
    constexpr int64_t period = 14 * 24 * 60 * 60;
    int64_t elapsed = int64_t(last_time) - int64_t(first_time);
    elapsed = (std::max)(period / 4, (std::min)(period * 4, elapsed));
    Bytes32 old = compact_target(previous_bits);
    // Bitcoin's powLimit is small enough that this multiplication fits 256 bits.
    Bytes32 scaled{};
    uint64_t carry = 0;
    for (size_t i = 0; i < 32; ++i) {
        uint64_t value = uint64_t(old[i]) * uint64_t(elapsed) + carry;
        scaled[i] = uint8_t(value);
        carry = value >> 8;
    }
    if (carry) throw std::runtime_error("Retarget arithmetic overflow");
    uint64_t remainder = 0;
    for (size_t i = 32; i; --i) {
        uint64_t value = (remainder << 8) | scaled[i - 1];
        scaled[i - 1] = uint8_t(value / period);
        remainder = value % period;
    }
    const Bytes32 limit = compact_target(0x1d00ffff);
    if (compare(scaled, limit) > 0) scaled = limit;
    return target_compact(scaled);
}
inline HeaderRecord record(uint64_t height, const Header& h) {
    HeaderRecord r;
    r.height = height;
    r.header = h;
    r.hash = display(digest(h).data(), 32);
    r.previous_hash = display(h.data() + 4, 32);
    r.timestamp = le32(h.data() + 68);
    r.bits = le32(h.data() + 72);
    r.nonce = le32(h.data() + 76);
    Bytes32 target = compact_target(r.bits);
    r.target = display(target.data(), 32);
    return r;
}

class History {
    struct Api {
        HMODULE module = nullptr;
        decltype(&sqlite3_open16) open16 = nullptr;
        decltype(&sqlite3_close) close = nullptr;
        decltype(&sqlite3_exec) exec = nullptr;
        decltype(&sqlite3_free) free_mem = nullptr;
        decltype(&sqlite3_errmsg) errmsg = nullptr;
        decltype(&sqlite3_prepare_v2) prepare = nullptr;
        decltype(&sqlite3_finalize) finalize = nullptr;
        decltype(&sqlite3_step) step = nullptr;
        decltype(&sqlite3_reset) reset = nullptr;
        decltype(&sqlite3_clear_bindings) clear = nullptr;
        decltype(&sqlite3_bind_int64) bind_int64 = nullptr;
        decltype(&sqlite3_bind_blob) bind_blob = nullptr;
        decltype(&sqlite3_bind_text) bind_text = nullptr;
        decltype(&sqlite3_column_int64) column_int64 = nullptr;
        decltype(&sqlite3_column_blob) column_blob = nullptr;
        decltype(&sqlite3_column_text) column_text = nullptr;
        decltype(&sqlite3_column_bytes) column_bytes = nullptr;
        decltype(&sqlite3_busy_timeout) busy_timeout = nullptr;

        template<class T> void load(T& p, const char* name) {
            p = reinterpret_cast<T>(GetProcAddress(module, name));
            if (!p) throw std::runtime_error(std::string("winsqlite3.dll missing ") + name);
        }
        Api() {
            module = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!module) throw std::runtime_error("Windows system winsqlite3.dll is unavailable");
            try {
#define WH_LOAD(member, name) load(member, "sqlite3_" #name)
                WH_LOAD(open16, open16); WH_LOAD(close, close); WH_LOAD(exec, exec);
                WH_LOAD(free_mem, free); WH_LOAD(errmsg, errmsg); WH_LOAD(prepare, prepare_v2);
                WH_LOAD(finalize, finalize); WH_LOAD(step, step); WH_LOAD(reset, reset);
                WH_LOAD(clear, clear_bindings); WH_LOAD(bind_int64, bind_int64);
                WH_LOAD(bind_blob, bind_blob); WH_LOAD(bind_text, bind_text); WH_LOAD(column_int64, column_int64);
                WH_LOAD(column_blob, column_blob); WH_LOAD(column_bytes, column_bytes);
                WH_LOAD(column_text, column_text);
                WH_LOAD(busy_timeout, busy_timeout);
#undef WH_LOAD
            } catch (...) { FreeLibrary(module); module = nullptr; throw; }
        }
        ~Api() { if (module) FreeLibrary(module); }
    } api;
    sqlite3* db = nullptr;
    std::wstring database_path;

    [[noreturn]] void fail(const char* operation) const {
        throw std::runtime_error(std::string(operation) + ": " + (db ? api.errmsg(db) : "SQLite unavailable"));
    }
    void sql(const char* text) {
        char* error = nullptr;
        if (api.exec(db, text, nullptr, nullptr, &error) != SQLITE_OK) {
            std::string message = error ? error : api.errmsg(db);
            if (error) api.free_mem(error);
            throw std::runtime_error("History database: " + message);
        }
    }
    struct Statement {
        History& owner;
        sqlite3_stmt* value = nullptr;
        Statement(History& h, const char* sql) : owner(h) {
            if (owner.api.prepare(owner.db, sql, -1, &value, nullptr) != SQLITE_OK) owner.fail("Prepare");
        }
        ~Statement() { if (value) owner.api.finalize(value); }
        Statement(const Statement&) = delete;
        Statement& operator=(const Statement&) = delete;
    };
    void bind_number(Statement& s, int index, int64_t value) {
        if (api.bind_int64(s.value, index, value) != SQLITE_OK) fail("Bind integer");
    }
    Header column_header(Statement& s, int col) {
        const void* p = api.column_blob(s.value, col);
        if (!p || api.column_bytes(s.value, col) != 80)
            throw std::runtime_error("History database contains an invalid header");
        Header result{};
        memcpy(result.data(), p, 80);
        return result;
    }
    HeaderRecord verified_record(uint64_t height, const Header& h) {
        Bytes32 t = compact_target(le32(h.data() + 72));
        if (compare(digest(h), t) > 0 || compare(t, compact_target(0x1d00ffff)) > 0)
            throw std::runtime_error("History database contains an invalid proof of work");
        return record(height, h);
    }
public:
    explicit History(const std::wstring& db_path) {
        if (db_path.empty()) throw std::runtime_error("History database path is empty");
        database_path = db_path;
        if (api.open16(db_path.c_str(), &db) != SQLITE_OK) {
            std::string message = db ? api.errmsg(db) : "cannot open SQLite database";
            if (db) api.close(db);
            db = nullptr;
            throw std::runtime_error("History database: " + message);
        }
        try {
            if (api.busy_timeout(db, 5000) != SQLITE_OK) fail("Set busy timeout");
            sql("PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;"
                "CREATE TABLE IF NOT EXISTS winning_headers("
                "height INTEGER PRIMARY KEY CHECK(height>=0),"
                "header BLOB NOT NULL CHECK(length(header)=80));"
                "CREATE TABLE IF NOT EXISTS winning_history_meta("
                "id INTEGER PRIMARY KEY CHECK(id=1), source TEXT NOT NULL, anchor_hash TEXT NOT NULL,"
                "anchor_height INTEGER NOT NULL, anchor_observed_at INTEGER NOT NULL, updated_at INTEGER NOT NULL);");
            summary();
        } catch (...) { api.close(db); db = nullptr; throw; }
    }
    ~History() { if (db) api.close(db); }
    History(const History&) = delete;
    History& operator=(const History&) = delete;

    Summary summary() {
        Statement s(*this, "SELECT count(*), max(height) FROM winning_headers");
        if (api.step(s.value) != SQLITE_ROW) fail("Read history summary");
        Summary out;
        out.rows = uint64_t(api.column_int64(s.value, 0));
        if (out.rows) {
            out.height = api.column_int64(s.value, 1);
            if (out.height < 0 || uint64_t(out.height) + 1 != out.rows)
                throw std::runtime_error("History database contains a height gap");
            Statement tip(*this, "SELECT header FROM winning_headers WHERE height=?");
            bind_number(tip, 1, out.height);
            if (api.step(tip.value) != SQLITE_ROW) fail("Read history tip");
            out.hash = display(digest(column_header(tip, 0)).data(), 32);
        }
        Statement meta(*this, "SELECT source,anchor_hash,anchor_height,anchor_observed_at,updated_at"
                              " FROM winning_history_meta WHERE id=1");
        int rc = api.step(meta.value);
        if (rc == SQLITE_ROW) {
            const unsigned char* source = api.column_text(meta.value, 0);
            const unsigned char* anchor = api.column_text(meta.value, 1);
            int64_t anchor_height = api.column_int64(meta.value, 2);
            int64_t observed = api.column_int64(meta.value, 3), updated = api.column_int64(meta.value, 4);
            if (!source || !anchor || observed < 0 || updated <= 0 ||
                !out.rows || anchor_height != out.height)
                throw std::runtime_error("History database contains invalid provenance");
            out.source = reinterpret_cast<const char*>(source);
            out.anchor_hash = reinterpret_cast<const char*>(anchor);
            if (out.source.empty() || out.anchor_hash != out.hash)
                throw std::runtime_error("History database anchor does not match the stored tip");
            out.anchor_observed_at = uint64_t(observed);
            out.updated_at = uint64_t(updated);
        } else if (rc != SQLITE_DONE) fail("Read history provenance");
        else if (out.rows) throw std::runtime_error("Nonempty history database has no provenance");
        return out;
    }
    HeaderRecord at_height(uint64_t height) {
        if (height > uint64_t((std::numeric_limits<int64_t>::max)()))
            throw std::runtime_error("Requested history height is out of range");
        summary();
        Statement s(*this, "SELECT header FROM winning_headers WHERE height=?");
        bind_number(s, 1, int64_t(height));
        int rc = api.step(s.value);
        if (rc == SQLITE_DONE) throw std::runtime_error("Requested history height is not present");
        if (rc != SQLITE_ROW) fail("Read header by height");
        return verified_record(height, column_header(s, 0));
    }
    std::vector<HeaderRecord> recent(size_t limit) {
        if (limit > 1000000) throw std::runtime_error("Recent history limit is too large");
        summary();
        Statement s(*this, "SELECT height,header FROM winning_headers ORDER BY height DESC LIMIT ?");
        bind_number(s, 1, static_cast<int64_t>(limit));
        std::vector<HeaderRecord> result;
        for (;;) {
            int rc = api.step(s.value);
            if (rc == SQLITE_DONE) break;
            if (rc != SQLITE_ROW) fail("Read recent history");
            int64_t height = api.column_int64(s.value, 0);
            if (height < 0) throw std::runtime_error("History database has a negative height");
            Header h = column_header(s, 1);
            result.push_back(verified_record(uint64_t(height), h));
        }
        return result;
    }
    // Bins index the most significant prefix_bits of each 32-bit nonce.
    std::vector<uint64_t> nonce_bins(size_t limit, unsigned prefix_bits) {
        if (prefix_bits == 0 || prefix_bits > 16)
            throw std::runtime_error("Nonce prefix width must be 1..16");
        std::vector<uint64_t> bins(size_t(1) << prefix_bits);
        for (const auto& r : recent(limit)) ++bins[r.nonce >> (32 - prefix_bits)];
        return bins;
    }

    // Resumable download uses Bitcoin Core REST batches (up to 2000 headers)
    // from bitcoin-rest.bitcoin.ninja and pins the result to Blockstream's
    // height/hash. The two services may be stale or disagree; fail closed.
    // On a reorg the caller-owned staging cache is rewound to a common ancestor;
    // the database remains unchanged until the replacement fully validates.
    // Call on a worker; cancellation is checked between requests and records.
    // Network operations have 5-second per-operation timeouts, not instant cancellation.
    void sync_rest(const std::wstring& stage_path, std::atomic_bool* cancel = nullptr,
                   std::function<void(uint64_t, uint64_t)> progress = {},
                   Fetch fetch = {}) {
        if (stage_path.empty()) throw std::runtime_error("A header staging path is required");
        if (!fetch) fetch = [cancel](const std::wstring& host, const std::wstring& path, size_t limit) {
            return https_get_checked(host, path, limit, cancel);
        };
        auto full_path = [](const std::wstring& path) {
            DWORD length = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
            if (!length) throw std::runtime_error("Invalid history path");
            std::vector<wchar_t> text(length);
            DWORD used = GetFullPathNameW(path.c_str(), length, text.data(), nullptr);
            if (!used || used >= length) throw std::runtime_error("Invalid history path");
            return std::wstring(text.data(), used);
        };
        if (_wcsicmp(full_path(stage_path).c_str(), full_path(database_path).c_str()) == 0)
            throw std::runtime_error("Staging file must not be the history database");
        auto stopped = [&]() {
            if (cancel && cancel->load()) throw std::runtime_error("Header sync cancelled");
        };
        auto text = [](const std::vector<uint8_t>& body) {
            std::string value(body.begin(), body.end());
            while (!value.empty() && (value.back() == '\n' || value.back() == '\r')) value.pop_back();
            return value;
        };
        stopped();
        std::string height_text = text(fetch(L"blockstream.info", L"/api/blocks/tip/height", 32));
        if (height_text.empty() || height_text.size() > 8 ||
            !std::all_of(height_text.begin(), height_text.end(), [](char c) { return c >= '0' && c <= '9'; }))
            throw std::runtime_error("Explorer returned an invalid tip height");
        uint64_t height = 0;
        for (char c : height_text) height = height * 10 + unsigned(c - '0');
        // Bound both resource consumption and accidental testnet/malformed data.
        if (height > 10000000) throw std::runtime_error("Explorer tip height exceeds sync limit");
        uint64_t total = height + 1;
        stopped();
        auto height_hash = [&](uint64_t at) {
            stopped();
            std::string value = text(fetch(L"blockstream.info",
                L"/api/block-height/" + std::to_wstring(at), 80));
            if (value.size() != 64 || !std::all_of(value.begin(), value.end(), [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            })) throw std::runtime_error("Explorer returned an invalid height hash");
            return value;
        };
        std::string anchor = height_hash(height);
        std::time_t observed = std::time(nullptr);
        if (observed <= 0) throw std::runtime_error("System clock is unavailable");
        if (summary().rows > total)
            throw std::runtime_error("Explorer tip is behind the stored snapshot; refusing to discard history");
        DWORD attr = GetFileAttributesW(stage_path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) {
            HANDLE created = CreateFileW(stage_path.c_str(), GENERIC_WRITE, 0, nullptr,
                                         CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (created == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot create header staging file");
            CloseHandle(created);
        } else if (attr & FILE_ATTRIBUTE_DIRECTORY) {
            throw std::runtime_error("Header staging path is a directory");
        }
        std::fstream stage(stage_path, std::ios::binary | std::ios::in | std::ios::out);
        if (!stage) throw std::runtime_error("Cannot open header staging file");
        stage.seekg(0, std::ios::end);
        std::streamoff bytes = stage.tellg();
        if (bytes < 0 || bytes % 80)
            throw std::runtime_error("Header staging file is truncated");
        uint64_t have = uint64_t(bytes / 80);
        Header last{};
        const std::string genesis_hash = "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f";
        if (have) {
            Header first{};
            stage.seekg(0);
            if (!stage.read(reinterpret_cast<char*>(first.data()), 80) ||
                display(digest(first).data(), 32) != genesis_hash)
                throw std::runtime_error("Header staging file has the wrong genesis");
            auto staged_header = [&](uint64_t at) {
                Header h{};
                stage.clear();
                stage.seekg(std::streamoff(at * 80));
                if (!stage.read(reinterpret_cast<char*>(h.data()), 80))
                    throw std::runtime_error("Cannot read staged header");
                return h;
            };
            uint64_t probe = (std::min)(have - 1, height);
            Header candidate = staged_header(probe);
            std::string staged_hash = display(digest(candidate).data(), 32);
            std::string chain_hash = probe == height ? anchor : height_hash(probe);
            uint64_t keep = probe + 1;
            if (staged_hash != chain_hash) {
                if (height_hash(0) != genesis_hash)
                    throw std::runtime_error("Explorer does not report Bitcoin mainnet genesis");
                uint64_t low = 0, high = probe;
                while (low + 1 < high) {
                    uint64_t middle = low + (high - low) / 2;
                    Header h = staged_header(middle);
                    if (display(digest(h).data(), 32) == height_hash(middle)) low = middle;
                    else high = middle;
                }
                keep = low + 1;
            }
            if (keep < have) {
                if (height_hash(height) != anchor)
                    throw std::runtime_error("Explorer tip changed during reorg detection; retry sync");
                stopped();
                stage.close();
                HANDLE handle = CreateFileW(stage_path.c_str(), GENERIC_WRITE, 0, nullptr,
                                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot open staging file for reorg rewind");
                LARGE_INTEGER position{};
                position.QuadPart = LONGLONG(keep * 80);
                bool ok = SetFilePointerEx(handle, position, nullptr, FILE_BEGIN) &&
                          SetEndOfFile(handle) && FlushFileBuffers(handle);
                CloseHandle(handle);
                if (!ok) throw std::runtime_error("Cannot rewind header staging file");
                have = keep;
                stage.open(stage_path, std::ios::binary | std::ios::in | std::ios::out);
                if (!stage) throw std::runtime_error("Cannot reopen header staging file");
            }
            stage.clear();
            stage.seekg(std::streamoff((have - 1) * 80));
            if (!stage.read(reinterpret_cast<char*>(last.data()), 80))
                throw std::runtime_error("Cannot read staged tip");
        }
        const Bytes32 pow_limit = compact_target(0x1d00ffff);
        while (have < total) {
            stopped();
            std::string start = have ? display(digest(last).data(), 32) : genesis_hash;
            uint64_t requested = (std::min)(uint64_t(2000), total - have + (have ? 1 : 0));
            std::wstring path = L"/rest/headers/" + std::to_wstring(requested) + L"/" +
                                std::wstring(start.begin(), start.end()) + L".bin";
            std::vector<uint8_t> batch = fetch(L"bitcoin-rest.bitcoin.ninja", path, size_t(requested * 80));
            if (batch.empty() || batch.size() % 80 || batch.size() > requested * 80)
                throw std::runtime_error("Header source returned an invalid or stale batch; retry sync");
            size_t n = batch.size() / 80, offset = 0;
            if (have) {
                if (!std::equal(last.begin(), last.end(), batch.begin()) || n < 2)
                    throw std::runtime_error("Header source no longer recognizes the staged tip; retry sync");
                offset = 1;
            }
            std::vector<Header> verified;
            for (size_t i = offset; i < n; ++i) {
                stopped();
                Header h{};
                memcpy(h.data(), batch.data() + i * 80, 80);
                Bytes32 hash = digest(h), target = compact_target(le32(h.data() + 72));
                Bytes32 prior = digest(last);
                if ((!have && display(hash.data(), 32) != genesis_hash) ||
                    (have && !std::equal(prior.begin(), prior.end(), h.begin() + 4)))
                    throw std::runtime_error("Header source returned a broken chain");
                if (compare(target, pow_limit) > 0 || compare(hash, target) > 0)
                    throw std::runtime_error("Header source returned invalid proof of work");
                verified.push_back(h);
                last = h;
                ++have;
            }
            stage.clear();
            stage.seekp(0, std::ios::end);
            for (const Header& h : verified) stage.write(reinterpret_cast<const char*>(h.data()), 80);
            stage.flush();
            if (!stage) throw std::runtime_error("Cannot write header staging file");
            if (progress) progress(have, total);
        }
        stage.close();
        if (display(digest(last).data(), 32) != anchor)
            throw std::runtime_error("Header source disagrees with the explorer tip; staging retained and database unchanged");
        stopped();
        import_impl(stage_path, anchor, cancel, progress,
                    "bitcoin-rest.bitcoin.ninja; anchor blockstream.info", uint64_t(observed));
    }

    // raw_path contains exactly 80 bytes per block starting at genesis. The
    // independently obtained expected_tip_hash is lowercase display-order hex.
    // Re-import resumes by skipping matching stored rows; a fork is replaced
    // atomically only after the entire candidate validates and matches its tip.
    // Cancellation rolls back all changes from this call. One History instance
    // must not be used concurrently; use another connection for UI queries.
    void import_file(const std::wstring& raw_path, const std::string& expected_tip_hash,
                     std::atomic_bool* cancel = nullptr,
                     std::function<void(uint64_t, uint64_t)> progress = {}) {
        import_impl(raw_path, expected_tip_hash, cancel, progress, "manual import", 0);
    }
private:
    void import_impl(const std::wstring& raw_path, const std::string& expected_tip_hash,
                     std::atomic_bool* cancel, const std::function<void(uint64_t, uint64_t)>& progress,
                     const std::string& source, uint64_t anchor_observed_at) {
        if (expected_tip_hash.size() != 64 ||
            !std::all_of(expected_tip_hash.begin(), expected_tip_hash.end(), [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            })) throw std::runtime_error("A trusted lowercase 64-digit tip hash is required");
        std::ifstream input(raw_path, std::ios::binary | std::ios::ate);
        if (!input) throw std::runtime_error("Cannot open raw header file");
        std::streamoff bytes = input.tellg();
        if (bytes <= 0 || bytes % 80 != 0)
            throw std::runtime_error("Header file is empty or truncated");
        uint64_t count = uint64_t(bytes / 80);
        if (count > uint64_t((std::numeric_limits<int64_t>::max)()))
            throw std::runtime_error("Header file is too large");
        input.seekg(0);
        sql("BEGIN IMMEDIATE");
        try {
            Statement existing(*this, "SELECT header FROM winning_headers WHERE height=?");
            Statement insert(*this, "INSERT INTO winning_headers(height,header) VALUES(?,?)");
            Bytes32 previous{};
            uint32_t previous_bits = 0, first_time = 0, previous_time = 0;
            std::array<uint32_t, 11> previous_times{};
            bool replacing = false;
            const Bytes32 pow_limit = compact_target(0x1d00ffff);
            for (uint64_t height = 0; height < count; ++height) {
                if (cancel && cancel->load()) throw std::runtime_error("Header import cancelled");
                Header h{};
                if (!input.read(reinterpret_cast<char*>(h.data()), 80))
                    throw std::runtime_error("Header file changed or was truncated during import");
                Bytes32 hash = digest(h);
                if (height == 0) {
                    if (display(hash.data(), 32) != "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f")
                        throw std::runtime_error("Header file does not start with Bitcoin mainnet genesis");
                } else if (!std::equal(previous.begin(), previous.end(), h.begin() + 4)) {
                    throw std::runtime_error("Header chain has a broken previous-hash link");
                }
                uint32_t bits = le32(h.data() + 72), time = le32(h.data() + 68);
                if (height) {
                    size_t n = size_t((std::min)(height, uint64_t(11)));
                    std::array<uint32_t, 11> sorted = previous_times;
                    std::sort(sorted.begin(), sorted.begin() + n);
                    if (time <= sorted[n / 2])
                        throw std::runtime_error("Header timestamp does not exceed median time past");
                }
                Bytes32 target = compact_target(bits);
                if (compare(target, pow_limit) > 0 || compare(hash, target) > 0)
                    throw std::runtime_error("Header proof of work is invalid");
                uint32_t expected = height == 0 ? 0x1d00ffff :
                    height % 2016 ? previous_bits : retarget(previous_bits, first_time, previous_time);
                if (bits != expected) throw std::runtime_error("Header difficulty does not match mainnet rules");
                if (height % 2016 == 0) first_time = time;
                previous_times[size_t(height % 11)] = time;
                previous = hash; previous_bits = bits; previous_time = time;
                if (!replacing) {
                    bind_number(existing, 1, int64_t(height));
                    int rc = api.step(existing.value);
                    if (rc == SQLITE_ROW) {
                        Header old = column_header(existing, 0);
                        replacing = old != h;
                    } else if (rc == SQLITE_DONE) {
                        replacing = true;
                    } else fail("Read stored header");
                    if (api.reset(existing.value) != SQLITE_OK || api.clear(existing.value) != SQLITE_OK)
                        fail("Reset stored header query");
                    if (replacing) {
                        Statement remove(*this, "DELETE FROM winning_headers WHERE height>=?");
                        bind_number(remove, 1, int64_t(height));
                        if (api.step(remove.value) != SQLITE_DONE) fail("Remove old fork");
                    }
                }
                if (replacing) {
                    bind_number(insert, 1, int64_t(height));
                    if (api.bind_blob(insert.value, 2, h.data(), 80, SQLITE_TRANSIENT) != SQLITE_OK)
                        fail("Bind header");
                    if (api.step(insert.value) != SQLITE_DONE) fail("Insert header");
                    if (api.reset(insert.value) != SQLITE_OK || api.clear(insert.value) != SQLITE_OK)
                        fail("Reset header insert");
                }
                if (progress && (height % 1024 == 0 || height + 1 == count)) progress(height + 1, count);
            }
            if (display(previous.data(), 32) != expected_tip_hash)
                throw std::runtime_error("Header file tip does not match the supplied anchor");
            if (input.peek() != std::char_traits<char>::eof())
                throw std::runtime_error("Header file grew during import");
            if (cancel && cancel->load()) throw std::runtime_error("Header import cancelled");
            Statement remove_tail(*this, "DELETE FROM winning_headers WHERE height>=?");
            bind_number(remove_tail, 1, int64_t(count));
            if (api.step(remove_tail.value) != SQLITE_DONE) fail("Remove stale history tail");
            std::time_t updated = std::time(nullptr);
            if (updated <= 0) throw std::runtime_error("System clock is unavailable");
            Statement meta(*this, "INSERT OR REPLACE INTO winning_history_meta"
                "(id,source,anchor_hash,anchor_height,anchor_observed_at,updated_at) VALUES(1,?,?,?,?,?)");
            if (api.bind_text(meta.value, 1, source.c_str(), int(source.size()), SQLITE_TRANSIENT) != SQLITE_OK ||
                api.bind_text(meta.value, 2, expected_tip_hash.c_str(), int(expected_tip_hash.size()), SQLITE_TRANSIENT) != SQLITE_OK)
                fail("Bind provenance");
            bind_number(meta, 3, int64_t(count - 1));
            bind_number(meta, 4, int64_t(anchor_observed_at));
            bind_number(meta, 5, int64_t(updated));
            if (api.step(meta.value) != SQLITE_DONE) fail("Write history provenance");
            sql("COMMIT");
        } catch (...) {
            std::exception_ptr primary = std::current_exception();
            try {
                sql("ROLLBACK");
            } catch (...) {
                std::exception_ptr rollback = std::current_exception();
                auto message = [](std::exception_ptr error) {
                    try { std::rethrow_exception(error); }
                    catch (const std::exception& e) { return std::string(e.what()); }
                    catch (...) { return std::string("non-standard exception"); }
                };
                throw std::runtime_error("History import failed: " + message(primary) +
                                         "; rollback also failed: " + message(rollback));
            }
            std::rethrow_exception(primary);
        }
    }
};
}
