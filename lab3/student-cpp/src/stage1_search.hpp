#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

#include <tbb/blocked_range.h>
#include <tbb/parallel_reduce.h>
#include <tbb/partitioner.h>
#include <tbb/task_arena.h>

#include "stage1_index.hpp"

namespace lab3::stage1 {

struct Route {
    int32_t price = 0, duration = 0;
    uint8_t len = 0;
    int32_t ids[3]{};

    bool operator<(const Route& o) const {
        if (price != o.price) return price < o.price;
        if (duration != o.duration) return duration < o.duration;
        const uint8_t n = std::min(len, o.len);
        for (uint8_t i = 0; i < n; ++i) {
            if (ids[i] != o.ids[i]) return ids[i] < o.ids[i];
        }
        return len < o.len;
    }
};

struct SearchResult {
    uint64_t count = 0;
    std::array<Route, 10> top{};
    int top_size = 0;

    void insertTop(const Route& r) {
        if (top_size == 10 && !(r < top[9])) return;
        int pos = top_size == 10 ? 9 : top_size;
        while (pos > 0 && r < top[pos - 1]) {
            top[pos] = top[pos - 1];
            --pos;
        }
        top[pos] = r;
        if (top_size < 10) ++top_size;
    }

    void addRoute(const Route& r) {
        ++count;
        insertTop(r);
    }

