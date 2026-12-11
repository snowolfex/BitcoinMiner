#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "stratum.h"
#include <chrono>
#include <functional>
#include <memory>

namespace solver_process {

struct Options {
    // Supply an absolute python.exe path in production; no shell is invoked.
    std::wstring executable;
    std::wstring script = L"sha256d_solver.py";
    unsigned solverTimeoutMs = 1000;
    unsigned wallTimeoutMs = 5000;
    size_t outputLimit = 65536; // Combined stdout and stderr, maximum 64 KiB.
};

struct Result {
    // sat, unsat, unknown, cancelled, timeout, or error.
    std::string status = "error";
    std::string reason;
    uint32_t nonce = 0; // Meaningful only for sat.
    stratum::Hash hash{};
    DWORD processId = 0; // Zero if no child was created.
    DWORD exitCode = STILL_ACTIVE;
    std::string standardError;
};

namespace detail {
struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

struct Child : Handle {
    void stop() {
        if (!value) return;
        DWORD status = WaitForSingleObject(value, 0);
        if (status == WAIT_TIMEOUT) {
            if (!TerminateProcess(value, ERROR_CANCELLED)) {
                DWORD error = GetLastError();
                if (WaitForSingleObject(value, 0) != WAIT_OBJECT_0)
                    throw std::runtime_error("Could not terminate solver child: Win32 " +
                                             std::to_string(error));
            }
            status = WaitForSingleObject(value, 5000);
        }
        if (status != WAIT_OBJECT_0)
            throw std::runtime_error("Could not confirm solver child termination");
    }
    ~Child() {
        if (value && WaitForSingleObject(value, 0) == WAIT_TIMEOUT) {
            TerminateProcess(value, ERROR_CANCELLED);
            WaitForSingleObject(value, 5000);
        }
    }
};

inline std::wstring quote(const std::wstring& argument) {
    if (argument.find(L'\0') != std::wstring::npos)
        throw std::runtime_error("NUL in subprocess argument");
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : argument) {
        if (c == L'\\') { ++slashes; continue; }
        out.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        out += c;
        slashes = 0;
    }
    out.append(2 * slashes, L'\\');
    return out + L"\"";
}

inline std::string hex(const uint8_t* bytes, size_t count) {
    const char* digits = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < count; ++i) {
        out += digits[bytes[i] >> 4];
        out += digits[bytes[i] & 15];
    }
    return out;
}

inline std::wstring wide(const std::string& value) {
    return std::wstring(value.begin(), value.end());
}

inline void wincheck(BOOL ok, const char* operation) {
    if (!ok) throw std::runtime_error(std::string(operation) + " failed: Win32 " +
                                     std::to_string(GetLastError()));
}

inline void pipe(Handle& read, Handle& write) {
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    wincheck(CreatePipe(&read.value, &write.value, &security, 0), "CreatePipe");
    wincheck(SetHandleInformation(read.value, HANDLE_FLAG_INHERIT, 0), "SetHandleInformation");
}

// Each poll reads a bounded chunk so a continuously writing child cannot
// prevent deadline/cancellation checks.
inline void drain(HANDLE pipe, std::string& out, size_t& total, size_t limit) {
    DWORD available = 0;
    if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) {
        if (GetLastError() == ERROR_BROKEN_PIPE) return;
        wincheck(FALSE, "PeekNamedPipe");
    }
    if (!available) return;
    char buffer[4096];
    DWORD read = 0;
    DWORD count = (std::min)(available, static_cast<DWORD>(sizeof(buffer)));
    wincheck(ReadFile(pipe, buffer, count, &read, nullptr), "ReadFile");
    if (read > limit - total) throw std::runtime_error("Solver output limit exceeded");
    total += read;
    out.append(buffer, read);
}

inline void parse(const std::string& output, const std::array<uint8_t, 80>& header,
                  const stratum::Hash& target, uint32_t first, uint32_t last, Result& result) {
    auto root = stratum::parse(output);
    result.status = root.at("status").string();
    if (root.object.count("reason") && !root.at("reason").null())
        result.reason = root.at("reason").string();
    if (result.status == "error" && result.reason.empty())
        throw std::runtime_error("Solver error response omitted its reason");
    if (result.status == "sat") {
        double value = root.at("nonce").numeric();
        if (value < first || value > last || value != std::floor(value))
            throw std::runtime_error("Solver returned an out-of-range or nonintegral nonce");
        result.nonce = static_cast<uint32_t>(value);
        auto bytes = stratum::hex(root.at("hash").string(), 32);
        if (bytes.size() != 32) throw std::runtime_error("Solver returned an invalid hash");
        std::copy(bytes.begin(), bytes.end(), result.hash.begin());
        auto candidate = header;
        for (unsigned i = 0; i < 4; ++i)
            candidate[76 + i] = static_cast<uint8_t>(result.nonce >> (8 * i));
        stratum::Hash digest{};
        sha256d80(candidate.data(), digest.data());
        std::reverse(digest.begin(), digest.end());
        if (digest != result.hash || digest > target)
            throw std::runtime_error("Solver candidate failed independent CPU verification");
    } else {
        if (result.status != "unsat" && result.status != "unknown" &&
            result.status != "cancelled" && result.status != "error")
            throw std::runtime_error("Solver returned an unsupported status");
        for (const char* key : {"nonce", "hash"})
            if (root.object.count(key) && !root.at(key).null())
                throw std::runtime_error("Non-SAT response contains a candidate");
    }
}
} // namespace detail

