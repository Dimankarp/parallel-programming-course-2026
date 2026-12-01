#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "index.hpp"
#include "search.hpp"

namespace {

using namespace lab3;

enum class RunMode { Seq, Chunking, Arena };

struct Options {
  RunMode mode = RunMode::Seq;
  int threads = 2;
  std::size_t threshold = 4;
  std::string schedule_path;
  std::string queries_path;
  std::string only_query;
  bool stats = false;
};

Options parseArgs(int argc, char **argv) {
  Options opt;
  const auto data_dir =
      std::filesystem::weakly_canonical(argv[0]).parent_path() / ".." / ".." /
      "data";
  opt.schedule_path = (data_dir / "schedule.bin").string();
  opt.queries_path = (data_dir / "queries.txt").string();

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto need = [&]() -> std::string { return argv[++i]; };
    if (arg == "--mode") {
      const auto v = need();
      if (v == "seq")
        opt.mode = RunMode::Seq;
      else if (v == "chunking")
        opt.mode = RunMode::Chunking;
      else
        opt.mode = RunMode::Arena;
    } else if (arg == "--threads")
      opt.threads = std::max(1, std::stoi(need()));
    else if (arg == "--threshold")
      opt.threshold = static_cast<std::size_t>(std::stoull(need()));
    else if (arg == "--schedule")
      opt.schedule_path = need();
    else if (arg == "--queries")
      opt.queries_path = need();
    else if (arg == "--query")
      opt.only_query = need();
    else if (arg == "--stats")
      opt.stats = true;
    else if (arg == "--help" || arg == "-h") {
      std::cout << "Usage: search [--mode seq|chunking|arena] [--threads N] "
                   "[--threshold K]\n"
                   "              [--schedule path] [--queries path] [--query "
                   "Q1] [--stats]\n";
      std::exit(0);
    }
  }
  return opt;
}

} // namespace

int main(int argc, char **argv) {
  const auto opt = parseArgs(argc, argv);
  const auto idx = FlightIndex::load(opt.schedule_path);
  const auto queries = loadQueries(opt.queries_path);

  for (const auto &q : queries) {
    if (!opt.only_query.empty() && q.id != opt.only_query)
      continue;

    const int32_t from_id = idx.findAirport(q.from_code);
    const int32_t to_id = idx.findAirport(q.to_code);
    SearchResult res;
    std::vector<ThreadStat> stats;
    auto *stats_ptr = opt.stats ? &stats : nullptr;

    const auto t0 = std::chrono::steady_clock::now();
    if (from_id >= 0 && to_id >= 0 && from_id != to_id) {
      const auto [f_beg, f_end] =
          idx.fromRange(static_cast<uint16_t>(from_id));
      const auto *first_beg = std::lower_bound(
          f_beg, f_end, q.day * MINUTES_PER_DAY,
          [](const CompactFlight &f, int32_t d) { return f.dep < d; });
      const auto *first_end = std::upper_bound(
          first_beg, f_end, (q.day + 1) * MINUTES_PER_DAY - 1,
          [](int32_t d, const CompactFlight &f) { return d < f.dep; });
      const auto n_first = static_cast<std::size_t>(first_end - first_beg);

      if (opt.mode == RunMode::Seq)
        res = searchSequential(idx, from_id, to_id, first_beg, n_first, stats_ptr);
      else if (opt.mode == RunMode::Chunking)
        res = searchChunking(idx, from_id, to_id, first_beg, n_first, opt.threads,
                             opt.threshold, stats_ptr);
      else
        res = searchArena(idx, from_id, to_id, first_beg, n_first, opt.threads,
                          opt.threshold, stats_ptr);
    }
    const auto ms = elapsedNs(t0) / 1000000;

    std::cout << q.id << ' ' << q.from_code << ' ' << q.to_code << ' '
              << q.day << " count=" << res.count << " ms=" << ms << '\n';
    for (const auto &r : res.top) {
      std::cout << "  " << r.price << ' ' << r.duration << ' ';
      for (uint8_t k = 0; k < r.len; ++k)
        std::cout << (k ? "-" : "") << r.ids[k];
      std::cout << '\n';
    }
    if (opt.stats) {
      for (std::size_t t = 0; t < stats.size(); ++t) {
        std::cerr << q.id << " thread=" << t << " routes=" << stats[t].routes
                  << " ms=" << (static_cast<double>(stats[t].time_ns) / 1e6)
                  << '\n';
      }
    }
  }
  return 0;
}
