#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace lab3::stage1 {

constexpr int32_t kMinutesPerDay = 1440;
constexpr int32_t kMinTransfer = 60;
constexpr int32_t kMaxTransfer = 360;

struct CompactFlight {
    int32_t dep, arr, price, id;
    uint16_t to;
};

struct PairFlight {
    int32_t dep, arr, price, id;
};

struct Query {
    std::string id, from_code, to_code;
    int day = 0;
};

template <class T>
T readLe(const char* p) {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

template <class It>
It lowerDep(It begin, It end, int32_t dep) {
    return std::lower_bound(begin, end, dep, [](const auto& f, int32_t d) { return f.dep < d; });
}

template <class It>
It upperDep(It begin, It end, int32_t dep) {
    return std::upper_bound(begin, end, dep, [](int32_t d, const auto& f) { return d < f.dep; });
}

class FlightIndex {
public:
    static FlightIndex load(const std::string& path) {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) throw std::runtime_error("cannot open " + path);
        std::vector<char> buf(static_cast<std::size_t>(in.tellg()));
        in.seekg(0);
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));

        const char* b = buf.data();
        if (buf.size() < 16 || std::memcmp(b, "FLT1", 4) != 0) throw std::runtime_error(path + ": not FLT1");

        FlightIndex idx;
        idx._n_airports = readLe<int32_t>(b + 4);
        const int32_t n_airlines = readLe<int32_t>(b + 8);
        const int32_t n_flights = readLe<int32_t>(b + 12);

        std::size_t p = 16;
        for (int32_t i = 0; i < idx._n_airports; ++i, p += 3) {
            idx._airport_ids.emplace(std::string(b + p, 3), static_cast<uint16_t>(i));
        }
        const char* records = b + p + static_cast<std::size_t>(n_airlines) * 2;
        const std::size_t n_pairs = static_cast<std::size_t>(idx._n_airports) * idx._n_airports;

        idx._from_offsets.assign(static_cast<std::size_t>(idx._n_airports) + 1, 0);
        idx._pair_offsets.assign(n_pairs + 1, 0);
        for (int32_t id = 0; id < n_flights; ++id) {
            const char* r = records + static_cast<std::size_t>(id) * 20;
            const uint16_t from = readLe<uint16_t>(r + 8);
            const uint16_t to = readLe<uint16_t>(r + 10);
            ++idx._from_offsets[from + 1];
            ++idx._pair_offsets[static_cast<std::size_t>(from) * idx._n_airports + to + 1];
        }
        for (int32_t i = 1; i <= idx._n_airports; ++i) idx._from_offsets[i] += idx._from_offsets[i - 1];
        for (std::size_t i = 1; i <= n_pairs; ++i) idx._pair_offsets[i] += idx._pair_offsets[i - 1];

        idx._by_from.resize(static_cast<std::size_t>(n_flights));
        idx._by_pair.resize(static_cast<std::size_t>(n_flights));
        auto from_cur = idx._from_offsets;
        auto pair_cur = idx._pair_offsets;

        for (int32_t id = 0; id < n_flights; ++id) {
            const char* r = records + static_cast<std::size_t>(id) * 20;
            const int32_t dep = readLe<int32_t>(r);
            const int32_t arr = readLe<int32_t>(r + 4);
            const uint16_t from = readLe<uint16_t>(r + 8);
            const uint16_t to = readLe<uint16_t>(r + 10);
            const int32_t price = readLe<int32_t>(r + 16);
            idx._by_from[from_cur[from]++] = {dep, arr, price, id, to};
            idx._by_pair[pair_cur[static_cast<std::size_t>(from) * idx._n_airports + to]++] = {dep, arr, price, id};
        }

        auto by_dep = [](const auto& a, const auto& b) { return a.dep < b.dep; };
        for (int32_t u = 0; u < idx._n_airports; ++u) {
            std::sort(idx._by_from.begin() + idx._from_offsets[u],
                      idx._by_from.begin() + idx._from_offsets[u + 1], by_dep);
        }
        for (std::size_t u = 0; u < n_pairs; ++u) {
            std::sort(idx._by_pair.begin() + idx._pair_offsets[u],
                      idx._by_pair.begin() + idx._pair_offsets[u + 1], by_dep);
        }
        return idx;
    }

    int32_t findAirport(const std::string& code) const {
        auto it = _airport_ids.find(code);
        return it == _airport_ids.end() ? -1 : static_cast<int32_t>(it->second);
    }

    std::pair<const CompactFlight*, const CompactFlight*> fromRange(uint16_t u) const {
        return {_by_from.data() + _from_offsets[u], _by_from.data() + _from_offsets[u + 1]};
    }

    std::pair<const PairFlight*, const PairFlight*> pairRange(uint16_t u, uint16_t v) const {
        const std::size_t idx = static_cast<std::size_t>(u) * _n_airports + v;
        return {_by_pair.data() + _pair_offsets[idx], _by_pair.data() + _pair_offsets[idx + 1]};
    }

private:
    int32_t _n_airports = 0;
    std::unordered_map<std::string, uint16_t> _airport_ids;
    std::vector<CompactFlight> _by_from;
    std::vector<uint32_t> _from_offsets;
    std::vector<PairFlight> _by_pair;
    std::vector<uint32_t> _pair_offsets;
};

inline std::vector<Query> loadQueries(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path);
    std::vector<Query> qs;
    std::string line;
    for (int num = 1; std::getline(in, line);) {
        std::istringstream iss(line);
        std::string from, to;
        int day = 0;
        if (iss >> from >> to >> day) qs.push_back({"Q" + std::to_string(num++), from, to, day});
    }
    return qs;
}

}  // namespace lab3::stage1
