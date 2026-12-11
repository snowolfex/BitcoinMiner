#pragma once

#include "stratum.h"
#include "bitcoin_address.h"
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")

namespace chain_lookup {
struct Response {
    unsigned status;
    std::string body;
};

struct Result {
    enum class State { NotFound, Orphaned, InBestChain };
    enum class CoinbaseState { NotChecked, AddressMatched, ZeroValueOutput, NoMatchingOutput, Unavailable };
    State state;
    uint64_t laterBlocks = 0;
    CoinbaseState coinbaseState = CoinbaseState::NotChecked;
    uint64_t addressAmountSats = 0;
};

using Fetch = std::function<Response(const std::wstring&)>;

inline bool validHash(const std::string& hash) {
    return hash.size() == 64 && std::all_of(hash.begin(), hash.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

inline uint64_t wholeNumber(double number) {
    if (!std::isfinite(number) || number < 0 || number > UINT32_MAX || std::floor(number) != number)
        throw std::runtime_error("Explorer returned an invalid block height");
    return static_cast<uint64_t>(number);
}

inline std::vector<uint8_t> addressScript(const std::string& address) {
    return bitcoinAddressScript(std::wstring(address.begin(), address.end()));
}

struct CoinbaseOutputs {
    uint64_t amountSats = 0;
    bool matchedScript = false;
};

inline void requireBytes(const std::vector<uint8_t>& bytes, size_t position, size_t count) {
    if (position > bytes.size() || count > bytes.size() - position)
        throw std::runtime_error("Explorer returned truncated Bitcoin transaction data");
}

inline uint64_t readVarInt(const std::vector<uint8_t>& bytes, size_t& position) {
    requireBytes(bytes, position, 1);
    uint8_t prefix = bytes[position++];
    if (prefix < 0xfd) return prefix;
    size_t count = prefix == 0xfd ? 2 : prefix == 0xfe ? 4 : 8;
    requireBytes(bytes, position, count);
    uint64_t value = 0;
    for (size_t i = 0; i < count; ++i) value |= static_cast<uint64_t>(bytes[position++]) << (8 * i);
    if ((prefix == 0xfd && value < 0xfd) ||
        (prefix == 0xfe && value <= 0xffff) ||
        (prefix == 0xff && value <= 0xffffffffULL))
        throw std::runtime_error("Explorer returned a noncanonical Bitcoin length");
    return value;
}

inline uint64_t readLittleEndian(const std::vector<uint8_t>& bytes, size_t& position, size_t count) {
    requireBytes(bytes, position, count);
    uint64_t value = 0;
    for (size_t i = 0; i < count; ++i) value |= static_cast<uint64_t>(bytes[position++]) << (8 * i);
    return value;
}

inline CoinbaseOutputs parseCoinbaseTransaction(const std::vector<uint8_t>& bytes,
                                                 const std::string& expectedTxid,
                                                 const std::vector<uint8_t>& rewardScript) {
    if (bytes.size() < 10 || bytes.size() > 131072)
        throw std::runtime_error("Explorer returned an invalid raw coinbase transaction size");
    size_t position = 4;
    std::vector<uint8_t> stripped(bytes.begin(), bytes.begin() + 4);
    bool hasWitness = false;
    if (position + 1 < bytes.size() && bytes[position] == 0 && bytes[position + 1] != 0) {
        if (bytes[position + 1] != 1)
            throw std::runtime_error("Explorer returned unsupported coinbase witness flags");
        hasWitness = true;
        position += 2;
    }

    size_t inputsStart = position;
    if (readVarInt(bytes, position) != 1)
        throw std::runtime_error("Explorer transaction is not a single-input coinbase");
    requireBytes(bytes, position, 36);
    for (size_t i = 0; i < 32; ++i)
        if (bytes[position + i] != 0)
            throw std::runtime_error("Explorer transaction does not have a coinbase prevout");
    position += 32;
    if (readLittleEndian(bytes, position, 4) != UINT32_MAX)
        throw std::runtime_error("Explorer transaction does not have a coinbase prevout");
    uint64_t inputScriptSize = readVarInt(bytes, position);
    if (inputScriptSize < 2 || inputScriptSize > 100)
        throw std::runtime_error("Explorer returned an invalid coinbase input script");
    requireBytes(bytes, position, static_cast<size_t>(inputScriptSize) + 4);
    position += static_cast<size_t>(inputScriptSize) + 4;

    uint64_t outputCount = readVarInt(bytes, position);
    if (!outputCount || outputCount > 10000)
        throw std::runtime_error("Explorer returned an invalid coinbase output count");
    CoinbaseOutputs matched;
    uint64_t totalOutputValue = 0;
    constexpr uint64_t maxMoney = 21000000ULL * 100000000ULL;
    for (uint64_t i = 0; i < outputCount; ++i) {
        uint64_t amount = readLittleEndian(bytes, position, 8);
        if (amount > maxMoney || totalOutputValue > maxMoney - amount)
            throw std::runtime_error("Explorer returned an invalid coinbase output value");
        totalOutputValue += amount;
        uint64_t outputScriptSize = readVarInt(bytes, position);
        if (outputScriptSize > 10000)
            throw std::runtime_error("Explorer returned an oversized output script");
        requireBytes(bytes, position, static_cast<size_t>(outputScriptSize));
        if (static_cast<size_t>(outputScriptSize) == rewardScript.size() &&
            std::equal(rewardScript.begin(), rewardScript.end(), bytes.begin() + position)) {
            if (matched.amountSats > maxMoney - amount)
                throw std::runtime_error("Explorer coinbase output sum overflowed");
            matched.amountSats += amount;
            matched.matchedScript = true;
        }
        position += static_cast<size_t>(outputScriptSize);
    }
    size_t outputsEnd = position;
    stripped.insert(stripped.end(), bytes.begin() + inputsStart, bytes.begin() + outputsEnd);

    if (hasWitness) {
        uint64_t witnessItemCount = readVarInt(bytes, position);
        if (witnessItemCount > 10000)
            throw std::runtime_error("Explorer returned an oversized coinbase witness");
        for (uint64_t i = 0; i < witnessItemCount; ++i) {
            uint64_t itemSize = readVarInt(bytes, position);
            if (itemSize > 131072)
                throw std::runtime_error("Explorer returned an oversized witness item");
            requireBytes(bytes, position, static_cast<size_t>(itemSize));
            position += static_cast<size_t>(itemSize);
        }
    }
    requireBytes(bytes, position, 4);
    stripped.insert(stripped.end(), bytes.begin() + position, bytes.begin() + position + 4);
    position += 4;
    if (position != bytes.size())
        throw std::runtime_error("Explorer returned trailing raw coinbase transaction data");

    auto digest = stratum::doubleHash(stripped.data(), stripped.size());
    std::vector<uint8_t> expected = stratum::hex(expectedTxid, 32);
    for (size_t i = 0; i < 32; ++i)
        if (digest[i] != expected[31 - i])
            throw std::runtime_error("Explorer raw coinbase transaction ID did not match");
    return matched;
}

inline std::vector<uint8_t> responseHex(const Response& response, size_t maxBytes,
                                        const char* description) {
    std::string text = response.body;
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n' ||
                              text.back() == ' ' || text.back() == '\t')) text.pop_back();
    if (text.empty()) throw std::runtime_error(std::string("Explorer returned empty ") + description);
    return stratum::hex(text, maxBytes);
}

inline void verifyBlockHeader(const std::vector<uint8_t>& header, const std::string& expectedHash) {
    if (header.size() != 80) throw std::runtime_error("Explorer returned an invalid Bitcoin block header");
    auto digest = stratum::doubleHash(header.data(), header.size());
    std::vector<uint8_t> expected = stratum::hex(expectedHash, 32);
    for (size_t i = 0; i < 32; ++i)
        if (digest[i] != expected[31 - i])
            throw std::runtime_error("Explorer block header hash did not match the candidate");
}

inline void verifyMerkleProof(const stratum::Json& proof, const std::string& txid,
                              uint64_t height, const std::vector<uint8_t>& header) {
    if (wholeNumber(proof.at("block_height").numeric()) != height ||
        wholeNumber(proof.at("pos").numeric()) != 0)
        throw std::runtime_error("Explorer coinbase merkle proof has the wrong block or position");
    const auto& branch = proof.at("merkle");
    if (branch.type != stratum::Json::Type::Array || branch.array.size() > 32)
        throw std::runtime_error("Explorer returned an invalid coinbase merkle proof");
    std::vector<uint8_t> displayHash = stratum::hex(txid, 32), current(32);
    std::reverse_copy(displayHash.begin(), displayHash.end(), current.begin());
    uint64_t position = 0;
    for (const auto& item : branch.array) {
        std::vector<uint8_t> siblingDisplay = stratum::hex(item.string(), 32), sibling(32), pair(64);
        std::reverse_copy(siblingDisplay.begin(), siblingDisplay.end(), sibling.begin());
        if (position & 1) {
            std::copy(sibling.begin(), sibling.end(), pair.begin());
            std::copy(current.begin(), current.end(), pair.begin() + 32);
        } else {
            std::copy(current.begin(), current.end(), pair.begin());
            std::copy(sibling.begin(), sibling.end(), pair.begin() + 32);
        }
        auto combined = stratum::doubleHash(pair.data(), pair.size());
        current.assign(combined.begin(), combined.end());
        position >>= 1;
    }
    if (position != 0 || !std::equal(current.begin(), current.end(), header.begin() + 36))
        throw std::runtime_error("Explorer coinbase merkle proof did not match the block header");
}

inline Result check(const std::string& hash, const std::string& rewardAddress, const Fetch& fetch) {
    if (!validHash(hash)) throw std::runtime_error("Invalid candidate block hash");
    std::vector<uint8_t> rewardScript;
    if (!rewardAddress.empty()) rewardScript = addressScript(rewardAddress);
    std::wstring prefix = L"/api/block/" + std::wstring(hash.begin(), hash.end());
    Response status = fetch(prefix + L"/status");
    if (status.status == 404) return {Result::State::NotFound, 0};
    if (status.status != 200)
        throw std::runtime_error("Explorer block status returned HTTP " + std::to_string(status.status));
    auto block = stratum::parse(status.body);
    if (!block.at("in_best_chain").flag()) return {Result::State::Orphaned, 0};
    uint64_t height = wholeNumber(block.at("height").numeric());

    Result result{Result::State::InBestChain, 0};
    if (!rewardScript.empty()) {
        Response headerResponse = fetch(prefix + L"/header");
        if (headerResponse.status == 404) {
            result.coinbaseState = Result::CoinbaseState::Unavailable;
        } else {
            if (headerResponse.status != 200)
                throw std::runtime_error("Explorer block header returned HTTP " +
                                         std::to_string(headerResponse.status));
            std::vector<uint8_t> header = responseHex(headerResponse, 80, "block header");
            verifyBlockHeader(header, hash);

            Response txidResponse = fetch(prefix + L"/txid/0");
            if (txidResponse.status == 404) {
                result.coinbaseState = Result::CoinbaseState::Unavailable;
            } else {
                if (txidResponse.status != 200)
                    throw std::runtime_error("Explorer coinbase transaction ID returned HTTP " +
                                             std::to_string(txidResponse.status));
                std::string txid = txidResponse.body;
                while (!txid.empty() && (txid.back() == '\r' || txid.back() == '\n' ||
                                          txid.back() == ' ' || txid.back() == '\t')) txid.pop_back();
                if (!validHash(txid))
                    throw std::runtime_error("Explorer returned an invalid coinbase transaction ID");

                std::wstring txPath = L"/api/tx/" + std::wstring(txid.begin(), txid.end());
                Response rawResponse = fetch(txPath + L"/hex");
                if (rawResponse.status == 404) {
                    result.coinbaseState = Result::CoinbaseState::Unavailable;
                } else {
                    if (rawResponse.status != 200)
                        throw std::runtime_error("Explorer raw coinbase transaction returned HTTP " +
                                                 std::to_string(rawResponse.status));
                    CoinbaseOutputs outputs = parseCoinbaseTransaction(
                        responseHex(rawResponse, 131072, "raw coinbase transaction"), txid, rewardScript);
                    Response proofResponse = fetch(txPath + L"/merkle-proof");
                    if (proofResponse.status == 404) {
                        result.coinbaseState = Result::CoinbaseState::Unavailable;
                    } else {
                        if (proofResponse.status != 200)
                            throw std::runtime_error("Explorer coinbase merkle proof returned HTTP " +
                                                     std::to_string(proofResponse.status));
                        verifyMerkleProof(stratum::parse(proofResponse.body), txid, height, header);
                        result.addressAmountSats = outputs.amountSats;
                        result.coinbaseState = !outputs.matchedScript ? Result::CoinbaseState::NoMatchingOutput
                            : outputs.amountSats == 0 ? Result::CoinbaseState::ZeroValueOutput
                            : Result::CoinbaseState::AddressMatched;
                    }
                }
            }
        }
    }

    Response finalStatus = fetch(prefix + L"/status");
    if (finalStatus.status == 404) return {Result::State::NotFound, 0};
    if (finalStatus.status != 200)
        throw std::runtime_error("Explorer block status returned HTTP " + std::to_string(finalStatus.status));
    auto currentBlock = stratum::parse(finalStatus.body);
    if (!currentBlock.at("in_best_chain").flag()) return {Result::State::Orphaned, 0};
    if (wholeNumber(currentBlock.at("height").numeric()) != height)
        throw std::runtime_error("Explorer returned inconsistent block status");

    Response tip = fetch(L"/api/blocks/tip/height");
    if (tip.status != 200)
        throw std::runtime_error("Explorer chain tip returned HTTP " + std::to_string(tip.status));
    auto value = stratum::parse(tip.body);
    uint64_t tipHeight = wholeNumber(value.numeric());
    if (tipHeight < height) throw std::runtime_error("Explorer chain tip is behind the candidate block");
    result.laterBlocks = tipHeight - height;
    return result;
}

inline Result check(const std::string& hash, const Fetch& fetch) {
    return check(hash, std::string(), fetch);
}

class Handle {
    HINTERNET handle;
public:
    explicit Handle(HINTERNET value) : handle(value) {
        if (!handle) throw std::runtime_error("Explorer connection failed (Windows error " +
            std::to_string(GetLastError()) + ")");
    }
    ~Handle() { WinHttpCloseHandle(handle); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    operator HINTERNET() const { return handle; }
};

inline Response fetchPublic(const std::wstring& path) {
    Handle session(WinHttpOpen(L"BitcoinMiner/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!WinHttpSetTimeouts(session, 3000, 3000, 3000, 3000))
        throw std::runtime_error("Could not set explorer connection timeouts");
    Handle connection(WinHttpConnect(session, L"mempool.space", INTERNET_DEFAULT_HTTPS_PORT, 0));
    Handle request(WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy)))
        throw std::runtime_error("Could not disable explorer redirects");
    if (!WinHttpSendRequest(request, L"Cache-Control: no-cache\r\n", static_cast<DWORD>(-1),
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request, nullptr))
        throw std::runtime_error("Explorer request failed (Windows error " + std::to_string(GetLastError()) + ")");
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
        throw std::runtime_error("Could not read explorer HTTP status");
    std::string body;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available))
            throw std::runtime_error("Could not read explorer response");
        if (!available) break;
        if (available > 262144 || body.size() + available > 262144)
            throw std::runtime_error("Explorer response is too large");
        size_t offset = body.size();
        body.resize(offset + available);
        DWORD received = 0;
        if (!WinHttpReadData(request, &body[offset], available, &received))
            throw std::runtime_error("Could not read explorer response");
        if (!received) throw std::runtime_error("Explorer response ended unexpectedly");
        body.resize(offset + received);
    }
    return {status, body};
}
}
