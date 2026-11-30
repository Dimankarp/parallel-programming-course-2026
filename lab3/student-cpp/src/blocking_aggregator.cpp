#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <unordered_map>
#include <vector>

#include "aggregator.hpp"
#include "common.hpp"

namespace {

using lab3::answer;
using lab3::clock;
using lab3::kit;
using lab3::price_key;
using lab3::price_result;
using lab3::search;
using lab3::SearchPlan;

class BlockingLimiter {
public:
  explicit BlockingLimiter(const kit &k) {
    for (const auto &[airline, lim] : k.limits)
      _slots[airline].limit = lim;
  }

  bool acquire(const std::string &airline, clock::time_point deadline,
               std::stop_token stop) {
    auto it = _slots.find(airline);
    if (it == _slots.end())
      return true;
    auto &slot = it->second;
    std::unique_lock lk(slot.mu);
    if (!slot.cv.wait_until(lk, stop, deadline,
                            [&] { return slot.in_flight < slot.limit; }))
      return false;
    ++slot.in_flight;
    return true;
  }

  void release(const std::string &airline) {
    auto it = _slots.find(airline);
    if (it == _slots.end())
      return;
    auto &slot = it->second;
    {
      std::lock_guard lk(slot.mu);
      --slot.in_flight;
    }
    slot.cv.notify_one();
  }

private:
  struct Slot {
    std::mutex mu;
    std::condition_variable_any cv;
    int limit = 1;
    int in_flight = 0;
  };
  std::unordered_map<std::string, Slot> _slots;
};

struct BlockingSearchState {
  std::shared_ptr<const search> s;
  SearchPlan plan;
  std::vector<price_result> results;
  std::function<void(answer)> done;
  clock::time_point cutoff;
  std::atomic<std::size_t> pending{0};
};

class BlockingAggregator : public lab3::aggregator {
public:
  explicit BlockingAggregator(kit &k)
      : _kit(k), _limiter(k), _margin(std::chrono::milliseconds(
                                  std::max(1, k.int_option("margin", 10)))) {
    const int pool_size = std::max(1, k.int_option("pool", 64));
    _workers.reserve(static_cast<std::size_t>(pool_size));
    for (int i = 0; i < pool_size; ++i) {
      _workers.emplace_back([this](std::stop_token st) { workerLoop(st); });
    }
  }

  ~BlockingAggregator() override {
    {
      std::lock_guard lk(_queue_mu);
      _stopping = true;
    }
    _queue_cv.notify_all();
    for (auto &w : _workers)
      w.request_stop();
  }

  void search(std::shared_ptr<const lab3::search> s,
              std::function<void(answer)> done) override {
    auto plan = SearchPlan::build(*s);
    if (plan.keys.empty()) {
      done(answer::of(*s, {}));
      return;
    }

    auto state = std::make_shared<BlockingSearchState>();
    state->s = std::move(s);
    state->results.resize(plan.keys.size());
    state->pending.store(plan.keys.size());
    state->done = std::move(done);
    state->cutoff = std::max(clock::now(), state->s->deadline - _margin);
    state->plan = std::move(plan);

    {
      std::lock_guard lk(_queue_mu);
      for (std::size_t i = 0; i < state->plan.keys.size(); ++i) {
        _tasks.push_back({state, i});
      }
    }
    _queue_cv.notify_all();
  }

private:
  struct Task {
    std::shared_ptr<BlockingSearchState> state;
    std::size_t key_idx = 0;
  };

  void runTask(const Task &task, std::stop_token stop_tok) {
    auto &st = *task.state;
    const auto &key = st.plan.keys[task.key_idx];

    while (!stop_tok.stop_requested() && clock::now() < st.cutoff) {
      if (!_limiter.acquire(key.airline, st.cutoff, stop_tok))
        break;

      const auto req_rem = st.cutoff - clock::now();
      price_result res;
      if (req_rem > clock::duration::zero() && !stop_tok.stop_requested()) {
        res = _kit.client.get(key, st.s->id, req_rem, stop_tok);
      }
      _limiter.release(key.airline);

      if (res.k == price_result::kind::err && !stop_tok.stop_requested() &&
          clock::now() < st.cutoff) {
        continue;
      }
      st.results[task.key_idx] = std::move(res);
      break;
    }

    if (st.pending.fetch_sub(1) == 1) {
      st.done(st.plan.buildAnswer(*st.s, st.results));
    }
  }

  void workerLoop(std::stop_token st) {
    while (!st.stop_requested()) {
      Task task;
      {
        std::unique_lock lk(_queue_mu);
        _queue_cv.wait(lk, st, [&] { return _stopping || !_tasks.empty(); });
        if (_stopping && _tasks.empty())
          return;
        if (_tasks.empty())
          continue;
        task = std::move(_tasks.front());
        _tasks.pop_front();
      }
      runTask(task, st);
    }
  }

  kit &_kit;
  BlockingLimiter _limiter;
  clock::duration _margin;

  std::mutex _queue_mu;
  std::condition_variable_any _queue_cv;
  std::deque<Task> _tasks;
  bool _stopping = false;
  std::vector<std::jthread> _workers;
};

LAB3_REGISTER("blocking", BlockingAggregator);

} // namespace
