#pragma once

#include <windows.h>
#include <winhttp.h>
#include <cmath>
#include <chrono>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")

namespace sensor_monitor {

struct Gpu {
    std::string name;
    bool temperatureAvailable = false, powerAvailable = false;
    unsigned temperatureC = 0, powerMilliwatts = 0;
    int temperatureError = 0, powerError = 0;
};

struct Reading {
    std::vector<Gpu> gpus;
    std::string error;
};

class Nvidia {
    using Device = void*;
    using Init = int (*)();
    using Shutdown = int (*)();
    using Count = int (*)(unsigned*);
    using Handle = int (*)(unsigned, Device*);
    using Name = int (*)(Device, char*, unsigned);
    using Temperature = int (*)(Device, unsigned, unsigned*);
    using Power = int (*)(Device, unsigned*);
    HMODULE library = nullptr;
    Shutdown shutdown = nullptr;
    Count count = nullptr;
    Handle handle = nullptr;
    Name name = nullptr;
    Temperature temperature = nullptr;
    Power power = nullptr;
    std::string startupError;
    bool initialized = false;

    template <typename T> T symbol(const char* function) {
        return reinterpret_cast<T>(GetProcAddress(library, function));
    }

public:
    Nvidia() {
        library = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) { startupError = "NVIDIA driver sensor library is unavailable"; return; }
        auto init = symbol<Init>("nvmlInit_v2");
        shutdown = symbol<Shutdown>("nvmlShutdown");
        count = symbol<Count>("nvmlDeviceGetCount_v2");
        handle = symbol<Handle>("nvmlDeviceGetHandleByIndex_v2");
        name = symbol<Name>("nvmlDeviceGetName");
        temperature = symbol<Temperature>("nvmlDeviceGetTemperature");
        power = symbol<Power>("nvmlDeviceGetPowerUsage");
        if (!init || !shutdown || !count || !handle || !name || !temperature || !power) {
            startupError = "NVIDIA driver is missing required sensor functions";
            return;
        }
        int result = init();
        if (result != 0) { startupError = "NVIDIA sensors could not initialize (NVML error " + std::to_string(result) + ")"; return; }
        initialized = true;
    }
    ~Nvidia() {
        if (initialized) shutdown();
        if (library) FreeLibrary(library);
    }
    Nvidia(const Nvidia&) = delete;
    Nvidia& operator=(const Nvidia&) = delete;

    Reading read() const {
        Reading result;
        if (!initialized) { result.error = startupError; return result; }
        unsigned total = 0;
        int error = count(&total);
        if (error != 0) { result.error = "NVIDIA device enumeration failed (NVML error " + std::to_string(error) + ")"; return result; }
        for (unsigned index = 0; index < total; ++index) {
            Device device = nullptr;
            error = handle(index, &device);
            if (error != 0) { result.error = "NVIDIA device access failed (NVML error " + std::to_string(error) + ")"; return result; }
            char label[256]{};
            error = name(device, label, sizeof(label));
            if (error != 0) { result.error = "NVIDIA device name failed (NVML error " + std::to_string(error) + ")"; return result; }
            Gpu gpu;
            gpu.name = label;
            gpu.temperatureError = temperature(device, 0, &gpu.temperatureC);
            gpu.powerError = power(device, &gpu.powerMilliwatts);
            gpu.temperatureAvailable = gpu.temperatureError == 0;
            gpu.powerAvailable = gpu.powerError == 0;
            result.gpus.push_back(gpu);
        }
        if (result.gpus.empty()) result.error = "No NVIDIA GPU sensor reported";
        return result;
    }
};

struct LibreSensor {
    std::string hardware, name, unit;
    double value = 0;
    bool cpu = false;
};

inline std::string metricLabel(const std::string& labels, const std::string& key) {
    std::string needle = key + "=\"";
    size_t start = labels.find(needle);
    if (start == std::string::npos) throw std::runtime_error("Libre sensor label missing");
    start += needle.size();
    size_t end = labels.find('"', start);
    if (end == std::string::npos) throw std::runtime_error("Invalid Libre sensor label");
    return labels.substr(start, end - start);
}

inline std::vector<LibreSensor> parseLibre(const std::string& response) {
    std::vector<LibreSensor> sensors;
    std::istringstream lines(response);
    std::string line;
    while (std::getline(lines, line)) {
        size_t open = line.find('{'), close = line.rfind('}');
        if (open == std::string::npos || close == std::string::npos || close < open) continue;
        std::string metric = line.substr(0, open);
        bool cpu = metric.find("lhm_cpu_") == 0;
        bool gpu = metric.find("lhm_gpunvidia_") == 0 || metric.find("lhm_gpuamd_") == 0 ||
            metric.find("lhm_gpuintel_") == 0;
        bool temperature = metric.find("_temperature_celsius") != std::string::npos;
        bool power = metric.find("_power_watts") != std::string::npos;
        if ((!cpu && !gpu) || (!temperature && !power)) continue;
        std::istringstream number(line.substr(close + 1));
        number.imbue(std::locale::classic());
        double value = 0;
        if (!(number >> value) || !std::isfinite(value) || (power && value < 0))
            throw std::runtime_error("Invalid Libre sensor value");
        auto labels = line.substr(open + 1, close - open - 1);
        sensors.push_back({metricLabel(labels, "hardwareName"), metricLabel(labels, "sensorName"),
            temperature ? "C" : "W", value, cpu});
        if (sensors.size() > 512) throw std::runtime_error("Too many Libre sensors");
    }
    if (sensors.empty()) throw std::runtime_error("Libre reported no CPU or GPU temperature/power sensors");
    return sensors;
}

inline std::vector<LibreSensor> readLibre(INTERNET_PORT port = 8085) {
    struct Handle {
        HINTERNET value;
        explicit Handle(HINTERNET handle) : value(handle) {
            if (!value) throw std::runtime_error("Libre sensor connection failed (Windows error " +
                std::to_string(GetLastError()) + ")");
        }
        ~Handle() { WinHttpCloseHandle(value); }
        operator HINTERNET() const { return value; }
    };
    Handle session(WinHttpOpen(L"BitcoinMiner sensors/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!WinHttpSetTimeouts(session, 1500, 1500, 1500, 1500))
        throw std::runtime_error("Cannot set Libre sensor timeout");
    Handle connection(WinHttpConnect(session, L"127.0.0.1", port, 0));
    Handle request(WinHttpOpenRequest(connection, L"GET", L"/metrics", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)))
        throw std::runtime_error("Cannot disable Libre sensor redirects");
    if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr))
        throw std::runtime_error("Libre web server is unavailable on 127.0.0.1:" + std::to_string(port) + " (Windows error " +
            std::to_string(GetLastError()) + ")");
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
        throw std::runtime_error("Cannot read Libre sensor HTTP status");
    if (status != 200) throw std::runtime_error("Libre sensor server returned HTTP " + std::to_string(status));
    std::string body;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    for (;;) {
        if (std::chrono::steady_clock::now() >= deadline) throw std::runtime_error("Libre sensor response timed out");
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available)) throw std::runtime_error("Cannot read Libre sensors");
        if (!available) break;
        if (available > 262144 || body.size() + available > 262144)
            throw std::runtime_error("Libre sensor response is too large");
        size_t offset = body.size();
        body.resize(offset + available);
        DWORD received = 0;
        if (!WinHttpReadData(request, &body[offset], available, &received) || !received)
            throw std::runtime_error("Incomplete Libre sensor response");
        body.resize(offset + received);
    }
    return parseLibre(body);
}
}
