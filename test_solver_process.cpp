// Build: cl /nologo /EHsc /O2 /std:c++17 test_solver_process.cpp
//        /Fo:preview\test_solver_process.obj /Fe:preview\test_solver_process.exe
// Run: preview\test_solver_process.exe <absolute-python.exe> <absolute-sha256d_solver.py>
#include "solver_process.h"
#include <iostream>

static int failures = 0;
static void check(bool good, const char* label) {
    std::cout << (good ? "[PASS] " : "[FAIL] ") << label << "\n";
    if (!good) ++failures;
}

static std::array<uint8_t, 80> genesis() {
    auto bytes = stratum::hex(
        "010000000000000000000000000000000000000000000000000000000000000000000000"
        "3ba3edfd7a7b12b27ac72c3e67768f617fc81bc3888a51323a9fb8aa4b1e5e4a"
        "29ab5f49ffff001d00000000");
    std::array<uint8_t, 80> out{};
    std::copy(bytes.begin(), bytes.end(), out.begin());
    return out;
}

int wmain(int argc, wchar_t** argv) {
    if (argc > 1 && std::wstring(argv[1]).find(L"--mock-") == 0) {
        std::wstring mode = argv[1];
        if (mode == L"--mock-sleep") {
            Sleep(60000);
            return 0;
        }
        if (mode == L"--mock-bad") { std::cout << "{\"status\":"; return 0; }
        if (mode == L"--mock-failure") {
            std::cerr << "intentional child failure";
            return 7;
        }
        if (mode == L"--mock-find") {
            if (argc != 12) return 8;
            auto ascii = [](const wchar_t* text) {
                std::string result;
                for (; *text; ++text) {
                    if (*text > 127) throw std::runtime_error("Non-ASCII mock input");
                    result.push_back(static_cast<char>(*text));
                }
                return result;
            };
            auto input = stratum::hex(ascii(argv[3]));
            auto targetBytes = stratum::hex(ascii(argv[5]));
            if (input.size() != 80 || targetBytes.size() != 32) return 8;
            std::array<uint8_t, 80> header{};
            stratum::Hash target{};
            std::copy(input.begin(), input.end(), header.begin());
            std::copy(targetBytes.begin(), targetBytes.end(), target.begin());
            uint32_t first = static_cast<uint32_t>(std::stoul(argv[7]));
            uint32_t last = static_cast<uint32_t>(std::stoul(argv[9]));
            for (uint64_t n = first; n <= last; ++n) {
                stratum::writeLE(header.data() + 76, static_cast<uint32_t>(n));
                stratum::Hash hash{};
                sha256d80(header.data(), hash.data());
                std::reverse(hash.begin(), hash.end());
                if (hash <= target) {
                    std::cout << "{\"status\":\"sat\",\"nonce\":" << n << ",\"hash\":\""
                              << stratum::hexText(hash.data(), hash.size()) << "\"}";
                    return 0;
                }
            }
            std::cout << "{\"status\":\"unsat\"}";
            return 0;
        }
        if (mode == L"--mock-flood") {
            for (int i = 0; i < 10000; ++i) std::cout << std::string(4096, 'x');
            return 0;
        }
        if (mode == L"--mock-false-sat") {
            std::cout << "{\"status\":\"sat\",\"nonce\":2083236893,\"hash\":\""
                      << std::string(64, '0') << "\"}";
            return 0;
        }
        if (mode == L"--mock-unknown with spaces & shell characters") {
            auto expectedHeader = genesis();
            if (argc != 12 || std::wstring(argv[2]) != L"--header" ||
                std::wstring(argv[3]) != solver_process::detail::wide(
                    solver_process::detail::hex(expectedHeader.data(), expectedHeader.size())) ||
                std::wstring(argv[4]) != L"--target" ||
                std::wstring(argv[5]) != std::wstring(64, L'f') ||
                std::wstring(argv[6]) != L"--start" || std::wstring(argv[7]) != L"2083236893" ||
                std::wstring(argv[8]) != L"--end" || std::wstring(argv[9]) != L"2083236893" ||
                std::wstring(argv[10]) != L"--timeout-ms" ||
                std::wstring(argv[11]) != L"1000") return 8;
            std::cout << "{\"status\":\"unknown\",\"reason\":\"test resource limit\","
                         "\"nonce\":null,\"hash\":null}";
            return 0;
        }
        return 9;
    }
    wchar_t self[32768];
    DWORD length = GetModuleFileNameW(nullptr, self, 32768);
    if (!length || length >= 32768 || argc != 3) {
        std::cerr << "Usage: test_solver_process.exe <python.exe> <sha256d_solver.py>\n";
        return 2;
    }
    auto header = genesis();
    stratum::Hash target{};
    target.fill(0xff);
    solver_process::Options options;
    options.executable = self;
    options.wallTimeoutMs = 1500;
    auto invoke = [&](const wchar_t* mode) {
        options.script = mode;
        return solver_process::run(header, target, 2083236893, 2083236893, options);
    };
    solver_process::detail::Child unrelated;
    solver_process::detail::Handle unrelatedThread;
    {
        std::wstring command = solver_process::detail::quote(self) + L" --mock-sleep";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(self, &command[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                            nullptr, nullptr, &startup, &process)) return 3;
        unrelated.value = process.hProcess;
        unrelatedThread.value = process.hThread;
    }
    auto unknown = invoke(L"--mock-unknown with spaces & shell characters");
    check(unknown.status == "unknown" && unknown.reason == "test resource limit",
          "structured unknown, argument quoting and full argument forwarding");
    check(invoke(L"--mock-bad").status == "error", "malformed output rejected");
    auto failure = invoke(L"--mock-failure");
    check(failure.status == "error" && failure.exitCode == 7 &&
          failure.standardError == "intentional child failure", "child failure and stderr surfaced");
    check(invoke(L"--mock-false-sat").status == "error", "false SAT independently rejected");
    auto flood = invoke(L"--mock-flood");
    check(flood.status == "error" && flood.reason.find("output limit") != std::string::npos,
          "output flood is bounded");
    options.wallTimeoutMs = 100;
    auto started = std::chrono::steady_clock::now();
    auto timedOut = invoke(L"--mock-sleep");
    check(timedOut.status == "timeout" && timedOut.exitCode == ERROR_CANCELLED,
          "total wall timeout terminates child with confirmed exit");
    check(std::chrono::steady_clock::now() - started < std::chrono::seconds(2),
          "timeout returns promptly");
    options.wallTimeoutMs = 2000;
    options.script = L"--mock-sleep";
    started = std::chrono::steady_clock::now();
    auto stopped = solver_process::run(header, target, 2083236893, 2083236893, options, [&] {
        return std::chrono::steady_clock::now() - started > std::chrono::milliseconds(100);
    });
    check(stopped.status == "cancelled" && stopped.exitCode == ERROR_CANCELLED &&
          std::chrono::steady_clock::now() - started < std::chrono::seconds(2),
          "stop callback cancels child promptly");
    for (const auto* outcome : {&timedOut, &stopped}) {
        solver_process::detail::Handle process(OpenProcess(SYNCHRONIZE, FALSE, outcome->processId));
        check(outcome->processId && (!process.value ||
              WaitForSingleObject(process.value, 0) == WAIT_OBJECT_0),
              "cancelled/deadline child is no longer running");
    }
    check(WaitForSingleObject(unrelated.value, 0) == WAIT_TIMEOUT,
          "unrelated process survives child cancellation and deadline");
    unrelated.stop();
    auto preStopped = solver_process::run(header, target, 0, 0, options, [] { return true; });
    check(preStopped.status == "cancelled" && !preStopped.processId &&
          preStopped.exitCode == STILL_ACTIVE,
          "pre-requested stop does not launch a child");
    auto savedExecutable = options.executable;
    options.executable = L"C:\\nonexistent-solver-test\\python.exe";
    check(invoke(L"--mock-bad").status == "error", "missing executable fails explicitly");
    options.executable = savedExecutable;
    options.outputLimit = 65537;
    check(invoke(L"--mock-bad").status == "error", "invalid output bound rejected");
    options.outputLimit = 65536;
    DWORD before = 0, after = 0;
    GetProcessHandleCount(GetCurrentProcess(), &before);
    for (int i = 0; i < 10; ++i) invoke(L"--mock-bad");
    options.wallTimeoutMs = 20;
    for (int i = 0; i < 3; ++i) invoke(L"--mock-sleep");
    options.wallTimeoutMs = 2000;
    GetProcessHandleCount(GetCurrentProcess(), &after);
    check(before == after, "repeated calls close process, thread, pipe and input handles");
    options.executable = argv[1];
    options.script = argv[2];
    options.solverTimeoutMs = 5000;
    options.wallTimeoutMs = 15000;
    auto expected = stratum::hex(
        "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f");
    std::copy(expected.begin(), expected.end(), target.begin());
    auto real = solver_process::run(header, target, 2083236893, 2083236893, options);
    check(real.status == "sat" && real.nonce == 2083236893 && real.hash == target,
          "actual Python/Z3 genesis exact-target SAT and CPU verification");
    if (real.status != "sat") std::cout << real.reason << "\n" << real.standardError << "\n";
    --target[31];
    auto unsat = solver_process::run(header, target, 2083236893, 2083236893, options);
    check(unsat.status == "unsat", "actual Python/Z3 bounded UNSAT");
    options.solverTimeoutMs = 1000;
    options.wallTimeoutMs = 2000;
    started = std::chrono::steady_clock::now();
    auto bounded = solver_process::run(header, target, 0, 1000, options, [&] {
        return std::chrono::steady_clock::now() - started > std::chrono::milliseconds(50);
    });
    check(bounded.status == "cancelled" || bounded.status == "unknown",
          "actual Python/Z3 symbolic solve cancels or reports bounded unknown");
    if (bounded.status != "cancelled" && bounded.status != "unknown")
        std::cout << bounded.status << ": " << bounded.reason << "\n" << bounded.standardError << "\n";
    std::cout << "Failures: " << failures << "\n";
    return failures ? 1 : 0;
}
