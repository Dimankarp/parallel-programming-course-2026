#pragma once

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "binary.hpp"

namespace lab3 {

constexpr int32_t MINUTES_PER_DAY = 1440;
constexpr int32_t MIN_TRANSFER = 60;
constexpr int32_t MAX_TRANSFER = 360;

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

class FlightIndex {
public:
  static FlightIndex load(const std::string &path) {
    auto f = FlightFile::open(path);
    FlightIndex idx;
    idx._n_airports = f.n_airports;
    idx._airport_ids = std::move(f.airport_ids);
    idx._by_from.resize(static_cast<std::size_t>(idx._n_airports));
    idx._by_pair.resize(static_cast<std::size_t>(idx._n_airports) *
                        idx._n_airports);

    for (int32_t id = 0; id < f.n_flights; ++id) {
      const char *r = f.record(id);
      const int32_t dep = readLe<int32_t>(r);
      const int32_t arr = readLe<int32_t>(r + 4);
      const uint16_t from = readLe<uint16_t>(r + 8);
      const uint16_t to = readLe<uint16_t>(r + 10);
      const int32_t price = readLe<int32_t>(r + 16);
      idx._by_from[from].push_back({dep, arr, price, id, to});
      idx._by_pair[static_cast<std::size_t>(from) * idx._n_airports + to]
          .push_back({dep, arr, price, id});
    }

    auto by_dep = [](const auto &a, const auto &b) { return a.dep < b.dep; };
    for (auto &v : idx._by_from)
      std::sort(v.begin(), v.end(), by_dep);
    for (auto &v : idx._by_pair)
      std::sort(v.begin(), v.end(), by_dep);
    return idx;
  }

  int32_t findAirport(const std::string &code) const {
    auto it = _airport_ids.find(code);
    return it == _airport_ids.end() ? -1 : static_cast<int32_t>(it->second);
  }

  std::pair<const CompactFlight *, const CompactFlight *>
  fromRange(uint16_t u) const {
    return {_by_from[u].data(), _by_from[u].data() + _by_from[u].size()};
  }

  std::pair<const PairFlight *, const PairFlight *>
  pairRange(uint16_t u, uint16_t v) const {
    const auto &vec = _by_pair[static_cast<std::size_t>(u) * _n_airports + v];
    return {vec.data(), vec.data() + vec.size()};
  }

private:
  int32_t _n_airports = 0;
  std::unordered_map<std::string, uint16_t> _airport_ids;
  std::vector<std::vector<CompactFlight>> _by_from;
  std::vector<std::vector<PairFlight>> _by_pair;
};

inline std::vector<Query> loadQueries(const std::string &path) {
  std::ifstream in(path);
  std::vector<Query> qs;
  std::string from, to;
  int day = 0;
  for (int num = 1; in >> from >> to >> day;)
    qs.push_back({"Q" + std::to_string(num++), from, to, day});
  return qs;
}

} // namespace lab3
