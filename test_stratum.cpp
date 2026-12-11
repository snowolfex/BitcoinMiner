// Build: cl /nologo /EHsc /O2 /std:c++17 test_stratum.cpp /link ws2_32.lib
#include "solo_miner.h"
#include "chain_lookup.h"
#include <cstdio>
#include <functional>
#include <fstream>
#include <set>
#include "resource_usage.h"

static int failures = 0;
static const std::string address = "1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa";

struct SoloMinerTestAccess {
    static void record(SoloMiner& miner, const SoloWork::Candidate& candidate,
                       const std::filesystem::path& path) {
        miner.recordCandidate(candidate, address, path);
    }
    static void send(SoloMiner& miner, const SoloWork::Candidate& candidate) {
        miner.sendCandidate(INVALID_SOCKET, 4, address, candidate);
    }
};

struct SoloWorkTestAccess {
    static bool hasCandidate(SoloWork& work, const std::string& job) {
        std::lock_guard<std::mutex> lock(work.mutex);
        return std::any_of(work.candidates.begin(), work.candidates.end(),
            [&](const SoloWork::Candidate& candidate) { return candidate.job.id == job; });
    }
};

static void check(const char* name, bool ok) {
    printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++failures;
}

static void rejects(const char* name, const std::function<void()>& test) {
    try { test(); check(name, false); }
    catch (const std::runtime_error&) { check(name, true); }
}

static std::string jobMessage(const std::string& id = "job-1", bool clean = true) {
    const std::string prefix = "0100000001" + std::string(64, '0') + "ffffffff080101";
    const std::string suffix = "ffffffff0100e1f505000000001976a914"
        "62e907b15cbf27d5425399ebf6f0fb50ebb88f1888ac00000000";
    return "{\"id\":null,\"method\":\"mining.notify\",\"params\":[" + stratum::quote(id) +
        ",\"000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f\","
        "\"" + prefix + "\",\"" + suffix + "\",[],\"20000000\",\"1d00ffff\",\"65000000\"," +
        (clean ? "true" : "false") + "]}\n";
}

static std::string subscribeReply() {
    return "{\"id\":1,\"result\":[[[\"mining.notify\",\"session\"]],\"abcd\",4],\"error\":null}\n";
}

class MockService {
    SOCKET listener = INVALID_SOCKET, peer = INVALID_SOCKET;
    std::string buffer;
public:
    std::string port;
    MockService() {
        listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == INVALID_SOCKET) throw std::runtime_error("Mock socket failed");
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(listener, reinterpret_cast<sockaddr*>(&local), sizeof(local)) || listen(listener, 1))
            throw std::runtime_error("Mock listener failed");
        int size = sizeof(local);
        if (getsockname(listener, reinterpret_cast<sockaddr*>(&local), &size))
            throw std::runtime_error("Mock listener port failed");
        port = std::to_string(ntohs(local.sin_port));
    }
    ~MockService() {
        disconnect();
        if (listener != INVALID_SOCKET) closesocket(listener);
    }
    void acceptClient() {
        fd_set read;
        FD_ZERO(&read); FD_SET(listener, &read);
        timeval timeout{5, 0};
        if (select(0, &read, nullptr, nullptr, &timeout) != 1)
            throw std::runtime_error("Mock accept timed out");
        peer = accept(listener, nullptr, nullptr);
        if (peer == INVALID_SOCKET) throw std::runtime_error("Mock accept failed");
        DWORD milliseconds = 5000;
        setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&milliseconds), sizeof(milliseconds));
        setsockopt(peer, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<char*>(&milliseconds), sizeof(milliseconds));
    }
    void sendText(const std::string& text) {
        size_t sent = 0;
        while (sent < text.size()) {
            int count = send(peer, text.data() + sent, static_cast<int>(text.size() - sent), 0);
            if (count <= 0) throw std::runtime_error("Mock send failed");
            sent += count;
        }
    }
    stratum::Json request() {
        for (;;) {
            size_t end = buffer.find('\n');
            if (end != std::string::npos) {
                std::string line = buffer.substr(0, end);
                buffer.erase(0, end + 1);
                return stratum::parse(line);
            }
            char bytes[4096];
            int count = recv(peer, bytes, sizeof(bytes), 0);
            if (count <= 0) throw std::runtime_error("Mock receive timed out or disconnected");
            buffer.append(bytes, count);
        }
    }
    void handshakeRequests(const std::string& expectedAddress = address) {
        acceptClient();
        check("subscribe request", request().at("method").string() == "mining.subscribe");
        auto auth = request();
        check("authorization uses public payout address and dummy password",
            auth.at("method").string() == "mining.authorize" &&
            auth.at("params").at(0).string() == expectedAddress &&
            auth.at("params").at(1).string() == "x");
    }
    void authorize() {
        sendText(subscribeReply() + "{\"id\":2,\"result\":true,\"error\":null}\n");
        checkDifficultyRequest();
    }
    void checkDifficultyRequest() {
        auto suggestion = request();
        check("requests difficulty one after authorization",
            suggestion.at("method").string() == "mining.suggest_difficulty" &&
            suggestion.at("params").at(0).numeric() == 1);
    }
    bool noRequestWithin(int milliseconds) {
        if (buffer.find('\n') != std::string::npos) return false;
        fd_set read;
        FD_ZERO(&read); FD_SET(peer, &read);
        timeval timeout{milliseconds / 1000, (milliseconds % 1000) * 1000};
        return select(0, &read, nullptr, nullptr, &timeout) == 0;
    }
    void disconnect() {
        if (peer != INVALID_SOCKET) { closesocket(peer); peer = INVALID_SOCKET; }
    }
};

static bool waitFor(const std::function<bool()>& condition, int milliseconds = 5000) {
    auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    while (std::chrono::steady_clock::now() < until) {
        if (condition()) return true;
        Sleep(10);
    }
    return condition();
}