    void merge(const SearchResult& o) {
        count += o.count;
        for (int i = 0; i < o.top_size; ++i) {
            if (top_size == 10 && !(o.top[i] < top[9])) break;
            insertTop(o.top[i]);
        }
    }
};

struct ThreadStat {
    uint64_t routes = 0;
    uint64_t time_ns = 0;
};

inline void processRange(const FlightIndex& idx,
                         uint16_t from_id,
                         uint16_t to_id,
                         const CompactFlight* base,
                         std::size_t beg,
                         std::size_t end,
                         SearchResult& res) {
    for (std::size_t i = beg; i < end; ++i) {
        const auto& f1 = base[i];
        const uint16_t a = f1.to;
        if (a == from_id) continue;
        if (a == to_id) {
            res.addRoute({f1.price, f1.arr - f1.dep, 1, {f1.id, 0, 0}});
            continue;
        }

        const auto [a_beg, a_end] = idx.fromRange(a);
        const auto* f2_beg = lowerDep(a_beg, a_end, f1.arr + kMinTransfer);
        const auto* f2_end = upperDep(f2_beg, a_end, f1.arr + kMaxTransfer);

        for (const auto* p2 = f2_beg; p2 < f2_end; ++p2) {
            const uint16_t b = p2->to;
            if (b == from_id || b == a) continue;
            if (b == to_id) {
                res.addRoute({f1.price + p2->price, p2->arr - f1.dep, 2, {f1.id, p2->id, 0}});
                continue;
            }

            const auto [b_beg, b_end] = idx.pairRange(b, to_id);
            if (b_beg == b_end) continue;
            const auto* f3_beg = lowerDep(b_beg, b_end, p2->arr + kMinTransfer);
            const auto* f3_end = upperDep(f3_beg, b_end, p2->arr + kMaxTransfer);
            if (f3_beg == f3_end) continue;

            const int32_t base_price = f1.price + p2->price;
            if (res.top_size == 10 && base_price > res.top[9].price) {
                res.count += static_cast<uint64_t>(f3_end - f3_beg);
                continue;
            }
            for (const auto* p3 = f3_beg; p3 < f3_end; ++p3) {
                res.addRoute({base_price + p3->price, p3->arr - f1.dep, 3, {f1.id, p2->id, p3->id}});
            }
        }
    }
}

inline SearchResult runSeq(const FlightIndex& idx, uint16_t from_id, uint16_t to_id,
                           const CompactFlight* base, std::size_t n_first,
                           std::vector<ThreadStat>* stats) {
    const auto t0 = std::chrono::steady_clock::now();
    SearchResult res;
    processRange(idx, from_id, to_id, base, 0, n_first, res);
    if (stats) {
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        stats->assign(1, {res.count, static_cast<uint64_t>(ns)});
    }
    return res;
}

inline SearchResult runThreads(const FlightIndex& idx, uint16_t from_id, uint16_t to_id,
                               const CompactFlight* base, std::size_t n_first,
                               int threads, std::size_t threshold,
                               std::vector<ThreadStat>* stats) {
    if (n_first == 0) {
        if (stats) stats->assign(static_cast<std::size_t>(threads), {});
        return {};
    }
    const std::size_t chunk = std::max<std::size_t>(1, threshold);
    std::atomic<std::size_t> next{0};
    struct Local { SearchResult res; ThreadStat stat; };
    std::vector<Local> locals(static_cast<std::size_t>(threads));

    auto worker = [&](int tid) {
        const auto t0 = std::chrono::steady_clock::now();
        auto& loc = locals[static_cast<std::size_t>(tid)];
        for (;;) {
            const std::size_t beg = next.fetch_add(chunk, std::memory_order_relaxed);
            if (beg >= n_first) break;
            processRange(idx, from_id, to_id, base, beg, std::min(beg + chunk, n_first), loc.res);
        }
        if (stats) {
            const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
            loc.stat = {loc.res.count, static_cast<uint64_t>(ns)};
        }
    };

    {
        std::vector<std::jthread> pool;
        pool.reserve(static_cast<std::size_t>(threads - 1));
        for (int t = 1; t < threads; ++t) pool.emplace_back(worker, t);
        worker(0);
    }

    SearchResult merged;
    if (stats) stats->resize(static_cast<std::size_t>(threads));
    for (int t = 0; t < threads; ++t) {
        merged.merge(locals[static_cast<std::size_t>(t)].res);
        if (stats) (*stats)[static_cast<std::size_t>(t)] = locals[static_cast<std::size_t>(t)].stat;
    }
    return merged;
}

inline SearchResult runTbb(const FlightIndex& idx, uint16_t from_id, uint16_t to_id,
                           const CompactFlight* base, std::size_t n_first,
                           int threads, std::size_t threshold,
                           std::vector<ThreadStat>* stats) {
    if (n_first == 0) {
        if (stats) stats->assign(static_cast<std::size_t>(threads), {});
        return {};
    }
    tbb::task_arena arena(threads);
    std::vector<std::atomic<uint64_t>> stat_routes(static_cast<std::size_t>(threads));
    std::vector<std::atomic<uint64_t>> stat_ns(static_cast<std::size_t>(threads));

    SearchResult merged = arena.execute([&] {
        return tbb::parallel_reduce(
            tbb::blocked_range<std::size_t>(0, n_first, std::max<std::size_t>(1, threshold)),
            SearchResult{},
            [&](const tbb::blocked_range<std::size_t>& r, SearchResult res) {
                if (!stats) {
                    processRange(idx, from_id, to_id, base, r.begin(), r.end(), res);
                    return res;
                }
                const int slot = tbb::this_task_arena::current_thread_index();
                const auto t0 = std::chrono::steady_clock::now();
                const uint64_t before = res.count;
                processRange(idx, from_id, to_id, base, r.begin(), r.end(), res);
                const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
                if (slot >= 0 && slot < threads) {
                    stat_routes[slot].fetch_add(res.count - before, std::memory_order_relaxed);
                    stat_ns[slot].fetch_add(static_cast<uint64_t>(ns), std::memory_order_relaxed);
                }
                return res;
            },
            [](SearchResult a, const SearchResult& b) { a.merge(b); return a; },
            tbb::simple_partitioner{});
    });

    if (stats) {
        stats->resize(static_cast<std::size_t>(threads));
        for (int t = 0; t < threads; ++t) {
            (*stats)[t] = {stat_routes[t].load(std::memory_order_relaxed), stat_ns[t].load(std::memory_order_relaxed)};
        }
    }
    return merged;
}

}  // namespace lab3::stage1
