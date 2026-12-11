#pragma once

#include "stratum.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace rig_monitor {

struct Endpoint {
    std::string address;
    unsigned port = 4028;
};

inline bool operator==(const Endpoint& a, const Endpoint& b) {
    return a.address == b.address && a.port == b.port;
}

inline bool valid(const Endpoint& endpoint) {
    IN_ADDR ip{};
    return endpoint.port > 0 && endpoint.port <= 65535 &&
        InetPtonA(AF_INET, endpoint.address.c_str(), &ip) == 1;
}

inline std::vector<Endpoint> load(const std::filesystem::path& path) {
    std::vector<Endpoint> endpoints;
    if (!std::filesystem::exists(path)) return endpoints;
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open saved rigs");
    std::string line;
    if (!std::getline(in, line) || line != "bitcoin-miner-rigs-v1")
        throw std::runtime_error("Saved rigs have an unexpected format");
    while (std::getline(in, line)) {
        std::istringstream row(line);
        Endpoint endpoint;
        std::string port;
        if (!std::getline(row, endpoint.address, ',') || !std::getline(row, port) ||
            port.empty() || !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; }) ||
            port.size() > 5)
            throw std::runtime_error("Invalid saved rig entry");
        endpoint.port = static_cast<unsigned>(std::stoul(port));
        if (!valid(endpoint) || endpoints.size() >= 16 ||
            std::find(endpoints.begin(), endpoints.end(), endpoint) != endpoints.end())
            throw std::runtime_error("Invalid or duplicate saved rig");
        endpoints.push_back(endpoint);
    }
    if (in.bad()) throw std::runtime_error("Cannot read saved rigs");
    return endpoints;
}

inline void saveText(const std::filesystem::path& path, const std::string& text) {
    auto temporary = path;
    temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64()) + L".tmp";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot create temporary rig configuration");
    DWORD written = 0;
    bool ok = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
        written == text.size() && FlushFileBuffers(file);
    if (!CloseHandle(file)) ok = false;
    if (ok) ok = MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    if (!ok) {
        DWORD error = GetLastError();
        DeleteFileW(temporary.c_str());
        throw std::runtime_error("Could not save rig configuration (Windows error " + std::to_string(error) + ")");
    }
}

inline void save(const std::filesystem::path& path, const std::vector<Endpoint>& endpoints) {
    if (endpoints.size() > 16) throw std::runtime_error("Too many rigs");
    std::string text = "bitcoin-miner-rigs-v1\n";
    for (size_t i = 0; i < endpoints.size(); ++i) {
        const auto& endpoint = endpoints[i];
        if (!valid(endpoint) || std::find(endpoints.begin(), endpoints.begin() + i, endpoint) != endpoints.begin() + i)
            throw std::runtime_error("Invalid or duplicate rig endpoint");
        text += endpoint.address + "," + std::to_string(endpoint.port) + "\n";
    }
    saveText(path, text);
}

struct Device {
    std::string name, status;
    double rate = -1, temperature = -1, watts = -1;
};
struct Reading {
    Endpoint endpoint;
    double rate = -1;
    double accepted = -1, rejected = -1;
    std::vector<Device> devices;
    std::string error, deviceError;
    std::chrono::steady_clock::time_point checked{};
};

inline double number(const stratum::Json& object, const std::string& field) {
    auto value = object.object.find(field);
    if (value == object.object.end()) return -1;
    double result = -1;
    if (value->second.type == stratum::Json::Type::Number) result = value->second.number;
    else if (value->second.type == stratum::Json::Type::String) {
        std::istringstream input(value->second.text);
        input.imbue(std::locale::classic());
        if (!(input >> result)) return -1;
        input >> std::ws;
        if (!input.eof()) return -1;
    }
    return std::isfinite(result) && result >= 0 ? result : -1;
}
inline double rate(const stratum::Json& object) {
    for (const auto& choice : {std::pair<const char*, double>{"GHS 5s", 1e9},
                               {"MHS 5s", 1e6}, {"KHS 5s", 1e3},
                               {"GHS av", 1e9}, {"MHS av", 1e6}, {"KHS av", 1e3}}) {
        double value = number(object, choice.first);
        if (value >= 0 && std::isfinite(value * choice.second)) return value * choice.second;
    }
    return -1;
}
inline const stratum::Json& section(const stratum::Json& root, const std::string& name) {
    const auto& status = root.at("STATUS");
    if (status.type != stratum::Json::Type::Array || status.array.empty() ||
        status.at(0).at("STATUS").string() != "S")
        throw std::runtime_error("Miner rejected the read-only request");
    const auto& data = root.at(name);
    if (data.type != stratum::Json::Type::Array) throw std::runtime_error("Invalid miner response section");
    return data;
}
inline void parseSummary(const std::string& response, Reading& out) {
    const auto root = stratum::parse(response);
    const auto& data = section(root, "SUMMARY");
    if (data.array.size() != 1 || data.at(0).type != stratum::Json::Type::Object)
        throw std::runtime_error("Invalid miner summary");
    out.rate = rate(data.at(0));
    out.accepted = number(data.at(0), "Accepted");
    out.rejected = number(data.at(0), "Rejected");
}
inline void parseDevices(const std::string& response, Reading& out) {
    const auto root = stratum::parse(response);
    const auto& data = section(root, "DEVS");
    if (data.array.size() > 256) throw std::runtime_error("Too many miner devices");
    std::vector<Device> devices;
    for (const auto& item : data.array) {
        if (item.type != stratum::Json::Type::Object) throw std::runtime_error("Invalid miner device");
        Device device;
        for (const char* key : {"Name", "Driver", "Type"}) {
            auto it = item.object.find(key);
            if (it != item.object.end() && it->second.type == stratum::Json::Type::String) {
                device.name = it->second.text;
                break;
            }
        }
        if (device.name.empty()) device.name = "Device " + std::to_string(devices.size() + 1);
        auto status = item.object.find("Status");
        if (status != item.object.end() && status->second.type == stratum::Json::Type::String) device.status = status->second.text;
        device.rate = rate(item);
        device.temperature = number(item, "Temperature");
        device.watts = number(item, "Power");
        devices.push_back(device);
    }
    out.devices = std::move(devices);
}