static void protocolTests() {
    uint8_t hash[32];
    std::string large(1000000, 'a');
    sha256(reinterpret_cast<const uint8_t*>(large.data()), large.size(), hash);
    check("SHA-256 million-byte NIST vector",
        stratum::hexText(hash, 32) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    check("difficulty 1 exact", stratum::difficultyTarget(1) == stratum::compactTarget(0x1d00ffff));
    check("difficulty 2 exact", stratum::difficultyTarget(2) == stratum::compactTarget(0x1c7fff80));
    check("fractional difficulty exact", stratum::difficultyTarget(0.5) == stratum::compactTarget(0x1d01fffe));
    check("difficulty 65536 exact", stratum::difficultyTarget(65536) == stratum::compactTarget(0x1b00ffff));
    auto fractional = stratum::difficultyTarget(1e-6);
    check("fractional target matches Python Fraction exactly",
        stratum::hexText(fractional.data(), 32) ==
        "000f4230bdc0000031c1146eb9d000a23c55600c62fe11023b62f063c9f1f607");
    auto realistic = stratum::difficultyTarget(170000000000000.0);
    check("large difficulty target matches Python Fraction exactly",
        stratum::hexText(realistic.data(), 32) ==
        "00000000000000000001a7dc9a806a3f8bfe4faa55bcf2575c4d5cabb9a0e2a3");
    auto subscription8 = stratum::subscription(stratum::parse("[[],\"1234\",8]"));
    check("CKPool eight-byte extranonce2 supported", subscription8.extra2Size == 8);
    check("small compact exponent", stratum::compactTarget(0x02008000)[31] == 0x80);
    rejects("negative compact rejected", [] { stratum::compactTarget(0x1d80ffff); });
    rejects("overflow compact rejected", [] { stratum::compactTarget(0x23010000); });
    rejects("zero target rejected", [] { stratum::compactTarget(0); });
    rejects("zero difficulty rejected", [] { stratum::difficultyTarget(0); });
    rejects("NaN difficulty rejected", [] { stratum::difficultyTarget(std::numeric_limits<double>::quiet_NaN()); });
    rejects("malformed JSON rejected", [] { stratum::parse("{\"id\":1,}"); });
    rejects("duplicate JSON keys rejected", [] { stratum::parse("{\"id\":1,\"id\":2}"); });
    rejects("trailing JSON rejected", [] { stratum::parse("{}{}"); });
    rejects("nonfinite JSON rejected", [] { stratum::parse("1e9999"); });
    rejects("deep JSON rejected", [] { stratum::parse(std::string(30, '[') + "0" + std::string(30, ']')); });
    rejects("oversized JSON rejected", [] { stratum::parse(std::string(262145, ' ')); });
    rejects("strict hex rejects spaces", [] { stratum::hex("ab cd"); });
    auto escaped = stratum::parse("{\"method\":\"mining.\\u006eotify\",\"id\":null}");
    check("JSON escaped ASCII supported", escaped.at("method").string() == "mining.notify");

    stratum::Subscription sub{{0xaa, 0xbb, 0xcc, 0xdd}, 4};
    stratum::Job job = stratum::job(stratum::parse(jobMessage()).at("params"), 1);
    job.prefix.clear();
    for (int i = 0; i < 256; ++i) job.prefix.push_back(static_cast<uint8_t>(i));
    std::string suffix = "coinbase prefix";
    job.prefix.insert(job.prefix.end(), suffix.begin(), suffix.end());
    job.suffix = stratum::hex("11223344");
    stratum::Hash branch{};
    for (int i = 0; i < 32; ++i) branch[i] = static_cast<uint8_t>(i);
    job.branches.push_back(branch);
    std::vector<uint8_t> extra{0, 0, 0, 1};
    auto header = stratum::header(job, sub, extra);
    stratum::writeLE(header.data() + 76, 0x12345678);
    check("coinbase/merkle/word-endian header matches independent hashlib fixture",
        stratum::hexText(header.data(), header.size()) ==
        "0000002003020100070605040b0a09080f0e0d0c13121110171615141b1a19181f1e1d1c"
        "dd5ef8765ada0026d62ad4fc801a84f5e758229ab80f2ba3ddeb4dc3aea8665a"
        "00000065ffff001d78563412");
    auto digest = stratum::doubleHash(header.data(), header.size());
    std::reverse(digest.begin(), digest.end());
    check("Stratum fixture block hash matches independent hashlib",
        stratum::hexText(digest.data(), digest.size()) ==
        "5dbfdf1187b57a3346f4866f4fa2ec8c6d74b661abfa1a036d1d9d23eca73a08");
    auto submission = stratum::parse(stratum::submit(4, address, job, extra, 0x12345678));
    check("submission fields use correct extra2/time/nonce",
        submission.at("params").at(1).string() == job.id &&
        submission.at("params").at(2).string() == "00000001" &&
        submission.at("params").at(3).string() == "65000000" &&
        submission.at("params").at(4).string() == "12345678");
    auto changed = extra;
    stratum::incrementExtra(changed);
    check("extranonce changes real merkle root", stratum::header(job, sub, changed) != stratum::header(job, sub, extra));
    std::vector<uint8_t> rollover{0, 0xff};
    check("extranonce carry", stratum::incrementExtra(rollover) && rollover == std::vector<uint8_t>({1, 0}));
    rollover = {0xff};
    check("extranonce exhaustion explicit", !stratum::incrementExtra(rollover));
    rejects("bad extranonce length rejected", [&] { stratum::header(job, sub, {0}); });
    rejects("bad subscription size rejected", [] {
        stratum::subscription(stratum::parse("[[],\"abcd\",0]"));
    });
    rejects("malformed job rejected", [] { stratum::job(stratum::parse("[]"), 1); });

    auto scriptHex = [](const std::wstring& address) {
        auto script = bitcoinAddressScript(address);
        return stratum::hexText(script.data(), script.size());
    };
    check("P2PKH payout address produces its locking script",
        scriptHex(L"1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa") ==
        "76a91462e907b15cbf27d5425399ebf6f0fb50ebb88f1888ac");
    check("P2SH payout address produces its locking script",
        scriptHex(L"3J98t1WpEZ73CNmQviecrnyiWrnqRhWNLy") ==
        "a914b472a266d0bd89c13706a4132ccfb16f7c3b9fcb87");
    check("Bech32 payout address produces its locking script",
        scriptHex(L"bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4") ==
        "0014751e76e8199196d454941c45d1b3a323f1433bd6");
    check("Taproot payout address produces its locking script",
        scriptHex(L"bc1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vqzk5jj0") ==
        "512079be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798");
    check("uppercase version-16 witness address produces its locking script",
        scriptHex(L"BC1SW50QGDZ25J") == "6002751e");
    auto payoutJob = stratum::job(stratum::parse(jobMessage()).at("params"), 1);
    auto payoutSub = stratum::subscription(stratum::parse(subscribeReply()).at("result"));
    auto expected = bitcoinAddressScript(std::wstring(address.begin(), address.end()));
    check("valid coinbase pays selected address",
        payout_verify::verifyJob(payoutJob, payoutSub, expected) == 100000000);
    auto wrongScript = bitcoinAddressScript(L"3J98t1WpEZ73CNmQviecrnyiWrnqRhWNLy");
    rejects("coinbase paying a different address is rejected", [&] {
        payout_verify::verifyJob(payoutJob, payoutSub, wrongScript);
    });
    auto zeroPayout = payoutJob;
    std::fill(zeroPayout.suffix.begin() + 5, zeroPayout.suffix.begin() + 13, 0);
    rejects("zero-value matching output is not treated as a payout", [&] {
        payout_verify::verifyJob(zeroPayout, payoutSub, expected);
    });
    auto truncated = payoutJob;
    truncated.suffix.pop_back();
    rejects("truncated coinbase is rejected", [&] { payout_verify::verifyJob(truncated, payoutSub, expected); });
    auto shifted = payoutJob;
    shifted.suffix.insert(shifted.suffix.begin(), shifted.prefix.end() - 3, shifted.prefix.end());
    shifted.prefix.resize(shifted.prefix.size() - 3);
    rejects("extranonce overlapping coinbase structure is rejected", [&] {
        payout_verify::verifyJob(shifted, payoutSub, expected);
    });

    // Reconstruct a real, known block through the same Stratum coinbase path.
    auto genesisTx = stratum::hex(
        "01000000010000000000000000000000000000000000000000000000000000000000000000"
        "ffffffff4d04ffff001d0104455468652054696d65732030332f4a616e2f3230303920436861"
        "6e63656c6c6f72206f6e206272696e6b206f66207365636f6e64206261696c6f757420666f"
        "722062616e6b73ffffffff0100f2052a01000000434104678afdb0fe5548271967f1a67130"
        "b7105cd6a828e03909a67962e0ea1f61deb649f6bc3f4cef38c4f35504e51ec112de5c384"
        "df7ba0b8d578a4c702b6bf11d5fac00000000");
    stratum::Job genesis = job;
    genesis.prev.assign(32, 0);
    genesis.version = 1;
    genesis.time = "495fab29";
    genesis.prefix.assign(genesisTx.begin(), genesisTx.begin() + 1);
    genesis.suffix.assign(genesisTx.begin() + 3, genesisTx.end());
    genesis.branches.clear();
    stratum::Subscription genesisSub{{genesisTx[1]}, 1};
    auto genesisHeader = stratum::header(genesis, genesisSub, {genesisTx[2]});
    stratum::writeLE(genesisHeader.data() + 76, 2083236893);
    auto genesisHash = stratum::doubleHash(genesisHeader.data(), genesisHeader.size());
    std::reverse(genesisHash.begin(), genesisHash.end());
    check("Stratum reconstruction reproduces canonical genesis block",
        stratum::hexText(genesisHash.data(), genesisHash.size()) ==
        "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f");
    check("canonical block meets network target", genesisHash <= genesis.networkTarget);
}

static void candidateReplacementTests() {
    wchar_t directory[MAX_PATH]{}, filename[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, directory) || !GetTempFileNameW(directory, L"bmc", 0, filename))
        throw std::runtime_error("Could not create temporary candidate journal");
    const std::filesystem::path journal(filename);
    auto genesisTx = stratum::hex(
        "01000000010000000000000000000000000000000000000000000000000000000000000000"
        "ffffffff4d04ffff001d0104455468652054696d65732030332f4a616e2f3230303920436861"
        "6e63656c6c6f72206f6e206272696e6b206f66207365636f6e64206261696c6f757420666f"
        "722062616e6b73ffffffff0100f2052a01000000434104678afdb0fe5548271967f1a67130"
        "b7105cd6a828e03909a67962e0ea1f61deb649f6bc3f4cef38c4f35504e51ec112de5c384"
        "df7ba0b8d578a4c702b6bf11d5fac00000000");
    auto job = stratum::job(stratum::parse(jobMessage()).at("params"), 1);
    job.id = "genesis";
    job.prev.assign(32, 0);
    job.version = 1;
    job.time = "495fab29";
    job.prefix.assign(genesisTx.begin(), genesisTx.begin() + 1);
    job.suffix.assign(genesisTx.begin() + 3, genesisTx.end());
    job.branches.clear();
    stratum::Subscription sub{{genesisTx[1]}, 1};
    MiningOptions options;
    options.randomNonceStart = false;
    options.fixedNonceStart = 2083236893u;
    options.quickWorkSwitch = true;
    std::mutex gate;
    std::condition_variable changed;
    bool found = false, release = false;
    std::string observedHash;
    SoloMiner miner;
    SoloWork work(options, [&](const SoloWork::Candidate& candidate) {
        SoloMinerTestAccess::record(miner, candidate, journal);
        std::unique_lock<std::mutex> lock(gate);
        if (found) return;
        observedHash = stratum::hexText(candidate.hash.data(), candidate.hash.size());
        found = true;
        changed.notify_all();
        changed.wait(lock, [&] { return release; });
    });
    work.replace(job, sub);
    {
        std::unique_lock<std::mutex> lock(gate);
        bool observed = changed.wait_for(lock, std::chrono::seconds(5), [&] { return found; });
        check("real genesis network-target hash reaches detection callback", observed &&
            observedHash == "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f");
    }
    job.id = "replacement";
    work.replace(job, sub);
    {
        std::lock_guard<std::mutex> lock(gate);
        release = true;
    }
    changed.notify_all();
    std::deque<SoloWork::Candidate> candidates;
    check("network-target candidate survives replacement during completed batch", waitFor([&] {
        work.poll(candidates);
        return std::any_of(candidates.begin(), candidates.end(),
            [](const SoloWork::Candidate& candidate) { return candidate.job.id == "genesis"; });
    }));
    work.stop();
    auto state = miner.snapshot();
    check("detected block is visible before a pool submission",
        state.blockCandidates == 1 && state.finds.size() == 1 &&
        state.finds.front().outcome == SoloMiner::Find::Outcome::Detected &&
        state.finds.front().hash == observedHash);
    std::ifstream saved(journal, std::ios::binary);
    std::string contents((std::istreambuf_iterator<char>(saved)), std::istreambuf_iterator<char>());
    check("candidate hash and reward address are saved before submission",
        contents.find("Candidate block hash: " + observedHash) != std::string::npos &&
        contents.find("Candidate reward association: " + observedHash + " " + address) != std::string::npos);
    saved.close();
    if (!candidates.empty()) {
        rejects("failed socket send is surfaced", [&] {
            SoloMinerTestAccess::send(miner, candidates.front());
        });
        auto failedSend = miner.snapshot();
        check("failed send preserves detected hash and reports delivery unknown",
            failedSend.blockCandidates == 1 && failedSend.finds.front().id == 4 &&
            failedSend.finds.front().outcome == SoloMiner::Find::Outcome::SendUnknown &&
            failedSend.finds.front().hash == observedHash);
        SoloMiner failedJournal;
        SoloMinerTestAccess::record(failedJournal, candidates.front(), journal / L"invalid");
        auto failed = failedJournal.snapshot();
        check("journal failure is surfaced without preventing submission",
            failed.candidateJournalFailed && failed.blockCandidates == 1 && !failed.finds.empty() &&
            failed.finds.front().hash == observedHash);
    }
    job.id = "queued-genesis";
    SoloWork queued(options);
    queued.replace(job, sub);
    check("network-target candidate reaches worker queue", waitFor([&] {
        return SoloWorkTestAccess::hasCandidate(queued, "queued-genesis");
    }));
    job.id = "new-work";
    queued.replace(job, sub);
    std::deque<SoloWork::Candidate> retained;
    queued.poll(retained);
    check("already queued network-target candidate survives job replacement",
        std::any_of(retained.begin(), retained.end(),
            [](const SoloWork::Candidate& candidate) { return candidate.job.id == "queued-genesis"; }));
    queued.stop();
    if (!DeleteFileW(journal.c_str()))
        throw std::runtime_error("Could not remove temporary candidate journal");
}

