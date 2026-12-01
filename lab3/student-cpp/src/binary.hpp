#pragma once

#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace lab3 {

template <typename T> T readLe(const char *p) {
  T v;
  std::memcpy(&v, p, sizeof v);
  return v;
}

struct FlightFile {
  std::vector<char> buf;
  int32_t n_airports = 0;
  int32_t n_flights = 0;
  std::unordered_map<std::string, uint16_t> airport_ids;
  const char *records = nullptr;

  static FlightFile open(const std::string &path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    FlightFile f;
    f.buf.resize(static_cast<std::size_t>(in.tellg()));
    in.seekg(0);
    in.read(f.buf.data(), static_cast<std::streamsize>(f.buf.size()));

    const char *b = f.buf.data();
    f.n_airports = readLe<int32_t>(b + 4);
    const int32_t n_airlines = readLe<int32_t>(b + 8);
    f.n_flights = readLe<int32_t>(b + 12);

    std::size_t p = 16;
    for (int32_t i = 0; i < f.n_airports; ++i, p += 3)
      f.airport_ids.emplace(std::string(b + p, 3), static_cast<uint16_t>(i));
    f.records = b + p + static_cast<std::size_t>(n_airlines) * 2;
    return f;
  }

  const char *record(int32_t id) const {
    return records + static_cast<std::size_t>(id) * 20;
  }
};

} // namespace lab3
