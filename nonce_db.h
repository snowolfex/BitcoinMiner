#pragma once

#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include <filesystem>
#include <stdexcept>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace nonce_db {

inline std::filesystem::path executableDirectory() {
    std::wstring path(32768, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, &path[0], static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size())
        throw std::runtime_error("Could not determine the executable directory for the nonce registry");
    path.resize(length);
    return std::filesystem::path(path).parent_path();
}

class Registry {
    struct FileHeader {
        char magic[8];
        uint32_t version;
        uint32_t count;
        uint32_t indexCount;
        uint32_t indexStride;
    };

    struct IndexEntry {
        uint32_t firstValue;
        uint32_t offset;
    };

    std::vector<uint32_t> claimed;
    std::vector<IndexEntry> index;
    std::filesystem::path filePath;
    std::filesystem::path legacyPath;
    static constexpr uint32_t kIndexStride = 256;

    static std::array<uint32_t, 2> defaults() {
        return {2083236893u, 2504433986u};
    }

    static bool parseUint32(const std::string& text, uint32_t& value) {
        if (text.empty()) return false;
        uint64_t out = 0;
        for (char c : text) {
            if (c < '0' || c > '9') return false;
            out = out * 10 + static_cast<uint64_t>(c - '0');
            if (out > UINT32_MAX) return false;
        }
        value = static_cast<uint32_t>(out);
        return true;
    }

    static bool readUint32(std::ifstream& in, uint32_t& value) {
        in.read(reinterpret_cast<char*>(&value), sizeof(value));
        return static_cast<bool>(in);
    }

    static void sortUnique(std::vector<uint32_t>& values) {
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
    }

    void rebuildIndex() {
        index.clear();
        if (claimed.empty()) return;
        for (uint32_t offset = 0; offset < claimed.size(); offset += kIndexStride)
            index.push_back({claimed[offset], offset});
    }

    bool loadLegacyText(std::vector<uint32_t>& out) const {
        std::ifstream in(legacyPath.string());
        if (!in) return false;
        std::string line;
        while (std::getline(in, line)) {
            auto hash = line.find('#');
            if (hash != std::string::npos) line.erase(hash);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
            size_t first = 0;
            while (first < line.size() && (line[first] == ' ' || line[first] == '\t')) ++first;
            if (first >= line.size()) continue;
            uint32_t nonce = 0;
            if (parseUint32(line.substr(first), nonce)) out.push_back(nonce);
        }
        return true;
    }

    bool loadDb() {
        std::ifstream in(filePath.string(), std::ios::binary);
        if (!in) return false;
        FileHeader header{};
        in.read(reinterpret_cast<char*>(&header), sizeof(header));
        if (!in) return false;
        const char expectedMagic[8] = {'N', 'O', 'N', 'C', 'E', 'D', 'B', '1'};
        if (std::memcmp(header.magic, expectedMagic, sizeof(expectedMagic)) != 0) return false;
        if (header.version != 1) return false;
        if (header.indexStride != kIndexStride) return false;

        claimed.clear();
        claimed.reserve(header.count);
        for (uint32_t i = 0; i < header.count; ++i) {
            uint32_t nonce = 0;
            if (!readUint32(in, nonce)) return false;
            claimed.push_back(nonce);
        }
        index.clear();
        index.reserve(header.indexCount);
        for (uint32_t i = 0; i < header.indexCount; ++i) {
            IndexEntry entry{};
            if (!readUint32(in, entry.firstValue) || !readUint32(in, entry.offset)) return false;
            if (entry.offset >= claimed.size()) return false;
            index.push_back(entry);
        }
        if (!std::is_sorted(claimed.begin(), claimed.end())) return false;
        if (!std::is_sorted(index.begin(), index.end(), [](const IndexEntry& a, const IndexEntry& b) {
                return a.firstValue < b.firstValue;
            })) return false;
        return true;
    }

    void writeDb() const {
        std::ofstream out(filePath.string(), std::ios::binary | std::ios::trunc);
        if (!out) return;
        FileHeader header{};
        const char magic[8] = {'N', 'O', 'N', 'C', 'E', 'D', 'B', '1'};
        std::memcpy(header.magic, magic, sizeof(magic));
        header.version = 1;
        header.count = static_cast<uint32_t>(claimed.size());
        header.indexCount = static_cast<uint32_t>(index.size());
        header.indexStride = kIndexStride;
        out.write(reinterpret_cast<const char*>(&header), sizeof(header));
        for (uint32_t nonce : claimed)
            out.write(reinterpret_cast<const char*>(&nonce), sizeof(nonce));
        for (const auto& entry : index) {
            out.write(reinterpret_cast<const char*>(&entry.firstValue), sizeof(entry.firstValue));
            out.write(reinterpret_cast<const char*>(&entry.offset), sizeof(entry.offset));
        }
    }

    void loadOrCreate() {
        if (loadDb()) return;
        claimed.clear();
        loadLegacyText(claimed);
        if (claimed.empty()) {
            for (uint32_t nonce : defaults()) claimed.push_back(nonce);
        }
        sortUnique(claimed);
        rebuildIndex();
        writeDb();
    }

public:
    Registry()
        : filePath(executableDirectory() / "nonce_registry.db"),
          legacyPath(executableDirectory() / "nonce_registry.txt") {
        loadOrCreate();
    }

    bool contains(uint32_t nonce) const {
        if (claimed.empty()) return false;
        uint32_t low = 0;
        uint32_t high = static_cast<uint32_t>(claimed.size());
        if (!index.empty()) {
            uint32_t bucket = static_cast<uint32_t>(std::upper_bound(
                index.begin(), index.end(), nonce,
                [](uint32_t value, const IndexEntry& entry) {
                    return value < entry.firstValue;
                }) - index.begin());
            uint32_t slot = bucket > 0 ? bucket - 1 : 0;
            low = index[slot].offset;
            high = (slot + 1 < index.size()) ? index[slot + 1].offset : static_cast<uint32_t>(claimed.size());
        }
        auto begin = claimed.begin() + low;
        auto end = claimed.begin() + high;
        return std::binary_search(begin, end, nonce);
    }

    size_t size() const { return claimed.size(); }
    const std::filesystem::path& path() const { return filePath; }
};

inline Registry& instance() {
    static Registry registry;
    return registry;
}

} // namespace nonce_db
