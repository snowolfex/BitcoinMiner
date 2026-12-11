// Build (MSVC): cl /nologo /EHsc /std:c++17 test_chain_lookup.cpp /Fe:test_chain_lookup.exe

#include "chain_lookup.h"
#include <cstdio>
#include <map>
#include <utility>

namespace {
int failures = 0;
const std::string legacyAddress = "1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa";
const std::string legacyScriptHex = "76a91462e907b15cbf27d5425399ebf6f0fb50ebb88f1888ac";
const uint64_t fixtureHeight = 800000;
std::string blockHash, txid, rawTransactionHex, blockHeaderHex;
std::wstring blockPrefix, txPath;

void check(const char* name, bool pass) {
    std::printf("[%s] %s\n", pass ? "PASS" : "FAIL", name);
    if (!pass) ++failures;
}

void appendLittleEndian(std::vector<uint8_t>& bytes, uint64_t value, size_t count) {
    for (size_t i = 0; i < count; ++i) bytes.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

std::string displayHash(const stratum::Hash& hash) {
    uint8_t reversed[32];
    for (size_t i = 0; i < 32; ++i) reversed[i] = hash[31 - i];
    return stratum::hexText(reversed, sizeof(reversed));
}

void initializeFixture(uint64_t firstAmount = 308701312ULL, uint64_t secondAmount = 6300026ULL) {
    std::vector<uint8_t> tx{1, 0, 0, 0, 0, 1, 1};
    tx.insert(tx.end(), 32, 0);
    tx.insert(tx.end(), {0xff, 0xff, 0xff, 0xff, 2, 1, 1, 0xff, 0xff, 0xff, 0xff, 2});
    const auto outputScript = stratum::hex(legacyScriptHex);
    for (uint64_t amount : {firstAmount, secondAmount}) {
        appendLittleEndian(tx, amount, 8);
        tx.push_back(static_cast<uint8_t>(outputScript.size()));
        tx.insert(tx.end(), outputScript.begin(), outputScript.end());
    }
    std::vector<uint8_t> stripped(tx.begin(), tx.begin() + 4);
    stripped.insert(stripped.end(), tx.begin() + 6, tx.end());
    stripped.insert(stripped.end(), {0, 0, 0, 0});
    tx.push_back(1);
    tx.push_back(32);
    tx.insert(tx.end(), 32, 0);
    tx.insert(tx.end(), {0, 0, 0, 0});
    rawTransactionHex = stratum::hexText(tx.data(), tx.size());
    auto txDigest = stratum::doubleHash(stripped.data(), stripped.size());
    txid = displayHash(txDigest);
    txPath = L"/api/tx/" + std::wstring(txid.begin(), txid.end());

    std::vector<uint8_t> header(80, 0);
    std::copy(txDigest.begin(), txDigest.end(), header.begin() + 36);
    blockHeaderHex = stratum::hexText(header.data(), header.size());
    blockHash = displayHash(stratum::doubleHash(header.data(), header.size()));
    blockPrefix = L"/api/block/" + std::wstring(blockHash.begin(), blockHash.end());
}

std::string statusBody(bool best, unsigned height = static_cast<unsigned>(fixtureHeight)) {
    return std::string("{\"in_best_chain\":") + (best ? "true" : "false") +
        ",\"height\":" + std::to_string(height) + "}";
}

std::map<std::wstring, chain_lookup::Response> baseResponses() {
    return {
        {blockPrefix + L"/status", {200, statusBody(true)}},
        {blockPrefix + L"/header", {200, blockHeaderHex}},
        {blockPrefix + L"/txid/0", {200, txid}},
        {txPath + L"/hex", {200, rawTransactionHex}},
        {txPath + L"/merkle-proof",
            {200, "{\"block_height\":800000,\"pos\":0,\"merkle\":[]}"}},
        {L"/api/blocks/tip/height", {200, "800123"}}
    };
}

chain_lookup::Result run(std::map<std::wstring, chain_lookup::Response>& responses,
                         const std::string& address,
                         std::vector<std::wstring>* requests = nullptr) {
    return chain_lookup::check(blockHash, address, [&](const std::wstring& path) {
        if (requests) requests->push_back(path);
        auto found = responses.find(path);
        if (found == responses.end()) throw std::runtime_error("Unexpected explorer path");
        return found->second;
    });
}

bool throws(std::map<std::wstring, chain_lookup::Response> responses, const std::string& address) {
    try { run(responses, address); }
    catch (const std::exception&) { return true; }
    return false;
}
}

int main() {
    try {
        initializeFixture();
        check("Base58 P2PKH address decodes to output script",
            chain_lookup::addressScript(legacyAddress) == stratum::hex(legacyScriptHex));
        check("Bech32 P2WPKH address decodes to output script",
            chain_lookup::addressScript("bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4") ==
                stratum::hex("0014751e76e8199196d454941c45d1b3a323f1433bd6"));
        check("Bech32m Taproot address decodes to output script",
            chain_lookup::addressScript("bc1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vqzk5jj0") ==
                stratum::hex("512079be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798"));
        check("invalid Base58 checksum is rejected",
            throws(baseResponses(), legacyAddress.substr(0, legacyAddress.size() - 1) + "b"));

        auto matching = baseResponses();
        std::vector<std::wstring> requests;
        auto result = run(matching, legacyAddress, &requests);
        check("raw coinbase transaction and merkle inclusion verify both matching outputs",
            result.state == chain_lookup::Result::State::InBestChain &&
            result.coinbaseState == chain_lookup::Result::CoinbaseState::AddressMatched &&
            result.addressAmountSats == 315001338 && result.laterBlocks == 123);
        bool leakedAddress = false;
        for (const auto& path : requests) {
            std::string text;
            for (wchar_t c : path) text.push_back(static_cast<char>(c));
            if (text.find(legacyAddress) != std::string::npos) leakedAddress = true;
        }
        check("explorer request paths never include the configured address", !leakedAddress);

        auto otherAddress = run(matching, "1BitcoinEaterAddressDontSendf59kuE");
        check("raw locking scripts that do not match the address are not counted",
            otherAddress.coinbaseState == chain_lookup::Result::CoinbaseState::NoMatchingOutput &&
            otherAddress.addressAmountSats == 0);

        initializeFixture(0, 0);
        auto zeroOutputs = baseResponses();
        auto zeroResult = run(zeroOutputs, legacyAddress);
        check("zero-value matching outputs are not reported as a reward",
            zeroResult.coinbaseState == chain_lookup::Result::CoinbaseState::ZeroValueOutput &&
            zeroResult.addressAmountSats == 0);
        initializeFixture();

        auto legacyResult = chain_lookup::check(blockHash, [&](const std::wstring& path) {
            return matching.at(path);
        });
        check("legacy check overload retains chain-only behavior",
            legacyResult.state == chain_lookup::Result::State::InBestChain &&
            legacyResult.coinbaseState == chain_lookup::Result::CoinbaseState::NotChecked);

        auto noAddress = baseResponses();
        requests.clear();
        auto unknown = run(noAddress, "", &requests);
        bool fetchedTransaction = false;
        for (const auto& path : requests)
            if (path.find(L"/txid/") != std::wstring::npos || path.find(L"/api/tx/") != std::wstring::npos)
                fetchedTransaction = true;
        check("missing historical reward address skips coinbase verification",
            unknown.coinbaseState == chain_lookup::Result::CoinbaseState::NotChecked && !fetchedTransaction);

        auto malformed = baseResponses();
        auto malformedTx = stratum::hex(rawTransactionHex, 131072);
        malformedTx[7] = 1;
        malformed[txPath + L"/hex"].body = stratum::hexText(malformedTx.data(), malformedTx.size());
        check("non-coinbase raw transaction fails closed", throws(malformed, legacyAddress));
        auto invalidRaw = baseResponses();
        invalidRaw[txPath + L"/hex"].body = "not-hex";
        check("malformed raw output data fails closed", throws(invalidRaw, legacyAddress));
        auto invalidHeader = baseResponses();
        invalidHeader[blockPrefix + L"/header"].body = std::string(160, '0');
        check("wrong block header hash cannot verify an output", throws(invalidHeader, legacyAddress));
        auto invalidProof = baseResponses();
        invalidProof[txPath + L"/merkle-proof"].body =
            "{\"block_height\":799999,\"pos\":0,\"merkle\":[]}";
        check("wrong-height merkle proof cannot verify an output", throws(invalidProof, legacyAddress));
        auto badMerkle = baseResponses();
        badMerkle[txPath + L"/merkle-proof"].body =
            "{\"block_height\":800000,\"pos\":0,\"merkle\":[\"" + std::string(64, 'c') + "\"]}";
        check("merkle branch that does not match the header fails closed", throws(badMerkle, legacyAddress));

        auto unavailable = baseResponses();
        unavailable[blockPrefix + L"/header"] = {503, ""};
        check("unavailable block header fails without a payment result",
            throws(unavailable, legacyAddress));
        auto missingBlock = baseResponses();
        missingBlock[blockPrefix + L"/status"] = {404, ""};
        auto notFound = run(missingBlock, legacyAddress);
        check("block 404 is not interpreted as payout rejection",
            notFound.state == chain_lookup::Result::State::NotFound &&
            notFound.coinbaseState == chain_lookup::Result::CoinbaseState::NotChecked);

        for (const auto& missingPath : {blockPrefix + L"/header", blockPrefix + L"/txid/0",
                                        txPath + L"/hex", txPath + L"/merkle-proof"}) {
            auto missing = baseResponses();
            missing[missingPath] = {404, ""};
            auto outcome = run(missing, legacyAddress);
            check("missing coinbase evidence remains unavailable, not an address mismatch",
                outcome.state == chain_lookup::Result::State::InBestChain &&
                outcome.coinbaseState == chain_lookup::Result::CoinbaseState::Unavailable);
        }

        auto reorg = baseResponses();
        unsigned statusRequests = 0;
        auto orphaned = chain_lookup::check(blockHash, legacyAddress, [&](const std::wstring& path) {
            if (path == blockPrefix + L"/status" && ++statusRequests == 2)
                return chain_lookup::Response{200, statusBody(false)};
            return reorg.at(path);
        });
        check("reorganization during lookup suppresses payout assertion",
            orphaned.state == chain_lookup::Result::State::Orphaned &&
            orphaned.coinbaseState == chain_lookup::Result::CoinbaseState::NotChecked);
        check("malformed reward address is rejected before explorer requests",
            throws(baseResponses(), "not-an-address"));
    } catch (const std::exception& error) {
        std::printf("[FAIL] unexpected test exception: %s\n", error.what());
        ++failures;
    }
    std::printf("\nChain lookup tests: %s (%d failures)\n",
        failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