class Socket {
    SOCKET value = INVALID_SOCKET;
public:
    explicit Socket(SOCKET s) : value(s) {}
    ~Socket() { if (value != INVALID_SOCKET) closesocket(value); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
};

inline std::string request(const Endpoint& endpoint, const char* command) {
    if (!valid(endpoint)) throw std::runtime_error("Invalid IPv4 address or port");
    SOCKET raw = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (raw == INVALID_SOCKET) throw std::runtime_error("Cannot open miner socket");
    Socket guard(raw);
    sockaddr_in destination{};
    destination.sin_family = AF_INET;
    destination.sin_port = htons(static_cast<u_short>(endpoint.port));
    InetPtonA(AF_INET, endpoint.address.c_str(), &destination.sin_addr);
    u_long nonblocking = 1;
    if (ioctlsocket(raw, FIONBIO, &nonblocking)) throw std::runtime_error("Cannot configure miner socket");
    int connected = connect(raw, reinterpret_cast<sockaddr*>(&destination), sizeof(destination));
    if (connected == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK)
        throw std::runtime_error("Cannot connect to miner");
    fd_set writable, failed;
    FD_ZERO(&writable); FD_ZERO(&failed);
    FD_SET(raw, &writable); FD_SET(raw, &failed);
    timeval timeout{2, 0};
    if (connected == SOCKET_ERROR && (select(0, nullptr, &writable, &failed, &timeout) <= 0 ||
        FD_ISSET(raw, &failed) || !FD_ISSET(raw, &writable)))
        throw std::runtime_error("Miner connection failed or timed out");
    int socketError = 0, errorSize = sizeof(socketError);
    if (getsockopt(raw, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&socketError), &errorSize) || socketError)
        throw std::runtime_error("Miner connection failed");
    nonblocking = 0;
    if (ioctlsocket(raw, FIONBIO, &nonblocking)) throw std::runtime_error("Cannot configure miner socket");
    DWORD milliseconds = 2000;
    if (setsockopt(raw, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&milliseconds), sizeof(milliseconds)) ||
        setsockopt(raw, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&milliseconds), sizeof(milliseconds)))
        throw std::runtime_error("Cannot set miner socket timeout");
    std::string message = std::string("{\"command\":\"") + command + "\"}";
    size_t sent = 0;
    while (sent < message.size()) {
        int n = send(raw, message.data() + sent, static_cast<int>(message.size() - sent), 0);
        if (n <= 0) throw std::runtime_error("Miner request failed");
        sent += static_cast<size_t>(n);
    }
    std::string response;
    char buffer[4096];
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    for (;;) {
        if (std::chrono::steady_clock::now() >= deadline) throw std::runtime_error("Miner response timed out");
        int n = recv(raw, buffer, sizeof(buffer), 0);
        if (n == 0) break;
        if (n == SOCKET_ERROR) throw std::runtime_error("Miner response failed or timed out");
        response.append(buffer, static_cast<size_t>(n));
        if (response.size() > 262144) throw std::runtime_error("Miner response is too large");
        auto end = response.find('\0');
        if (end != std::string::npos) { response.resize(end); break; }
    }
    return response;
}

inline Reading poll(const Endpoint& endpoint) {
    Reading result;
    result.endpoint = endpoint;
    try { parseSummary(request(endpoint, "summary"), result); }
    catch (const std::exception& error) {
        result.error = error.what();
        result.checked = std::chrono::steady_clock::now();
        return result;
    }
    try { parseDevices(request(endpoint, "devs"), result); }
    catch (const std::exception& error) { result.deviceError = error.what(); }
    result.checked = std::chrono::steady_clock::now();
    return result;
}
}
