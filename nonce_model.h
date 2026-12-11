#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace nonce_model {

struct Model {
    std::array<uint8_t, 256> order{};
    std::array<uint64_t, 256> counts{};
    uint64_t training = 0, heldOut = 0, heldOutTopQuarter = 0;
    double chiSquared = 0;
    uint64_t anchorHeight = 0;
    std::string anchorHash;

    explicit Model(const std::vector<uint32_t>& chronologicalNonces) {
        if (chronologicalNonces.size() < 1024)
            throw std::runtime_error("History experiment needs at least 1024 verified headers");
        training = chronologicalNonces.size() * 3 / 4;
        heldOut = chronologicalNonces.size() - training;
        for (size_t i = 0; i < training; ++i) ++counts[chronologicalNonces[i] >> 24];
        std::iota(order.begin(), order.end(), uint8_t(0));
        std::stable_sort(order.begin(), order.end(), [&](uint8_t a, uint8_t b) {
            return counts[a] > counts[b];
        });
        std::array<unsigned, 256> ranks{};
        for (unsigned i = 0; i < order.size(); ++i) ranks[order[i]] = i;
        for (size_t i = static_cast<size_t>(training); i < chronologicalNonces.size(); ++i)
            if (ranks[chronologicalNonces[i] >> 24] < 64) ++heldOutTopQuarter;
        double expected = static_cast<double>(training) / counts.size();
        for (uint64_t count : counts) {
            double difference = count - expected;
            chiSquared += difference * difference / expected;
        }
    }
};

class Range {
    std::array<uint8_t, 256> order{};
    unsigned bucket = 256;
    uint32_t offset = 0;
    uint64_t done = 0;
public:
    uint32_t reset(const Model& model, bool control, uint32_t startOffset, std::mt19937_64& engine) {
        order = model.order;
        if (control) std::shuffle(order.begin(), order.end(), engine);
        bucket = 0;
        offset = startOffset & 0x00ffffffu;
        done = 0;
        return (uint32_t(order[0]) << 24) | offset;
    }
    bool take(uint32_t limit, uint32_t& first, uint32_t& count) {
        if (!limit) throw std::invalid_argument("Nonce batch limit must be positive");
        if (bucket == order.size()) return false;
        constexpr uint64_t width = uint64_t(1) << 24;
        uint32_t position = static_cast<uint32_t>((offset + done) % width);
        first = (uint32_t(order[bucket]) << 24) | position;
        count = static_cast<uint32_t>(std::min<uint64_t>(limit, std::min(width - done, width - position)));
        done += count;
        if (done == width) { ++bucket; done = 0; }
        return true;
    }
};

struct Trial {
    uint64_t hashes = 0, hits = 0;
    double workerSeconds = 0, expectedHits = 0;
};

}