static void candidateEndToEndTests() {
    const std::string fixtureAddress = "34qkc2iac6RsyxZVfyE2S5U5WcRsbg2dpK";
    const std::string blockHash = "00000000000000000024fb37364cbf81fd49cc2d51c09c75c35433c3a1945d04";
    const char* branches[] = {
        "9fc661192944aa19aa9a1d097b30f9505aba500634b04d0f6725c0fdbb486cfe",
        "fc11c82a81bb6643061f4790233d7b60cc0c274d6da2bb4d2045c9732d3e347c",
        "cead88cae6a021594288a5b66a8a6f8185b46b0263a1dfe0e812a2d2edae5ed8",
        "dfbbc85cd28576e69070e3b3bc47773b79d482fb9ca2c2759a38125741ad855c",
        "75054df43f09cf983590ae118879cafcdba4b80d3d5f10bfc4d7f73dda5ec8c8",
        "0e04a4ac2f92f28a29b3354343e9ecc5dabb42824e6a7339888700e2752e2abe",
        "cb3ef4235b78101a77599899e7c4bbae3298b9a48e642ae0c5d410df32c18af2",
        "e63ab493fc3f8b250e7ea1fa35d37018307e6bbdccc2ba0bbaf1bc60fdb22086",
        "d8cb1551569162bf9ef9a82f2941c7751aff346a3ce64c807acb4e14f8cf4191",
        "bd38cdda7f3d48ede0d886652a3a297ac4984eba4058c26c1046542d3c897a37",
        "93f5e9398eab3c4c18f7e648f0ac8446440a64c674aa88dfcf3ee872a563afd9",
        "9675668bdc790bdf4b48d283707da980f86ec7cd1ea4c5413afad2f60f42a26f"
    };
    std::string branchJson;
    for (const char* branch : branches) {
        if (!branchJson.empty()) branchJson += ",";
        branchJson += stratum::quote(branch);
    }
    const std::string job = "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"block500000\","
        "\"85eb29197d42740a6bcf4004830883516dcd6675007962060000000000000000\","
        "\"01000000010000000000000000000000000000000000000000000000000000000000000000ffffffff"
        "4b0320a107046f0a385a632f4254432e434f4d2ffabe6d6dbdd0ee86f9a1badfd0aa1b3c9dac8d9"
        "0840cf973f7b2590d6c9adde1a6e0974a01\","
        "\"000000000001283da9a172020000000000ffffffff02c994bb5e0000000017a914228f554bbf766d"
        "6f9cc828de1126e3d35d15e5fe870000000000000000266a24aa21a9ed10109f4b82aa3ed7ec9d"
        "02a2a90246478b3308c8b85daf62fe501d58d05727a400000000\",[" + branchJson +
        "],\"20000000\",\"18009645\",\"5a380a6d\",true]}\n";
    wchar_t directory[MAX_PATH]{}, filename[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, directory) || !GetTempFileNameW(directory, L"bme", 0, filename))
        throw std::runtime_error("Could not create temporary end-to-end journal");
    const std::filesystem::path journal(filename);
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data)) throw std::runtime_error("Winsock startup failed");
    for (bool failJournal : {false, true}) {
        SoloMiner miner;
        MockService mock;
        MiningOptions options;
        options.randomNonceStart = false;
        options.fixedNonceStart = 0x5cfc9955u;
        options.quickWorkSwitch = true;
        miner.start(fixtureAddress, "127.0.0.1", mock.port, options,
                    failJournal ? journal / L"invalid" : journal);
        mock.handshakeRequests(fixtureAddress);
        mock.sendText("{\"id\":1,\"result\":[[],\"00\",1],\"error\":null}\n"
                      "{\"id\":2,\"result\":true,\"error\":null}\n");
        mock.checkDifficultyRequest();
        mock.sendText(job);
        auto submission = mock.request();
        check(failJournal ? "candidate is still submitted when its journal fails" :
                            "real block header is detected and submitted to local service",
            submission.at("method").string() == "mining.submit" &&
            submission.at("params").at(1).string() == "block500000" &&
            submission.at("params").at(4).string() == "5cfc9955");
        auto state = miner.snapshot();
        check("network candidate is recorded before pool acknowledgement",
            state.blockCandidates == 1 && state.candidateJournalFailed == failJournal &&
            !state.finds.empty() && state.finds.front().blockCandidate &&
            state.finds.front().hash == blockHash);
        if (!failJournal) {
            std::ifstream saved(journal, std::ios::binary);
            std::string contents((std::istreambuf_iterator<char>(saved)), std::istreambuf_iterator<char>());
            check("real block hash is on disk before service acknowledgement",
                contents.find("Candidate block hash: " + blockHash) != std::string::npos);
        }
        auto id = static_cast<uint32_t>(submission.at("id").numeric());
        mock.sendText("{\"id\":" + std::to_string(id) + ",\"result\":true,\"error\":null}\n");
        check("actual candidate acknowledgement updates block status", waitFor([&] {
            return miner.snapshot().blockCandidateAccepted == 1;
        }));
        miner.stop();
    }
    WSACleanup();
    if (!DeleteFileW(journal.c_str()))
        throw std::runtime_error("Could not remove temporary end-to-end journal");
}