// Synchronous, thread-safe per call. Run on a dedicated optional worker beside
// normal mining. Caller owns job freshness/submission and must discard stale results.
// stopRequested must be cheap, thread-safe and nonthrowing. No mining state is touched.
// wallTimeoutMs covers startup/collection as well as solving. Termination cleanup
// waits at most another five seconds for Windows to confirm child exit.
inline Result run(const std::array<uint8_t, 80>& header, const stratum::Hash& target,
                  uint32_t first, uint32_t last, const Options& options,
                  const std::function<bool()>& stopRequested = {}) {
    using namespace detail;
    Result result;
    auto started = std::chrono::steady_clock::now();
    Child child;
    Handle thread, outRead, outWrite, errRead, errWrite, input;
    try {
        if (options.executable.empty() || options.script.empty())
            throw std::runtime_error("Explicit solver executable and script are required");
        if (first > last || uint64_t(last) - first + 1 > (1u << 20))
            throw std::runtime_error("Invalid nonce interval (maximum 2^20 candidates)");
        if (!options.solverTimeoutMs || options.solverTimeoutMs > 30000 ||
            !options.wallTimeoutMs || options.wallTimeoutMs > 60000 ||
            !options.outputLimit || options.outputLimit > 65536)
            throw std::runtime_error("Invalid solver time or output bounds");
        if (stopRequested && stopRequested()) {
            result.status = "cancelled";
            result.reason = "Stop requested before child startup";
            return result;
        }
        std::wstring command = quote(options.executable) + L" " + quote(options.script);
        const std::pair<std::wstring, std::wstring> arguments[] = {
            {L"--header", wide(hex(header.data(), header.size()))},
            {L"--target", wide(hex(target.data(), target.size()))},
            {L"--start", std::to_wstring(first)}, {L"--end", std::to_wstring(last)},
            {L"--timeout-ms", std::to_wstring(options.solverTimeoutMs)}
        };
        for (const auto& pair : arguments)
            command += L" " + quote(pair.first) + L" " + quote(pair.second);
        if (command.size() >= 32767) throw std::runtime_error("Solver command line is too long");
        pipe(outRead, outWrite);
        pipe(errRead, errWrite);
        SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
        input.value = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        wincheck(input.value != INVALID_HANDLE_VALUE, "Open child stdin");
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<uint8_t> storage(size);
        auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        wincheck(InitializeProcThreadAttributeList(attributes, 1, 0, &size),
                 "InitializeProcThreadAttributeList");
        struct Attributes {
            LPPROC_THREAD_ATTRIBUTE_LIST value;
            ~Attributes() { DeleteProcThreadAttributeList(value); }
        } cleanup{attributes};
        HANDLE inherited[] = {outWrite.value, errWrite.value, input.value};
        wincheck(UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                 inherited, sizeof(inherited), nullptr, nullptr), "Set inherited handle list");
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdOutput = outWrite.value;
        startup.StartupInfo.hStdError = errWrite.value;
        startup.StartupInfo.hStdInput = input.value;
        startup.lpAttributeList = attributes;
        PROCESS_INFORMATION process{};
        wincheck(CreateProcessW(options.executable.c_str(), &command[0], nullptr, nullptr, TRUE,
                 CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS |
                 EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                 &startup.StartupInfo, &process), "CreateProcessW");
        child.value = process.hProcess;
        thread.value = process.hThread;
        result.processId = process.dwProcessId;
        CloseHandle(outWrite.value); outWrite.value = nullptr;
        CloseHandle(errWrite.value); errWrite.value = nullptr;
        std::string output;
        size_t total = 0;
        for (;;) {
            if (stopRequested && stopRequested()) {
                result.status = "cancelled";
                result.reason = "Stop requested; solver child terminated";
                child.stop();
                wincheck(GetExitCodeProcess(child.value, &result.exitCode), "GetExitCodeProcess");
                return result;
            }
            if (std::chrono::steady_clock::now() - started >=
                std::chrono::milliseconds(options.wallTimeoutMs)) {
                result.status = "timeout";
                result.reason = "Total solver wall-clock deadline exceeded";
                child.stop();
                wincheck(GetExitCodeProcess(child.value, &result.exitCode), "GetExitCodeProcess");
                return result;
            }
            size_t previous = total;
            drain(outRead.value, output, total, options.outputLimit);
            drain(errRead.value, result.standardError, total, options.outputLimit);
            DWORD waited = WaitForSingleObject(child.value, 0);
            if (waited == WAIT_FAILED) wincheck(FALSE, "WaitForSingleObject");
            if (waited == WAIT_OBJECT_0 && total == previous) break;
            if (waited == WAIT_TIMEOUT) Sleep(5);
        }
        wincheck(GetExitCodeProcess(child.value, &result.exitCode), "GetExitCodeProcess");
        if (result.exitCode) {
            result.reason = "Solver child failed with exit code " + std::to_string(result.exitCode);
            if (!output.empty()) result.reason += "; stdout: " + output;
            return result;
        }
        parse(output, header, target, first, last, result);
    } catch (const std::exception& error) {
        result.status = "error";
        result.reason = error.what();
        try {
            child.stop();
            if (child.value)
                wincheck(GetExitCodeProcess(child.value, &result.exitCode), "GetExitCodeProcess");
        } catch (const std::exception& cleanupError) {
            result.reason += "; ";
            result.reason += cleanupError.what();
        }
    }
    return result;
}
} // namespace solver_process
