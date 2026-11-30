#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

#include <tbb/blocked_range.h>
#include <tbb/parallel_reduce.h>
#include <tbb/partitioner.h>
#include <tbb/task_arena.h>

#include "index.hpp"

namespace lab3 {

struct Route {
  int32_t price = 0, duration = 0;
  uint8_t len = 0;
  int32_t ids[3]{};

  bool operator<(const Route &o) const {
    if (price != o.price)
      return price < o.price;
    if (duration != o.duration)
      return duration < o.duration;
    for (uint8_t i = 0; i < std::min(len, o.len); ++i)
      if (ids[i] != o.ids[i])
        return ids[i] < o.ids[i];
    return len < o.len;
  }
};

struct SearchResult {
  uint64_t count = 0;
  std::vector<Route> top;

  void insertTop(const Route &r) {
    if (top.size() == 10 && !(r < top.back()))
      return;
    auto it = std::lower_bound(top.begin(), top.end(), r);
    top.insert(it, r);
    if (top.size() > 10)
      top.pop_back();
  }

  void addRoute(const Route &r) {
    ++count;
    insertTop(r);
  }

  void merge(const SearchResult &o) {
    count += o.count;
    for (const auto &r : o.top) {
      if (top.size() == 10 && !(r < top.back()))
        break;
      insertTop(r);
    }
  }
};

struct ThreadStat {
  uint64_t routes = 0;
  uint64_t time_ns = 0;
};

inline uint64_t elapsedNs(std::chrono::steady_clock::time_point t0) {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now() - t0)
          .count());
}

inline void processRange(const FlightIndex &idx, uint16_t from_id,
                         uint16_t to_id, const CompactFlight *base,
                         std::size_t beg, std::size_t end, SearchResult &res) {
  auto transfer = [](auto range, int32_t arr) {
    auto [b, e] = range;
    auto lo =
        std::lower_bound(b, e, arr + MIN_TRANSFER,
                         [](const auto &f, int32_t d) { return f.dep < d; });
    auto hi =
        std::upper_bound(lo, e, arr + MAX_TRANSFER,
                         [](int32_t d, const auto &f) { return d < f.dep; });
    return std::pair{lo, hi};
  };

  for (std::size_t i = beg; i < end; ++i) {
    const auto &f1 = base[i];
    const uint16_t a = f1.to;
    if (a == from_id)
      continue;
    if (a == to_id) {
      res.addRoute({f1.price, f1.arr - f1.dep, 1, {f1.id, 0, 0}});
      continue;
    }

    const auto [f2_beg, f2_end] = transfer(idx.fromRange(a), f1.arr);
    for (const auto *p2 = f2_beg; p2 < f2_end; ++p2) {
      const uint16_t b = p2->to;
      if (b == from_id || b == a)
        continue;
      if (b == to_id) {
        res.addRoute(
            {f1.price + p2->price, p2->arr - f1.dep, 2, {f1.id, p2->id, 0}});
        continue;
      }

      const auto [f3_beg, f3_end] = transfer(idx.pairRange(b, to_id), p2->arr);
      if (f3_beg == f3_end)
        continue;

      const int32_t base_price = f1.price + p2->price;
      if (res.top.size() == 10 && base_price > res.top.back().price) {
        res.count += static_cast<uint64_t>(f3_end - f3_beg);
        continue;
      }
      for (const auto *p3 = f3_beg; p3 < f3_end; ++p3)
        res.addRoute({base_price + p3->price,
                      p3->arr - f1.dep,
                      3,
                      {f1.id, p2->id, p3->id}});
    }
  }
}

inline SearchResult searchSequential(const FlightIndex &idx, uint16_t from_id,
                                     uint16_t to_id, const CompactFlight *base,
                                     std::size_t n_first,
                                     std::vector<ThreadStat> *stats) {
  const auto t0 = std::chrono::steady_clock::now();
  SearchResult res;
  processRange(idx, from_id, to_id, base, 0, n_first, res);
  if (stats)
    stats->assign(1, {res.count, elapsedNs(t0)});
  return res;
}

inline SearchResult searchChunking(const FlightIndex &idx, uint16_t from_id,
                                   uint16_t to_id, const CompactFlight *base,
                                   std::size_t n_first, int threads,
                                   std::size_t threshold,
                                   std::vector<ThreadStat> *stats) {
  const std::size_t n_threads = static_cast<std::size_t>(threads);
  if (stats)
    stats->assign(n_threads, {});
  if (n_first == 0)
    return {};

  std::atomic<std::size_t> next{0};
  std::vector<SearchResult> results(n_threads);

  auto worker = [&](std::size_t tid) {
    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t beg; (beg = next.fetch_add(threshold)) < n_first;)
      processRange(idx, from_id, to_id, base, beg,
                   std::min(beg + threshold, n_first), results[tid]);
    if (stats)
      (*stats)[tid] = {results[tid].count, elapsedNs(t0)};
  };

  {
    std::vector<std::jthread> pool;
    pool.reserve(n_threads - 1);
    for (std::size_t t = 1; t < n_threads; ++t)
      pool.emplace_back(worker, t);
    worker(0);
  }

  SearchResult merged;
  for (auto &r : results)
    merged.merge(r);
  return merged;
}

inline SearchResult searchArena(const FlightIndex &idx, uint16_t from_id,
                                uint16_t to_id, const CompactFlight *base,
                                std::size_t n_first, int threads,
                                std::size_t threshold,
                                std::vector<ThreadStat> *stats) {
  const std::size_t n_threads = static_cast<std::size_t>(threads);
  if (stats)
    stats->assign(n_threads, {});
  if (n_first == 0)
    return {};

  tbb::task_arena arena(threads);
  std::vector<std::atomic<uint64_t>> stat_routes(n_threads), stat_ns(n_threads);

  SearchResult merged = arena.execute([&] {
    return tbb::parallel_reduce(
        tbb::blocked_range<std::size_t>(0, n_first,
                                        std::max<std::size_t>(1, threshold)),
        SearchResult{},
        [&](const tbb::blocked_range<std::size_t> &r, SearchResult res) {
          const auto t0 = stats ? std::chrono::steady_clock::now()
                                : std::chrono::steady_clock::time_point{};
          const uint64_t before = res.count;
          processRange(idx, from_id, to_id, base, r.begin(), r.end(), res);
          if (stats) {
            const int slot = tbb::this_task_arena::current_thread_index();
            if (slot >= 0 && slot < threads) {
              stat_routes[slot].fetch_add(res.count - before);
              stat_ns[slot].fetch_add(elapsedNs(t0));
            }
          }
          return res;
        },
        [](SearchResult a, const SearchResult &b) {
          a.merge(b);
          return a;
        },
        tbb::simple_partitioner{});
  });

  if (stats) {
    for (std::size_t t = 0; t < n_threads; ++t)
      (*stats)[t] = {stat_routes[t].load(), stat_ns[t].load()};
  }
  return merged;
}

} // namespace lab3