static void parallelComparisonTests() {
    MiningOptions options;
    options.experimentalNonce = ExperimentalNonce::History;
    options.historyModel = std::make_shared<nonce_model::Model>(std::vector<uint32_t>(1024, 0xa0000000u));
    options.parallelHistoryComparison = true;
    options.quickWorkSwitch = true;
    rejects("simultaneous comparison rejects a single worker", [&] { SoloWork work(options); });
    options.cpuThreads = 2;
    auto job = stratum::job(stratum::parse(jobMessage()).at("params"), 0.000001);
    auto sub = stratum::subscription(stratum::parse(subscribeReply()).at("result"));
    SoloWork work(options);
    work.replace(job, sub);
    std::deque<SoloWork::Candidate> candidates;
    std::array<bool, 2> verified{};
    std::array<std::vector<uint8_t>, 2> extras = {
        std::vector<uint8_t>(sub.extra2Size, 0), std::vector<uint8_t>(sub.extra2Size, 0)};
    stratum::incrementExtra(extras[1]);
    check("simultaneous ranked and random workers use distinct headers and valid hashes", waitFor([&] {
        auto progress = work.poll(candidates);
        for (const auto& candidate : candidates) {
            for (unsigned arm = 0; arm < 2; ++arm) {
                if (candidate.extra2 != extras[arm]) continue;
                auto bytes = stratum::header(candidate.job, sub, candidate.extra2);
                stratum::writeLE(bytes.data() + 76, candidate.nonce);
                auto hash = stratum::doubleHash(bytes.data(), bytes.size());
                std::reverse(hash.begin(), hash.end());
                if (hash == candidate.hash && hash <= job.shareTarget) verified[arm] = true;
            }
        }
        candidates.clear();
        return verified[0] && verified[1] && progress.trials[0].hashes &&
            progress.trials[1].hashes &&
            progress.trials[0].hashes + progress.trials[1].hashes == progress.cpuHashes;
    }));
    work.replace(job, sub);
    check("simultaneous work replacement advances both worker arms", waitFor([&] {
        auto progress = work.poll(candidates);
        bool newCandidate = false;
        for (const auto& candidate : candidates)
            if (candidate.generation == 2 && candidate.extra2 != extras[0] && candidate.extra2 != extras[1])
                newCandidate = true;
        candidates.clear();
        return newCandidate && progress.trials[0].hashes && progress.trials[1].hashes;
    }));
    work.stop();

    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data))
        throw std::runtime_error("Could not start Winsock for simultaneous comparison test");
    {
        SoloMiner miner;
        MockService pool;
        miner.start(address, "127.0.0.1", pool.port, options);
        pool.handshakeRequests();
        pool.authorize();
        pool.sendText("{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[0.000001]}\n" +
                      jobMessage());
        std::array<uint32_t, 2> ids{};
        for (unsigned i = 0; i < 128 && (!ids[0] || !ids[1]); ++i) {
            auto submission = pool.request();
            uint32_t id = static_cast<uint32_t>(submission.at("id").numeric());
            auto extra = stratum::hex(submission.at("params").at(2).string());
            for (unsigned arm = 0; arm < 2; ++arm) {
                if (extra != extras[arm]) continue;
                auto bytes = stratum::header(job, sub, extra);
                stratum::writeLE(bytes.data() + 76, stratum::word(submission.at("params").at(4).string()));
                auto hash = stratum::doubleHash(bytes.data(), bytes.size());
                std::reverse(hash.begin(), hash.end());
                if (submission.at("method").string() == "mining.submit" && hash <= job.shareTarget)
                    ids[arm] = id;
            }
            pool.sendText("{\"id\":" + std::to_string(id) + ",\"result\":true,\"error\":null}\n");
        }
        check("both simultaneous arms submit valid shares and receive acknowledgements", ids[0] && ids[1] &&
            waitFor([&] {
                auto state = miner.snapshot();
                std::array<bool, 2> accepted{};
                for (const auto& find : state.finds)
                    for (unsigned arm = 0; arm < 2; ++arm)
                        if (find.id == ids[arm] && find.outcome == SoloMiner::Find::Outcome::Accepted)
                            accepted[arm] = true;
                return accepted[0] && accepted[1];
            }));
        miner.stop();
    }
    WSACleanup();
}

static void parallelGpuTests() {
    auto devices = GpuMiner::devices();
    if (devices.empty()) throw std::runtime_error("No GPU is available for the simultaneous comparison test");
    unsigned adapter = devices.front().index;
    for (const auto& device : devices)
        if (device.name.find(L"NVIDIA") != std::wstring::npos) adapter = device.index;
    MiningOptions options;
    options.cpuThreads = 1;
    options.useGpu = true;
    options.gpuIndex = adapter;
    options.experimentalNonce = ExperimentalNonce::History;
    options.historyModel = std::make_shared<nonce_model::Model>(std::vector<uint32_t>(1024, 0xa0000000u));
    options.parallelHistoryComparison = true;
    options.quickWorkSwitch = true;
    SoloWork work(options);
    auto job = stratum::job(stratum::parse(jobMessage()).at("params"), 1e30);
    auto sub = stratum::subscription(stratum::parse(subscribeReply()).at("result"));
    work.replace(job, sub);
    std::deque<SoloWork::Candidate> candidates;
    check("CPU and GPU both perform simultaneous ranked and random work", waitFor([&] {
        auto progress = work.poll(candidates);
        candidates.clear();
        return progress.cpuHashes && progress.gpuHashes &&
            progress.trials[0].hashes && progress.trials[1].hashes &&
            progress.trials[0].hashes + progress.trials[1].hashes ==
                progress.cpuHashes + progress.gpuHashes;
    }, 45000));
    work.stop();
}

