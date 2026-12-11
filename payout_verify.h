#pragma once

#include "bitcoin_address.h"
#include "stratum.h"

namespace payout_verify {

class Reader {
    const std::vector<uint8_t>& bytes;
    size_t position = 0;
public:
    explicit Reader(const std::vector<uint8_t>& data) : bytes(data) {}
    size_t offset() const { return position; }
    void skip(size_t count) {
        if (count > bytes.size() - position) throw std::runtime_error("Truncated coinbase transaction");
        position += count;
    }
    uint64_t little(unsigned count) {
        if (count > 8 || count > bytes.size() - position)
            throw std::runtime_error("Truncated coinbase transaction");
        uint64_t value = 0;
        for (unsigned i = 0; i < count; ++i) value |= uint64_t(bytes[position++]) << (8 * i);
        return value;
    }
    uint64_t compact() {
        uint64_t marker = little(1);
        if (marker < 253) return marker;
        unsigned width = marker == 253 ? 2 : marker == 254 ? 4 : 8;
        uint64_t value = little(width);
        if ((width == 2 && value < 253) || (width == 4 && value <= 0xffff) ||
            (width == 8 && value <= 0xffffffffULL))
            throw std::runtime_error("Noncanonical coinbase length");
        return value;
    }
    bool matches(const std::vector<uint8_t>& expected, uint64_t length) {
        if (length > bytes.size() - position) throw std::runtime_error("Truncated coinbase output");
        bool result = length == expected.size() &&
            std::equal(expected.begin(), expected.end(), bytes.begin() + position);
        skip(static_cast<size_t>(length));
        return result;
    }
    bool finished() const { return position == bytes.size(); }
};

inline uint64_t verifyJob(const stratum::Job& job, const stratum::Subscription& subscription,
                          const std::vector<uint8_t>& expectedScript) {
    std::vector<uint8_t> coinbase = job.prefix;
    size_t extraStart = coinbase.size();
    coinbase.insert(coinbase.end(), subscription.extra1.begin(), subscription.extra1.end());
    coinbase.insert(coinbase.end(), subscription.extra2Size, 0);
    size_t extraEnd = coinbase.size();
    coinbase.insert(coinbase.end(), job.suffix.begin(), job.suffix.end());
    Reader reader(coinbase);
    reader.skip(4);
    if (reader.compact() != 1) throw std::runtime_error("Unsupported or invalid coinbase input count");
    for (unsigned i = 0; i < 32; ++i)
        if (reader.little(1) != 0) throw std::runtime_error("Invalid coinbase previous output");
    if (reader.little(4) != 0xffffffffULL) throw std::runtime_error("Invalid coinbase previous output index");
    uint64_t scriptLength = reader.compact();
    if (scriptLength < 2 || scriptLength > 100) throw std::runtime_error("Invalid coinbase input script length");
    size_t scriptStart = reader.offset();
    reader.skip(static_cast<size_t>(scriptLength));
    if (extraStart < scriptStart || extraEnd > reader.offset())
        throw std::runtime_error("Pool extranonce is outside the coinbase input script");
    reader.skip(4);
    uint64_t count = reader.compact();
    if (!count || count > coinbase.size() / 9) throw std::runtime_error("Invalid coinbase output count");
    uint64_t paid = 0;
    constexpr uint64_t maxMoney = 21000000ULL * 100000000ULL;
    uint64_t total = 0;
    for (uint64_t i = 0; i < count; ++i) {
        uint64_t value = reader.little(8);
        if (value > maxMoney || total > maxMoney - value) throw std::runtime_error("Invalid coinbase output amount");
        total += value;
        if (reader.matches(expectedScript, reader.compact())) paid += value;
    }
    reader.skip(4);
    if (!reader.finished()) throw std::runtime_error("Unexpected coinbase transaction data");
    if (!paid) throw std::runtime_error("Pool job does not pay the selected Bitcoin address");
    return paid;
}

}
