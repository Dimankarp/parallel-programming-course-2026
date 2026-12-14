#include "broker.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

int partition(const std::string &category, int partitions) {
  return std::hash<std::string>{}(category) % partitions;
}

namespace {
struct ChunkRow {
  std::string orderId;
  std::string category;
  uint64_t amount;
  enum class Status { PAID, PENDING, CANCELLED } status;
};

std::optional<ChunkRow> parseRow(const std::string &row) {
  std::stringstream ss(row);
  std::string token;
  std::vector<std::string> tokens;
  ChunkRow res;

  while (std::getline(ss >> std::ws, token, ',')) {
    size_t end = token.find_last_not_of(" \t\r\n");
    if (end != std::string::npos) {
      token.erase(end + 1);
    } else {
      token.clear();
    }
    tokens.push_back(token);
  }

  if (tokens.size() != 4) {
    return std::nullopt;
  }

  if (tokens[0].empty() || tokens[1].empty()) {
    return std::nullopt;
  }
  res.orderId = tokens[0];
  res.category = tokens[1];

  const auto &amount_str = tokens[2];
  int64_t val = 0;
  auto [ptr, ec] = std::from_chars(amount_str.data(),
                                   amount_str.data() + amount_str.size(), val);
  if (ec != std::errc{} || ptr != amount_str.data() + amount_str.size() || val < 0) {
    return std::nullopt;
  }

  res.amount = val;

  if (tokens[3] == "PAID") {
    res.status = ChunkRow::Status::PAID;
  } else if (tokens[3] == "CANCELLED") {
    res.status = ChunkRow::Status::CANCELLED;
  } else if (tokens[3] == "PENDING") {
    res.status = ChunkRow::Status::PENDING;
  } else {
    return std::nullopt;
  }

  return res;
}

} // namespace
void map(const Chunk &chunk, int partitions, int level, Broker &broker) {
  std::unordered_map<std::string, int64_t> values;
  for (const auto &r : chunk.rows) {
    auto row_opt = parseRow(r);

    if (!row_opt.has_value()) {
      broker.dlq(r);
      continue;
    }
    auto row = std::move(*row_opt);

    if (row.status != ChunkRow::Status::PAID)
      continue;

    auto part = partition(row.category, partitions);

    if (level < 2) {
      broker.append(part, chunk.id + row.orderId, row.category, row.amount);
      continue;
    }

    values[row.category] += row.amount;
  }

  if (level >= 2) {
    for (const auto &[key, val] : values) {
      auto part = partition(key, partitions);
      broker.append(part, chunk.id + key, key, val);
    }
  }

  broker.ack(chunk.tag);
}

void reduce(int partition, int level, Broker &broker) {

  std::unordered_set<std::string> done;
  std::unordered_map<std::string, int64_t> sums;
  size_t offset = broker.offset(partition);
  Batch batch;
  while (batch = broker.read(partition, offset, 50),
         batch.state != State::END) {
    if (batch.state == State::WAIT) {
      std::this_thread::sleep_for(std::chrono::milliseconds{5});
      continue;
    }

    if (batch.records.empty())
      continue;

    for (auto &[off, key, cat, val] : batch.records) {
      if (done.count(key) != 0)
        continue;
      done.emplace(key);
      sums[cat] += val;
    }

    offset = batch.records.back().offset + 1;
    broker.commit(partition, offset);
  }

  for (const auto &[key, val] : sums) {
    broker.result(partition, key, val);
  }
}