static void integrationTests() {
    {
        SoloMiner miner;
        MockService mock;
        miner.start(address, "127.0.0.1", mock.port);
        mock.handshakeRequests();
        mock.authorize();
        auto wrongPayout = jobMessage("wrong-payout");
        auto script = wrongPayout.find("62e907b15cbf27d5425399ebf6f0fb50ebb88f18");
        if (script == std::string::npos) throw std::runtime_error("Missing test payout script");
        wrongPayout[script] = '7';
        mock.sendText(wrongPayout);
        check("wrong pool payout stops mining before any hashes",
            waitFor([&] { return !miner.running(); }) &&
            miner.snapshot().phase == SoloMiner::Phase::Error && miner.snapshot().hashes == 0);
        miner.stop();
    }
    {
        SoloMiner miner;
        MockService mock;
        miner.start(address, "127.0.0.1", mock.port);
        mock.handshakeRequests();
        mock.authorize();
        mock.sendText("{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[1e30]}\n" +
            jobMessage("valid-payout"));
        check("valid pool payout allows mining", waitFor([&] { return miner.snapshot().hashes > 0; }));
        auto wrongPayout = jobMessage("replacement-wrong-payout");
        auto script = wrongPayout.find("62e907b15cbf27d5425399ebf6f0fb50ebb88f18");
        if (script == std::string::npos) throw std::runtime_error("Missing test payout script");
        wrongPayout[script] = '7';
        mock.sendText(wrongPayout);
        check("wrong payout in replacement job stops an active miner",
            waitFor([&] { return !miner.running(); }) &&
            miner.snapshot().phase == SoloMiner::Phase::Error);
        miner.stop();
    }
    {
        NonceRange range;
        uint32_t first = 0, count = 0;
        range.reset(UINT32_MAX - 1, false);
        check("ordinary range ends at uint32 limit",
            range.take(10, first, count) && first == UINT32_MAX - 1 && count == 2 &&
            !range.take(10, first, count));
        range.reset(UINT32_MAX - 1, true);
        bool wraps = range.take(10, first, count) && first == UINT32_MAX - 1 && count == 2 &&
            range.take(3, first, count) && first == 0 && count == 3 &&
            range.take(UINT32_MAX, first, count) && first == 3 && count == UINT32_MAX - 4 &&
            !range.take(1, first, count);
        check("full cycle wraps once without overlap or omissions", wraps);
        check("clock nonce matches independent 64-bit mixing vector",
            clockNonce(1700000000000000000ULL) == 2738276576u);
        bool rejectedEmptyBatch = false;
        try { range.take(0, first, count); }
        catch (const std::invalid_argument&) { rejectedEmptyBatch = true; }
        check("zero-length nonce batch rejected", rejectedEmptyBatch);
    }
    {
        std::vector<uint32_t> nonces(1024, 0x80000000u);
        std::fill(nonces.begin(), nonces.begin() + 768, 0xff123456u);
        nonce_model::Model model(nonces);
        check("history ranking trains chronologically without held-out leakage",
            model.order[0] == 255 && model.counts[128] == 0 &&
            model.training == 768 && model.heldOut == 256 && model.heldOutTopQuarter == 0);
        nonce_model::Range ranked;
        std::mt19937_64 engine(123);
        check("history ordering starts at learned range plus job offset",
            ranked.reset(model, false, 0xffffffu, engine) == UINT32_MAX);
        uint32_t first = 0, count = 0;
        uint64_t total = 0;
        std::array<uint64_t, 256> covered{};
        bool disjoint = true;
        while (ranked.take(UINT32_MAX, first, count)) {
            total += count;
            covered[first >> 24] += count;
            if (!count || uint64_t(first & 0xffffffu) + count > (uint64_t(1) << 24))
                disjoint = false;
        }
        check("ranked cycle covers all 2^32 nonces exactly across every uint32 boundary",
            disjoint && total == (uint64_t(1) << 32) &&
            std::all_of(covered.begin(), covered.end(), [](uint64_t n) { return n == (uint64_t(1) << 24); }));
        bool rejectedEmptyBatch = false;
        try { ranked.take(0, first, count); }
        catch (const std::invalid_argument&) { rejectedEmptyBatch = true; }
        check("ranked zero batch rejected", rejectedEmptyBatch);
        nonce_model::Range control;
        control.reset(model, true, 0, engine);
        std::vector<unsigned> controlOrder;
        while (control.take(UINT32_MAX, first, count)) controlOrder.push_back(first >> 24);
        auto sorted = controlOrder;
        std::sort(sorted.begin(), sorted.end());
        check("randomized control also searches every bin once with a different ordering",
            sorted.size() == 256 && std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end() &&
            !std::equal(controlOrder.begin(), controlOrder.end(), model.order.begin()));
        MiningOptions missingModel;
        missingModel.experimentalNonce = ExperimentalNonce::History;
        rejects("history mode never silently falls back without a dataset", [&] { SoloWork work(missingModel); });
    }
    for (auto mode : {ExperimentalNonce::Genesis, ExperimentalNonce::Clock}) {
        MiningOptions options;
        options.experimentalNonce = mode;
        options.fullNonceCycle = true;
        options.quickWorkSwitch = true;
        SoloWork work(options);
        auto job = stratum::job(stratum::parse(jobMessage()).at("params"), 0.00001);
        auto sub = stratum::subscription(stratum::parse(subscribeReply()).at("result"));
        uint32_t start = work.replace(job, sub);
        if (mode == ExperimentalNonce::Genesis)
            check("historical mode uses the genesis nonce even if it is in the old registry",
                start == 2083236893u);
        std::deque<SoloWork::Candidate> candidates;
        bool verified = false;
        check(mode == ExperimentalNonce::Genesis ? "historical mode hashes and yields a valid candidate" :
              "clock mode hashes and yields a valid candidate", waitFor([&] {
            auto progress = work.poll(candidates);
            for (const auto& candidate : candidates) {
                auto bytes = stratum::header(candidate.job, sub, candidate.extra2);
                stratum::writeLE(bytes.data() + 76, candidate.nonce);
                auto hash = stratum::doubleHash(bytes.data(), bytes.size());
                std::reverse(hash.begin(), hash.end());
                uint32_t distance = candidate.nonce - start;
                if (candidate.extra2 == std::vector<uint8_t>(sub.extra2Size, 0) &&
                    distance < progress.cpuHashes && hash == candidate.hash && hash <= job.shareTarget)
                    verified = true;
            }
            candidates.clear();
            return verified;
        }));
        work.stop();
    }
    {
        MiningOptions options;
        options.experimentalNonce = ExperimentalNonce::History;
        options.historyModel = std::make_shared<nonce_model::Model>(std::vector<uint32_t>(1024, 0xa0000000u));
        options.quickWorkSwitch = true;
        SoloWork work(options);
        auto job = stratum::job(stratum::parse(jobMessage()).at("params"), 0.00001);
        auto sub = stratum::subscription(stratum::parse(subscribeReply()).at("result"));
        std::deque<SoloWork::Candidate> candidates;
        bool verified = false;
        for (int i = 0; i < 2; ++i) {
            work.replace(job, sub);
            auto before = work.poll(candidates).cpuHashes;
            check("history A/B header trial performs actual hashes", waitFor([&] {
                auto progress = work.poll(candidates);
                for (const auto& candidate : candidates) {
                    auto bytes = stratum::header(candidate.job, sub, candidate.extra2);
                    stratum::writeLE(bytes.data() + 76, candidate.nonce);
                    auto hash = stratum::doubleHash(bytes.data(), bytes.size());
                    std::reverse(hash.begin(), hash.end());
                    if (hash == candidate.hash && hash <= job.shareTarget) verified = true;
                }
                candidates.clear();
                return progress.cpuHashes > before + 16384 && verified;
            }));
        }
        auto progress = work.poll(candidates);
        check("ranked/control diagnostics account for all optimized CPU work and target-normalized expectations",
            progress.trials[0].hashes && progress.trials[1].hashes &&
            progress.trials[0].hashes + progress.trials[1].hashes == progress.cpuHashes &&
            progress.trials[0].workerSeconds > 0 && progress.trials[1].workerSeconds > 0 &&
            progress.trials[0].expectedHits > 0 && progress.trials[1].expectedHits > 0 && verified);
        work.stop();
    }
    parallelComparisonTests();
    {
        MiningOptions options;
        options.randomNonceStart = false;
        options.fixedNonceStart = 2083236893u;
        SoloWork work(options);
        auto job = stratum::job(stratum::parse(jobMessage()).at("params"), 1e30);
        auto sub = stratum::subscription(stratum::parse(subscribeReply()).at("result"));
        check("fixed start is exact even when a historical header used the same nonce",
            work.replace(job, sub) == options.fixedNonceStart);
        work.stop();
    }
    {
        SoloMiner miner;
        rejects("zero CPU with GPU off rejected before connecting", [&] {
            miner.start(address, "127.0.0.1", "1", MiningOptions{0, false, 0});
        });
        rejects("excessive CPU count rejected before connecting", [&] {
            miner.start(address, "127.0.0.1", "1",
                MiningOptions{std::max(1u, std::thread::hardware_concurrency()) + 1, false, 0});
        });
    }
    {
        unsigned count = std::min(3u, std::max(1u, std::thread::hardware_concurrency()));
        SoloWork work(MiningOptions{count, false, 0});
        std::deque<SoloWork::Candidate> candidates;
        Sleep(50);
        check("CPU workers wait for authorized work", work.poll(candidates).cpuHashes == 0);
        auto job = stratum::job(stratum::parse(jobMessage()).at("params"), 0.00001);
        auto sub = stratum::subscription(stratum::parse(subscribeReply()).at("result"));
        work.replace(job, sub);
        std::set<std::string> unique;
        bool duplicate = false;
        check("all selected CPU workers contribute", waitFor([&] {
            auto progress = work.poll(candidates);
            for (const auto& candidate : candidates) {
                std::string key = stratum::hexText(candidate.extra2.data(), candidate.extra2.size()) + ":" +
                    std::to_string(candidate.nonce);
                if (!unique.insert(key).second) duplicate = true;
                auto bytes = stratum::header(candidate.job, sub, candidate.extra2);
                stratum::writeLE(bytes.data() + 76, candidate.nonce);
                auto hash = stratum::doubleHash(bytes.data(), bytes.size());
                std::reverse(hash.begin(), hash.end());
                check("CPU worker candidate matches actual header and target",
                    hash == candidate.hash && hash <= job.shareTarget);
            }
            candidates.clear();
            bool participation = progress.workerHashes.size() == count &&
                std::all_of(progress.workerHashes.begin(), progress.workerHashes.end(), [](uint64_t n) { return n > 0; });
            return participation && unique.size() >= 3;
        }));
        check("parallel workers allocate non-overlapping nonce ranges", !duplicate);
        job.id = "replacement";
        work.replace(job, sub);
        check("work replacement discards old queued candidates", waitFor([&] {
            work.poll(candidates);
            bool replaced = !candidates.empty();
            for (const auto& candidate : candidates) {
                if (candidate.job.id != "replacement") return false;
            }
            candidates.clear();
            return replaced;
        }));
        work.stop();
    }
    {
        auto devices = GpuMiner::devices();
        if (!devices.empty()) {
            unsigned adapter = devices.front().index;
            for (const auto& device : devices)
                if (device.name.find(L"NVIDIA") != std::wstring::npos) adapter = device.index;
            for (unsigned cpu : {0u, std::min(2u, std::max(1u, std::thread::hardware_concurrency()))}) {
                SoloMiner miner;
                MockService mock;
                ResourceUsage usage;
                usage.sample();
                MiningOptions options{cpu, true, adapter};
                options.experimentalNonce = cpu ? ExperimentalNonce::History : ExperimentalNonce::Genesis;
                if (cpu) options.historyModel = std::make_shared<nonce_model::Model>(
                    std::vector<uint32_t>(1024, 0x90000000u));
                options.fullNonceCycle = true;
                options.quickWorkSwitch = cpu == 0;
                miner.start(address, "127.0.0.1", mock.port, options);
                mock.handshakeRequests();
                mock.authorize();
                mock.sendText("{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[1e30]}\n" +
                    jobMessage("gpu"));
                auto initializing = std::chrono::steady_clock::now();
                check(cpu ? "history-ranked mixed CPU/GPU workers contribute real hashes" : "GPU-only solo worker hashes actual work",
                    waitFor([&] {
                        auto state = miner.snapshot();
                        return state.gpuHashes > 0 && (cpu == 0 || state.cpuHashes > 0);
                    }, 60000));
                printf("GPU cold shader compilation and first work: %.2f seconds\n",
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - initializing).count());
                Sleep(1100);
                auto sample = usage.sample();
                if (!sample.gpuValid) {
                    Sleep(1100);
                    sample = usage.sample();
                }
                check("app CPU usage is measured and normalized to whole PC",
                    sample.cpuValid && sample.cpu >= 0 && sample.cpu <= 100);
                check("GPU usage on this machine is actually measured during GPU hashing",
                    sample.gpuValid && sample.gpu > 0 && sample.gpu <= 100);
                printf("Hardware usage: CPU %.1f%%, GPU %.1f%% (%ls)\n",
                    sample.cpu, sample.gpu, sample.gpuValid ? L"measured" : sample.gpuStatus.c_str());
                auto state = miner.snapshot();
                check("total hash count equals CPU plus GPU work", state.hashes == state.cpuHashes + state.gpuHashes);
                if (cpu) check("history A/B diagnostics include both actual CPU and GPU work",
                    state.trials[0].hashes + state.trials[1].hashes == state.hashes);
                if (!cpu) check("GPU-only does not count CPU verification as mining hashes", state.cpuHashes == 0);
                mock.sendText("{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[0.0001]}\n" +
                    jobMessage("gpu-share"));
                auto share = mock.request();
                auto shareWork = stratum::job(stratum::parse(jobMessage("gpu-share")).at("params"), 0.0001);
                auto sub = stratum::subscription(stratum::parse(subscribeReply()).at("result"));
                auto bytes = stratum::header(shareWork, sub, stratum::hex(share.at("params").at(2).string()));
                stratum::writeLE(bytes.data() + 76, stratum::word(share.at("params").at(4).string()));
                auto hash = stratum::doubleHash(bytes.data(), bytes.size());
                std::reverse(hash.begin(), hash.end());
                check(cpu ? "mixed worker share submission satisfies actual target" : "GPU-only share submission satisfies actual target",
                    share.at("method").string() == "mining.submit" &&
                    share.at("params").at(1).string() == "gpu-share" && hash <= shareWork.shareTarget);
                int id = static_cast<int>(share.at("id").numeric());
                mock.sendText("{\"id\":" + std::to_string(id) + ",\"result\":true,\"error\":null}\n");
                check("GPU session processes share acknowledgement", waitFor([&] { return miner.snapshot().accepted == 1; }));
                auto started = std::chrono::steady_clock::now();
                miner.stop();
                check("Stop joins all CPU and GPU workers within one second",
                    std::chrono::steady_clock::now() - started < std::chrono::seconds(1) && !miner.running());
                auto count = miner.snapshot().hashes;
                Sleep(100);
                check("no CPU/GPU mining remains after Stop", miner.snapshot().hashes == count);
            }
        } else printf("[SKIP] GPU integration: no DirectCompute adapter\n");
    }
    {
        SoloMiner miner;
        MockService mock;
        miner.start(address, "127.0.0.1", mock.port, MiningOptions{0, true, UINT_MAX});
        check("GPU initialization failure stops visibly without CPU fallback",
            waitFor([&] { return !miner.running(); }) && miner.snapshot().status == "SOLO ERROR - see log" &&
            miner.snapshot().hashes == 0);
    }
    {
        SoloMiner miner;
        MockService mock;
        miner.start(address, "127.0.0.1", mock.port);
        mock.handshakeRequests();
        mock.authorize();
        mock.sendText("{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[0.000001]}\n" + jobMessage());
        auto first = mock.request();
        auto second = mock.request();
        auto firstId = std::to_string(static_cast<unsigned>(first.at("id").numeric()));
        auto secondId = std::to_string(static_cast<unsigned>(second.at("id").numeric()));
        mock.sendText("{\"id\":" + secondId + ",\"result\":true,\"error\":null}\n"
            "{\"id\":" + firstId + ",\"result\":false,\"error\":[21,\"Stale\",null]}\n");
        check("out-of-order responses remain correlated by submission ID", waitFor([&] {
            auto state = miner.snapshot();
            bool firstRejected = false, secondAccepted = false;
            for (const auto& find : state.finds) {
                if (find.id == static_cast<uint32_t>(first.at("id").numeric()))
                    firstRejected = find.outcome == SoloMiner::Find::Outcome::Rejected;
                if (find.id == static_cast<uint32_t>(second.at("id").numeric()))
                    secondAccepted = find.outcome == SoloMiner::Find::Outcome::Accepted;
            }
            return state.accepted == 1 && state.rejected == 1 &&
                state.submitted == state.accepted + state.rejected + state.pending &&
                firstRejected && secondAccepted;
        }));
        auto third = mock.request();
        auto thirdId = std::to_string(static_cast<unsigned>(third.at("id").numeric()));
        mock.sendText("{\"id\":" + thirdId + ",\"result\":null,\"error\":null}\n");
        check("malformed acknowledgement stops with unknown outcome instead of inventing a rejection",
            waitFor([&] { return !miner.running(); }) &&
            miner.snapshot().accepted == 1 && miner.snapshot().rejected == 1 && miner.snapshot().pending > 0);
        miner.stop();
    }
    {
        SoloMiner miner;
        MockService mock;
        miner.start(address, "127.0.0.1", mock.port);
        mock.handshakeRequests();
        std::string communicationEvents;
        auto readState = [&] {
            auto state = miner.snapshot();
            for (const auto& event : state.messages) communicationEvents += event + "\n";
            return state;
        };
        check("backend reports authorizing connection stage",
            waitFor([&] { return readState().phase == SoloMiner::Phase::Authorizing; }));
        // Fragmented subscription; work arrives before authorization completes.
        auto reply = subscribeReply();
        mock.sendText(reply.substr(0, 17));
        Sleep(20);
        mock.sendText(reply.substr(17) +
            "{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[0.000001]}\n" + jobMessage());
        Sleep(100);
        check("no hashing before authorization", readState().hashes == 0);
        check("difficulty request waits for authorization", mock.noRequestWithin(150));
        mock.sendText("{\"id\":2,\"result\":true,\"error\":null}\n");
        mock.checkDifficultyRequest();
        mock.sendText("{\"id\":3,\"result\":null,\"error\":[-32601,\"Unsupported\",null]}\n");
        auto share = mock.request();
        check("real mining.submit sent", share.at("method").string() == "mining.submit");
        check("backend reports real mining phase and outstanding acknowledgements",
            waitFor([&] {
                auto state = readState();
                return state.phase == SoloMiner::Phase::Mining && state.pending > 0 &&
                    state.submitted == state.accepted + state.rejected + state.pending;
            }));
        auto traffic = readState();
        check("actual socket traffic and received job are counted",
            traffic.bytesSent > 0 && traffic.bytesReceived > 0 && traffic.jobs > 0 &&
            traffic.lastReceive != std::chrono::steady_clock::time_point{});
        check("starting nonce is recorded for the received job",
            communicationEvents.find("New job starting nonce: ") != std::string::npos);
        auto work = stratum::job(stratum::parse(jobMessage()).at("params"), 0.000001);
        auto sub = stratum::subscription(stratum::parse(subscribeReply()).at("result"));
        auto extra = stratum::hex(share.at("params").at(2).string());
        auto bytes = stratum::header(work, sub, extra);
        stratum::writeLE(bytes.data() + 76, stratum::word(share.at("params").at(4).string()));
        auto hash = stratum::doubleHash(bytes.data(), bytes.size());
        std::reverse(hash.begin(), hash.end());
        check("submitted hash actually meets assigned share target", hash <= work.shareTarget);
        check("ordinary share is not network block", hash > work.networkTarget);
        int id = static_cast<int>(share.at("id").numeric());
        check("submission history identifies the actual request",
            communicationEvents.find("Share submission #" + std::to_string(id) + " sent") != std::string::npos);
        check("find list identifies the pending share", [&] {
            auto state = readState();
            return std::any_of(state.finds.begin(), state.finds.end(), [id](const SoloMiner::Find& find) {
                return find.id == static_cast<uint32_t>(id) && !find.blockCandidate &&
                    find.outcome == SoloMiner::Find::Outcome::Pending;
            });
        }());
        mock.sendText("{\"id\":" + std::to_string(id) + ",\"result\":true,\"error\":null}\n");
        check("accepted acknowledgement counted", waitFor([&] { return readState().accepted == 1; }));
        check("find list updates that share to accepted", [&] {
            auto state = readState();
            return std::any_of(state.finds.begin(), state.finds.end(), [id](const SoloMiner::Find& find) {
                return find.id == static_cast<uint32_t>(id) && find.outcome == SoloMiner::Find::Outcome::Accepted;
            });
        }());
        check("accepted response is correlated to submission",
            communicationEvents.find("Share #" + std::to_string(id) + " accepted by service after ") != std::string::npos);
        share = mock.request();
        id = static_cast<int>(share.at("id").numeric());
        mock.sendText("{\"id\":" + std::to_string(id) +
            ",\"result\":false,\"error\":[23,\"Low difficulty\",null]}\n"
            "{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[1e30]}\n" +
            jobMessage("replacement", true));
        check("clean replacement and rejection handled", waitFor([&] {
            auto state = readState();
            return state.jobs >= 2 && state.rejected == 1;
        }));
        check("rejected response includes submission ID and service reason",
            communicationEvents.find("Share #" + std::to_string(id) + " rejected by service after ") != std::string::npos &&
            communicationEvents.find("code 23: Low difficulty") != std::string::npos);
        check("find list updates rejected share with reason", [&] {
            auto state = readState();
            return std::any_of(state.finds.begin(), state.finds.end(), [id](const SoloMiner::Find& find) {
                return find.id == static_cast<uint32_t>(id) && find.outcome == SoloMiner::Find::Outcome::Rejected &&
                    find.detail.find("Low difficulty") != std::string::npos;
            });
        }());
        auto before = miner.snapshot().hashes;
        check("continues hashing after accepted share", waitFor([&] { return miner.snapshot().hashes > before; }));
        auto start = std::chrono::steady_clock::now();
        miner.stop();
        check("Stop interrupts mining within one second",
            std::chrono::steady_clock::now() - start < std::chrono::seconds(1) && !miner.running());
    }
    {
        SoloMiner miner;
        MockService mock;
        miner.start(address, "127.0.0.1", mock.port);
        mock.handshakeRequests();
        mock.authorize();
        std::string burst;
        for (int i = 0; i < 250; ++i)
            burst += "{\"id\":null,\"method\":\"client.show_message\",\"params\":[\"test\"]}\n";
        mock.sendText(burst);
        Sleep(1200);
        check("communication queue overflow is counted instead of silent",
            miner.snapshot().messagesDropped > 0);
        miner.stop();
    }
    {
        SoloMiner miner;
        MockService mock;
        miner.start(address, "127.0.0.1", mock.port);
        mock.handshakeRequests();
        mock.sendText(subscribeReply() + "{\"id\":2,\"result\":false,\"error\":[24,\"Unauthorized\",null]}\n");
        check("authorization rejection stops and surfaces error", waitFor([&] { return !miner.running(); }) &&
            miner.snapshot().status == "SOLO ERROR - see log");
        check("authorization rejection never hashes", miner.snapshot().hashes == 0);
    }
    {
        SoloMiner miner;
        MockService mock;
        miner.start(address, "127.0.0.1", mock.port);
        mock.handshakeRequests();
        mock.authorize();
        mock.sendText("{\"id\":null,\"method\":\"mining.notify\",\"params\":[]}\n");
        check("malformed work stops session explicitly", waitFor([&] { return !miner.running(); }) &&
            miner.snapshot().status == "SOLO ERROR - see log");
    }
    {
        SoloMiner miner;
        MockService mock;
        miner.start(address, "127.0.0.1", mock.port);
        mock.handshakeRequests();
        mock.authorize();
        mock.sendText(jobMessage());
        check("real work hashes before disconnect", waitFor([&] { return miner.snapshot().hashes > 0; }));
        mock.disconnect();
        check("disconnect stops hashing", waitFor([&] { return !miner.running(); }) &&
            miner.snapshot().status == "SOLO ERROR - see log");
        auto count = miner.snapshot().hashes;
        Sleep(100);
        check("no background hashing or automatic reconnect", miner.snapshot().hashes == count && !miner.running());
        MockService second;
        miner.start(address, "127.0.0.1", second.port);
        second.handshakeRequests();
        second.authorize();
        second.sendText(jobMessage("restart"));
        check("explicit restart after disconnect works", waitFor([&] { return miner.snapshot().hashes > 0; }));
        miner.stop();
    }
    {
        SoloMiner miner;
        MockService mock;
        miner.start(address, "127.0.0.1", mock.port);
        mock.handshakeRequests();
        auto start = std::chrono::steady_clock::now();
        miner.stop();
        check("Stop interrupts idle handshake within one second",
            std::chrono::steady_clock::now() - start < std::chrono::seconds(1));
    }
    {
        SoloMiner miner;
        MockService mock;
        miner.start(address, "127.0.0.1", mock.port);
        mock.handshakeRequests();
        mock.authorize();
        mock.sendText("{\"id\":null,\"method\":\"client.reconnect\",\"params\":[\"other.example\",4444,0]}\n");
        check("server redirect stops instead of silently changing payout service",
            waitFor([&] { return !miner.running(); }) && miner.snapshot().status == "SOLO ERROR - see log");
    }
    {
        SoloMiner miner;
        MockService mock;
        miner.start(address, "127.0.0.1", mock.port);
        mock.handshakeRequests();
        mock.authorize();
        mock.sendText(jobMessage("older") + jobMessage("newer", false));
        check("non-clean replacement also uses latest work", waitFor([&] {
            return miner.snapshot().jobs >= 2;
        }));
        mock.sendText("{\"id\":null,\"method\":\"mining.set_extranonce\",\"params\":[\"1234\",4]}\n");
        check("unsupported extranonce update stops explicitly",
            waitFor([&] { return !miner.running(); }) && miner.snapshot().status == "SOLO ERROR - see log");
    }
    {
        SoloMiner miner;
        rejects("invalid payout address never connects", [&] { miner.start("not-an-address"); });
        check("invalid address leaves miner stopped", !miner.running());
    }
}

