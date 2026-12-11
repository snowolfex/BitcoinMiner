#include "rig_monitor.h"
#include "sensor_monitor.h"
#include <cstdio>
#include <thread>

static int failures = 0;
static void check(const char* label, bool result) {
    std::printf("[%s] %s\n", result ? "PASS" : "FAIL", label);
    if (!result) ++failures;
}

int main() {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data)) return 1;
    using namespace rig_monitor;
    // Field names and values are based on the published Avalon 741 API examples:
    // https://github.com/holitics/minermedic/blob/master/test/apps/minermedic/resources/miners/avalon_741.py
    const std::string summary = R"({"STATUS":[{"STATUS":"S"}],"SUMMARY":[{"MHS 5s":7031761.33,"Accepted":65,"Rejected":1}]})";
    const std::string devices = R"({"STATUS":[{"STATUS":"S"}],"DEVS":[{"Name":"AV7","Status":"Alive","Temperature":32.97,"MHS 5s":5583536.75}]})";
    try {
        Reading parsed;
        parseSummary(summary, parsed);
        parseDevices(devices, parsed);
        check("published Avalon fields use correct rate units and sensor values",
            parsed.rate == 7031761.33 * 1e6 && parsed.accepted == 65 && parsed.rejected == 1 &&
            parsed.devices.size() == 1 && parsed.devices[0].temperature == 32.97 &&
            parsed.devices[0].rate == 5583536.75 * 1e6 && parsed.devices[0].watts < 0);
        // https://github.com/holitics/minermedic/blob/master/test/apps/minermedic/resources/miners/antminer_z11.py
        Reading antminer;
        parseSummary(R"({"STATUS":[{"STATUS":"S"}],"SUMMARY":[{"GHS 5s":"130.41","GHS av":139.82,"Accepted":589298,"Rejected":495}]})", antminer);
        check("published Antminer string rate uses the live reading",
            antminer.rate == 130.41 * 1e9 && antminer.accepted == 589298 && antminer.rejected == 495);
        // https://github.com/holitics/minermedic/blob/master/test/apps/minermedic/resources/miners/baikal_giant_b.py
        Reading baikal;
        parseSummary(R"({"STATUS":[{"STATUS":"S"}],"SUMMARY":[{"MHS 5s":42383.2910,"KHS 5s":42383291,"Accepted":35115,"Rejected":31}]})", baikal);
        parseDevices(R"({"STATUS":[{"STATUS":"S"}],"DEVS":[{"Name":"BKLU","Status":"Alive","Temperature":43.00,"MHS 5s":14130.6009}]})", baikal);
        check("published Baikal summary and device readings use correct units",
            baikal.rate == 42383.2910 * 1e6 && baikal.devices.size() == 1 &&
            baikal.devices[0].temperature == 43 && baikal.devices[0].rate == 14130.6009 * 1e6);
        check("malformed numeric strings are not accepted", number(stratum::parse(R"({"Power":"10 W"})"), "Power") < 0);
        bool rejected = false;
        try { parseSummary(R"({"STATUS":[{"STATUS":"E"}],"SUMMARY":[]})", parsed); }
        catch (const std::exception&) { rejected = true; }
        check("miner error is not reported as online", rejected);
        check("invalid endpoint is rejected", !valid({"127.0.0.1", 0}) && !valid({"bad.host", 4028}));
        const std::string metrics =
            "# TYPE lhm_cpu_temperature_celsius gauge\n"
            "lhm_cpu_temperature_celsius{sensorName=\"CPU Package\", hardwareName=\"Example CPU\"} 62.5\n"
            "lhm_cpu_power_watts{sensorName=\"CPU Package\", hardwareName=\"Example CPU\"} 83.25\n"
            "lhm_gpuamd_temperature_celsius{sensorName=\"GPU Core\", hardwareName=\"Example GPU\"} 57\n";
        auto libre = sensor_monitor::parseLibre(metrics);
        check("Libre metrics distinguish CPU and GPU temperature and power",
            libre.size() == 3 && libre[0].cpu && libre[0].value == 62.5 && libre[0].unit == "C" &&
            libre[1].cpu && libre[1].value == 83.25 && libre[1].unit == "W" && !libre[2].cpu);
        bool badSensor = false;
        try { sensor_monitor::parseLibre("lhm_cpu_power_watts{sensorName=\"CPU\", hardwareName=\"CPU\"} -1\n"); }
        catch (const std::exception&) { badSensor = true; }
        check("invalid sensor values are reported", badSensor);

        wchar_t temporary[MAX_PATH]{};
        if (!GetTempPathW(MAX_PATH, temporary)) throw std::runtime_error("No temporary directory");
        auto folder = std::filesystem::path(temporary) / (L"bitcoin-rig-test-" + std::to_wstring(GetCurrentProcessId()));
        if (!std::filesystem::create_directory(folder)) throw std::runtime_error("Test directory already exists");
        auto file = folder / L"rigs.csv";
        std::vector<Endpoint> endpoints{{"127.0.0.1", 4028}, {"192.0.2.1", 1234}};
        save(file, endpoints);
        auto loaded = load(file);
        check("added rigs persist and reload", loaded == endpoints);
        save(file, {endpoints[1]});
        check("removed rigs remain removed after reload", load(file) == std::vector<Endpoint>{endpoints[1]});
        { std::ofstream out(file, std::ios::binary | std::ios::trunc); out << "bad\n"; }
        bool corrupt = false;
        try { load(file); } catch (const std::exception&) { corrupt = true; }
        check("damaged rig configuration is reported", corrupt);
        std::filesystem::remove(file);
        std::filesystem::remove(folder);

        SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (listener == INVALID_SOCKET || bind(listener, reinterpret_cast<sockaddr*>(&local), sizeof(local)) || listen(listener, 2))
            throw std::runtime_error("Cannot start mock miner");
        int size = sizeof(local);
        if (getsockname(listener, reinterpret_cast<sockaddr*>(&local), &size)) throw std::runtime_error("Cannot read mock port");
        std::vector<std::string> requests;
        std::thread server([&] {
            for (const auto& reply : {summary, devices}) {
                SOCKET peer = accept(listener, nullptr, nullptr);
                if (peer == INVALID_SOCKET) break;
                char buffer[1024]{};
                int count = recv(peer, buffer, sizeof(buffer), 0);
                if (count > 0) requests.emplace_back(buffer, static_cast<size_t>(count));
                send(peer, reply.data(), static_cast<int>(reply.size()), 0);
                char end = 0;
                send(peer, &end, 1, 0);
                closesocket(peer);
            }
        });
        auto live = poll({"127.0.0.1", ntohs(local.sin_port)});
        server.join();
        closesocket(listener);
        check("read-only API polling handles real sockets and NUL-terminated replies",
            live.error.empty() && live.deviceError.empty() && live.rate == parsed.rate &&
            live.devices.size() == 1 && requests == std::vector<std::string>{
                R"({"command":"summary"})", R"({"command":"devs"})"});
        SOCKET httpListener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        local.sin_port = 0;
        if (httpListener == INVALID_SOCKET || bind(httpListener, reinterpret_cast<sockaddr*>(&local), sizeof(local)) ||
            listen(httpListener, 1)) throw std::runtime_error("Cannot start mock Libre server");
        size = sizeof(local);
        if (getsockname(httpListener, reinterpret_cast<sockaddr*>(&local), &size)) throw std::runtime_error("Cannot read mock HTTP port");
        std::string httpRequest;
        std::thread httpServer([&] {
            SOCKET peer = accept(httpListener, nullptr, nullptr);
            if (peer == INVALID_SOCKET) return;
            char buffer[2048]{};
            int count = recv(peer, buffer, sizeof(buffer), 0);
            if (count > 0) httpRequest.assign(buffer, static_cast<size_t>(count));
            std::string response = "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(metrics.size()) +
                "\r\nConnection: close\r\n\r\n" + metrics;
            send(peer, response.data(), static_cast<int>(response.size()), 0);
            closesocket(peer);
        });
        auto liveLibre = sensor_monitor::readLibre(ntohs(local.sin_port));
        httpServer.join();
        closesocket(httpListener);
        check("Libre integration reads only the documented metrics endpoint",
            liveLibre.size() == 3 && liveLibre[0].value == 62.5 &&
            httpRequest.find("GET /metrics HTTP/1.1") == 0);
        sensor_monitor::Nvidia sensors;
        auto reading = sensors.read();
        if (reading.gpus.empty()) std::printf("[INFO] Local NVIDIA sensors unavailable: %s\n", reading.error.c_str());
        else {
            const auto& gpu = reading.gpus[0];
            std::printf("[INFO] Local GPU %s: temperature %s%u C, power %s%.1f W\n", gpu.name.c_str(),
                gpu.temperatureAvailable ? "" : "unavailable ", gpu.temperatureC,
                gpu.powerAvailable ? "" : "unavailable ", gpu.powerMilliwatts / 1000.0);
            check("local GPU sensor result is either measured or marked unavailable",
                !gpu.name.empty() && (gpu.temperatureAvailable || gpu.powerAvailable || reading.error.empty()));
        }
    } catch (const std::exception& error) {
        std::printf("[FAIL] %s\n", error.what());
        ++failures;
    }
    WSACleanup();
    return failures ? 1 : 0;
}
