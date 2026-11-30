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
#include "stage2_common.hpp"

namespace {

using lab3::answer;
using lab3::clock;
using lab3::kit;
using lab3::price_key;
using lab3::price_result;
using lab3::search;
using lab3::stage2::SearchPlan;

class BlockingLimiter {
public:
    explicit BlockingLimiter(const kit& k) {
        for (const auto& [airline, lim] : k.limits) _slots[airline].limit = lim;
    }

    bool acquire(const std::string& airline, clock::time_point deadline, std::stop_token stop) {
        auto it = _slots.find(airline);
        if (it == _slots.end()) return true;
        auto& slot = it->second;
        std::unique_lock lk(slot.mu);
        if (!slot.cv.wait_until(lk, stop, deadline, [&] { return slot.in_flight < slot.limit; })) return false;
        ++slot.in_flight;
        return true;
    }

    void release(const std::string& airline) {
        auto it = _slots.find(airline);
        if (it == _slots.end()) return;
        auto& slot = it->second;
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
    std::stop_source stop_src;
    std::atomic<std::size_t> pending{0};
    std::atomic<bool> finished{false};

    void completeOnce() {
        if (!finished.exchange(true, std::memory_order_acq_rel)) {
            done(plan.buildAnswer(*s, results));
        }
    }
};

class BlockingAggregator : public lab3::aggregator {
public:
    explicit BlockingAggregator(kit& k)
        : _kit(k),
          _limiter(k),
          _margin(std::chrono::milliseconds(std::max(1, k.int_option("margin", 10)))) {
        const int pool_size = std::max(1, k.int_option("pool", 64));
        _workers.reserve(static_cast<std::size_t>(pool_size));
        for (int i = 0; i < pool_size; ++i) {
            _workers.emplace_back([this](std::stop_token st) { workerLoop(st); });
        }
        _timer_thread = std::jthread([this](std::stop_token st) { timerLoop(st); });
    }

    ~BlockingAggregator() override {
        {
            std::lock_guard lk(_queue_mu);
            _stopping = true;
        }
        _queue_cv.notify_all();
        _timer_thread.request_stop();
        _timer_cv.notify_all();
        for (auto& w : _workers) w.request_stop();
    }

    void search(std::shared_ptr<const lab3::search> s, std::function<void(answer)> done) override {
        auto plan = SearchPlan::build(*s);
        if (plan.keys.empty()) {
            done(answer::of(*s, {}));
            return;
        }

        auto state = std::make_shared<BlockingSearchState>();
        state->s = std::move(s);
        state->results.resize(plan.keys.size());
        state->pending.store(plan.keys.size(), std::memory_order_relaxed);
        state->done = std::move(done);
        state->cutoff = std::max(clock::now(), state->s->deadline - _margin);
        state->plan = std::move(plan);

        {
            std::lock_guard lk(_timer_mu);
            _deadlines.emplace_back(state->cutoff, state);
        }
        _timer_cv.notify_one();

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

    void runTask(const Task& task) {
        auto& st = *task.state;
        const auto& key = st.plan.keys[task.key_idx];
        auto stop_tok = st.stop_src.get_token();

        while (!stop_tok.stop_requested()) {
            const auto rem = st.cutoff - clock::now();
            if (rem <= clock::duration::zero()) break;
            if (!_limiter.acquire(key.airline, st.cutoff, stop_tok)) break;

            const auto req_rem = st.cutoff - clock::now();
            price_result res;
            if (req_rem > clock::duration::zero() && !stop_tok.stop_requested()) {
                res = _kit.client.get(key, st.s->id, req_rem, stop_tok);
            }
            _limiter.release(key.airline);

            if (res.k == price_result::kind::err && !stop_tok.stop_requested() && clock::now() < st.cutoff) {
                continue;
            }
            st.results[task.key_idx] = std::move(res);
            break;
        }

        if (st.pending.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            st.completeOnce();
        }
    }

    void workerLoop(std::stop_token st) {
        while (!st.stop_requested()) {
            Task task;
            {
                std::unique_lock lk(_queue_mu);
                _queue_cv.wait(lk, st, [&] { return _stopping || !_tasks.empty(); });
                if (_stopping && _tasks.empty()) return;
                if (_tasks.empty()) continue;
                task = std::move(_tasks.front());
                _tasks.pop_front();
            }
            runTask(task);
        }
    }

    void timerLoop(std::stop_token st) {
        std::unique_lock lk(_timer_mu);
        while (!st.stop_requested()) {
            if (_deadlines.empty()) {
                _timer_cv.wait(lk, st, [&] { return !_deadlines.empty(); });
                continue;
            }
            auto min_it = std::min_element(_deadlines.begin(), _deadlines.end(),
                                           [](const auto& a, const auto& b) { return a.first < b.first; });
            const auto next_tp = min_it->first;
            _timer_cv.wait_until(lk, st, next_tp, [&] {
                return std::any_of(_deadlines.begin(), _deadlines.end(),
                                   [next_tp](const auto& e) { return e.first < next_tp; });
            });
            const auto now = clock::now();
            for (auto it = _deadlines.begin(); it != _deadlines.end();) {
                if (it->first <= now) {
                    if (auto sp = it->second.lock()) {
                        if (!sp->finished.load(std::memory_order_acquire)) sp->stop_src.request_stop();
                    }
                    it = _deadlines.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }

    kit& _kit;
    BlockingLimiter _limiter;
    clock::duration _margin;

    std::mutex _queue_mu;
    std::condition_variable_any _queue_cv;
    std::deque<Task> _tasks;
    bool _stopping = false;
    std::vector<std::jthread> _workers;

    std::mutex _timer_mu;
    std::condition_variable_any _timer_cv;
    std::vector<std::pair<clock::time_point, std::weak_ptr<BlockingSearchState>>> _deadlines;
    std::jthread _timer_thread;
};

LAB3_REGISTER("blocking", BlockingAggregator);

}  // namespace