static void chainLookupTests() {
    const std::string hash(64, 'a');
    auto responses = [](const std::string& status, const std::string& tip) {
        return [status, tip](const std::wstring& path) -> chain_lookup::Response {
            return {200, path.find(L"/status") != std::wstring::npos ? status : tip};
        };
    };
    auto initial = chain_lookup::check(hash, responses("{\"in_best_chain\":true,\"height\":100}", "100"));
    auto almost = chain_lookup::check(hash, responses("{\"in_best_chain\":true,\"height\":100}", "199"));
    auto mature = chain_lookup::check(hash, responses("{\"in_best_chain\":true,\"height\":100}", "200"));
    check("chain check counts later blocks instead of the block itself",
        initial.state == chain_lookup::Result::State::InBestChain && initial.laterBlocks == 0 &&
        almost.state == chain_lookup::Result::State::InBestChain && almost.laterBlocks == 99 &&
        mature.state == chain_lookup::Result::State::InBestChain && mature.laterBlocks == 100);
    auto orphan = chain_lookup::check(hash, responses("{\"in_best_chain\":false}", "200"));
    check("chain reorganization is not mistaken for a confirmed block",
        orphan.state == chain_lookup::Result::State::Orphaned);
    auto missing = chain_lookup::check(hash, [](const std::wstring&) -> chain_lookup::Response { return {404, ""}; });
    check("unseen block is not assumed rejected", missing.state == chain_lookup::Result::State::NotFound);
    rejects("explorer HTTP errors remain explicit", [&] {
        chain_lookup::check(hash, [](const std::wstring&) -> chain_lookup::Response { return {503, ""}; });
    });
    rejects("explorer invalid height is rejected", [&] {
        chain_lookup::check(hash, responses("{\"in_best_chain\":true,\"height\":100.5}", "200"));
    });
    rejects("malformed explorer status is rejected", [&] {
        chain_lookup::check(hash, responses("{\"in_best_chain\":\"yes\"}", "200"));
    });
    rejects("tip behind candidate is not shown as confirmations", [&] {
        chain_lookup::check(hash, responses("{\"in_best_chain\":true,\"height\":200}", "100"));
    });
    rejects("invalid block hash never reaches explorer", [&] {
        chain_lookup::check("bad", responses("", ""));
    });
}

static void solverIntegrationTests() {
    const wchar_t* mock = _wgetenv(L"SOLVER_TEST_EXE");
    if (!mock || !*mock) throw std::runtime_error("SOLVER_TEST_EXE must identify the mock solver executable");
    MiningOptions options;
    options.experimentalNonce = ExperimentalNonce::History;
    options.historyModel = std::make_shared<nonce_model::Model>(
        std::vector<uint32_t>(1024, 0xa0000000u));
    options.quickWorkSwitch = true;
    options.solverExperiment = true;
    options.solver.executable = mock;
    options.solver.script = L"--mock-find";
    options.solver.wallTimeoutMs = 10000;
    auto job = stratum::job(stratum::parse(jobMessage()).at("params"), 0.000001);
    auto sub = stratum::subscription(stratum::parse(subscribeReply()).at("result"));
    SoloWork work(options);
    work.replace(job, sub);
    std::deque<SoloWork::Candidate> candidates;
    bool solverCandidate = false, regularWork = false, diagnostic = false;
    check("solver candidate and ordinary mining use separate extranonces and exact targets", waitFor([&] {
        auto progress = work.poll(candidates);
        regularWork = regularWork || progress.cpuHashes > 0;
        for (const auto& message : progress.solverMessages)
            if (message.find("Solver research: sat") != std::string::npos) diagnostic = true;
        for (const auto& candidate : candidates) {
            if (candidate.extra2 != std::vector<uint8_t>(sub.extra2Size, 0)) continue;
            auto header = stratum::header(candidate.job, sub, candidate.extra2);
            stratum::writeLE(header.data() + 76, candidate.nonce);
            auto hash = stratum::doubleHash(header.data(), header.size());
            std::reverse(hash.begin(), hash.end());
            solverCandidate = hash == candidate.hash && hash <= job.shareTarget &&
                (candidate.nonce >> 24) == 0xa0;
        }
        candidates.clear();
        return solverCandidate && regularWork && diagnostic;
    }, 10000));
    work.stop();

    options.cpuThreads = 2;
    options.parallelHistoryComparison = true;
    {
        SoloWork combined(options);
        combined.replace(job, sub);
        std::array<bool, 3> found{};
        check("solver, ranked and random workers use three distinct headers", waitFor([&] {
            auto progress = combined.poll(candidates);
            for (const auto& candidate : candidates) {
                std::vector<uint8_t> expected(sub.extra2Size, 0);
                for (unsigned arm = 0; arm < found.size(); ++arm) {
                    if (candidate.extra2 == expected) found[arm] = true;
                    stratum::incrementExtra(expected);
                }
            }
            candidates.clear();
            return found[0] && found[1] && found[2] &&
                progress.trials[0].hashes && progress.trials[1].hashes;
        }, 10000));
        combined.stop();
    }
    options.cpuThreads = 1;
    options.parallelHistoryComparison = false;

    {
        SoloMiner miner;
        MockService pool;
        miner.start(address, "127.0.0.1", pool.port, options);
        pool.handshakeRequests();
        pool.authorize();
        pool.sendText("{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[0.000001]}\n" +
                      jobMessage());
        uint32_t solverId = 0;
        bool validSolverShare = false;
        for (unsigned i = 0; i < 128 && !solverId; ++i) {
            auto submission = pool.request();
            uint32_t id = static_cast<uint32_t>(submission.at("id").numeric());
            auto extra = stratum::hex(submission.at("params").at(2).string());
            if (extra == std::vector<uint8_t>(sub.extra2Size, 0)) {
                auto bytes = stratum::header(job, sub, extra);
                stratum::writeLE(bytes.data() + 76, stratum::word(submission.at("params").at(4).string()));
                auto hash = stratum::doubleHash(bytes.data(), bytes.size());
                std::reverse(hash.begin(), hash.end());
                validSolverShare = submission.at("method").string() == "mining.submit" &&
                    hash <= job.shareTarget;
                solverId = id;
            }
            pool.sendText("{\"id\":" + std::to_string(id) + ",\"result\":true,\"error\":null}\n");
        }
        check("solver candidate is submitted over Stratum and accepted response is correlated",
            solverId && validSolverShare && waitFor([&] {
                auto state = miner.snapshot();
                return std::any_of(state.finds.begin(), state.finds.end(), [&](const SoloMiner::Find& find) {
                    return find.id == solverId && find.outcome == SoloMiner::Find::Outcome::Accepted;
                });
            }));
        miner.stop();
    }

    options.solver.script = L"--mock-sleep";
    SoloWork cancellable(options);
    cancellable.replace(job, sub);
    Sleep(200);
    auto before = std::chrono::steady_clock::now();
    cancellable.replace(job, sub);
    Sleep(200);
    cancellable.stop();
    check("solver job replacement and stop terminate the child promptly",
        std::chrono::steady_clock::now() - before < std::chrono::seconds(3));

    options.solver.script = L"--mock-failure";
    SoloWork failing(options);
    failing.replace(job, sub);
    bool surfaced = false;
    check("solver child failure is surfaced instead of silently falling back", waitFor([&] {
        try { failing.poll(candidates); }
        catch (const std::runtime_error& error) {
            surfaced = std::string(error.what()).find("Solver experiment failed") != std::string::npos;
        }
        return surfaced;
    }));
    failing.stop();

    const wchar_t* python = _wgetenv(L"SOLVER_TEST_PYTHON");
    const wchar_t* script = _wgetenv(L"SOLVER_TEST_SCRIPT");
    if (!python || !*python || !script || !*script)
        throw std::runtime_error("SOLVER_TEST_PYTHON and SOLVER_TEST_SCRIPT are required");
    options.solver.executable = python;
    options.solver.script = script;
    options.solver.solverTimeoutMs = 1000;
    options.solver.wallTimeoutMs = 5000;
    job = stratum::job(stratum::parse(jobMessage()).at("params"), 1e30);
    SoloWork real(options);
    real.replace(job, sub);
    bool reported = false, regularProgress = false;
    check("actual Z3 experiment reports a bounded result while ordinary hashing continues", waitFor([&] {
        auto progress = real.poll(candidates);
        regularProgress = regularProgress || progress.cpuHashes > 0;
        for (const auto& message : progress.solverMessages)
            if (message.find("Solver research: unknown") != std::string::npos ||
                message.find("Solver research: timeout") != std::string::npos ||
                message.find("Solver research: unsat") != std::string::npos)
                reported = true;
        candidates.clear();
        return reported && regularProgress;
    }, 10000));
    real.stop();
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--candidate-regression") {
        try { candidateReplacementTests(); candidateEndToEndTests(); }
        catch (const std::exception& error) {
            printf("[FAIL] Candidate regression: %s\n", error.what());
            ++failures;
        }
        return failures ? 1 : 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--parallel-gpu") {
        try { parallelGpuTests(); }
        catch (const std::exception& error) {
            printf("[FAIL] Parallel GPU comparison: %s\n", error.what());
            ++failures;
        }
        return failures ? 1 : 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--parallel-comparison") {
        try { parallelComparisonTests(); }
        catch (const std::exception& error) {
            printf("[FAIL] Parallel comparison: %s\n", error.what());
            ++failures;
        }
        return failures ? 1 : 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--solver-integration") {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data)) return 1;
        try { solverIntegrationTests(); }
        catch (const std::exception& error) {
            printf("[FAIL] Solver integration: %s\n", error.what());
            ++failures;
        }
        WSACleanup();
        return failures ? 1 : 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--explorer-live") {
        try {
            auto result = chain_lookup::check(
                "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f",
                chain_lookup::fetchPublic);
            check("live explorer returns genesis in best chain with mature depth",
                result.state == chain_lookup::Result::State::InBestChain && result.laterBlocks >= 100);
        } catch (const std::exception& error) {
            printf("[FAIL] live explorer: %s\n", error.what());
            ++failures;
        }
        return failures ? 1 : 0;
    }
    if (argc != 1) {
        fprintf(stderr, "Usage: test_stratum [--explorer-live]\n");
        return 1;
    }
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data)) return 1;
    try {
        protocolTests();
        chainLookupTests();
        integrationTests();
    } catch (const std::exception& error) {
        printf("[FAIL] Test execution: %s\n", error.what());
        ++failures;
    }
    WSACleanup();
    printf("\n=== %s ===\n", failures ? "SOME TESTS FAILED" : "ALL STRATUM TESTS PASSED");
    return failures ? 1 : 0;
}
