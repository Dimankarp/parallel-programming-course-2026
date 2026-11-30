#include <algorithm>
#include <chrono>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include <boost/asio.hpp>

#include "aggregator.hpp"
#include "stage2_common.hpp"

namespace {

namespace asio = boost::asio;

using lab3::answer;
using lab3::clock;
using lab3::kit;
using lab3::price_result;
using lab3::search;
using lab3::stage2::SearchPlan;

class AsyncLimiter {
public:
    explicit AsyncLimiter(const kit& k) {
        for (const auto& [airline, lim] : k.limits) _slots[airline].limit = lim;
    }

    asio::awaitable<bool> acquire(const std::string& airline) {
        auto it = _slots.find(airline);
        if (it == _slots.end()) co_return true;
        auto& slot = it->second;

        std::shared_ptr<Waiter> waiter;
        {
            std::lock_guard lk(slot.mu);
            if (slot.in_flight < slot.limit) {
                ++slot.in_flight;
                co_return true;
            }
            auto ex = co_await asio::this_coro::executor;
            waiter = std::make_shared<Waiter>(ex);
            slot.waiters.push_back(waiter);
        }

        co_await waiter->timer.async_wait(asio::as_tuple(asio::use_awaitable));
        if (waiter->granted) co_return true;

        std::lock_guard lk(slot.mu);
        waiter->cancelled = true;
        co_return false;
    }

    void release(const std::string& airline) {
        auto it = _slots.find(airline);
        if (it == _slots.end()) return;
        auto& slot = it->second;
        std::shared_ptr<Waiter> wake;
        {
            std::lock_guard lk(slot.mu);
            while (!slot.waiters.empty()) {
                auto w = slot.waiters.front();
                slot.waiters.pop_front();
                if (!w->cancelled) {
                    w->granted = true;
                    wake = std::move(w);
                    break;
                }
            }
            if (!wake) --slot.in_flight;
        }
        if (wake) wake->timer.cancel();
    }

private:
    struct Waiter {
        explicit Waiter(const asio::any_io_executor& ex)
            : timer(ex, asio::steady_timer::time_point::max()) {}
        asio::steady_timer timer;
        bool granted = false;
        bool cancelled = false;
    };

    struct Slot {
        std::mutex mu;
        int limit = 1;
        int in_flight = 0;
        std::deque<std::shared_ptr<Waiter>> waiters;
    };

    std::unordered_map<std::string, Slot> _slots;
};

struct CoroSearchState {
    CoroSearchState(std::shared_ptr<const search> s,
                    SearchPlan plan,
                    std::function<void(answer)> done,
                    const asio::strand<asio::io_context::executor_type>& strand,
                    clock::time_point cutoff)
        : s(std::move(s)),
          plan(std::move(plan)),
          results(this->plan.keys.size()),
          done(std::move(done)),
          timer(strand, cutoff),
          signals(this->plan.keys.size()),
          pending(this->plan.keys.size()) {}

    void onTaskDone() {
        if (--pending == 0 && !finished) {
            finished = true;
            timer.cancel();
            done(plan.buildAnswer(*s, results));
        }
    }

    std::shared_ptr<const search> s;
    SearchPlan plan;
    std::vector<price_result> results;
    std::function<void(answer)> done;
    asio::steady_timer timer;
    std::vector<asio::cancellation_signal> signals;
    std::size_t pending = 0;
    bool finished = false;
};

class CoroAggregator : public lab3::aggregator {
public:
    explicit CoroAggregator(kit& k)
        : _kit(k),
          _limiter(k),
          _margin(std::chrono::milliseconds(std::max(1, k.int_option("margin", 10)))),
          _work(asio::make_work_guard(_ioc)) {
        const int n_threads = std::max(1, k.int_option("threads", 1));
        _threads.reserve(static_cast<std::size_t>(n_threads));
        for (int i = 0; i < n_threads; ++i) {
            _threads.emplace_back([this] { _ioc.run(); });
        }
    }

    ~CoroAggregator() override {
        _work.reset();
        _ioc.stop();
        _threads.clear();
    }

    void search(std::shared_ptr<const lab3::search> s, std::function<void(answer)> done) override {
        auto plan = SearchPlan::build(*s);
        if (plan.keys.empty()) {
            done(answer::of(*s, {}));
            return;
        }

        const auto cutoff = std::max(clock::now(), s->deadline - _margin);
        auto strand = asio::make_strand(_ioc);
        auto state = std::make_shared<CoroSearchState>(
            std::move(s), std::move(plan), std::move(done), strand, cutoff);

        state->timer.async_wait([state](const boost::system::error_code& ec) {
            if (!ec && !state->finished) {
                for (auto& sig : state->signals) sig.emit(asio::cancellation_type::terminal);
            }
        });

        for (std::size_t i = 0; i < state->plan.keys.size(); ++i) {
            asio::co_spawn(
                strand,
                fetchKey(state->plan.keys[i], state->s->id, cutoff, state->results[i]),
                asio::bind_cancellation_slot(
                    state->signals[i].slot(),
                    [state](std::exception_ptr) { state->onTaskDone(); }));
        }
    }

private:
    asio::awaitable<void> fetchKey(const lab3::price_key& key,
                                   uint64_t search_id,
                                   clock::time_point cutoff,
                                   price_result& out) {
        while (clock::now() < cutoff) {
            if (!(co_await _limiter.acquire(key.airline))) co_return;
            price_result res = co_await _kit.client.async_get(key, search_id);
            _limiter.release(key.airline);
            if (res.k == price_result::kind::err && clock::now() < cutoff) continue;
            out = std::move(res);
            co_return;
        }
    }

    kit& _kit;
    AsyncLimiter _limiter;
    clock::duration _margin;
    asio::io_context _ioc;
    asio::executor_work_guard<asio::io_context::executor_type> _work;
    std::vector<std::jthread> _threads;
};

LAB3_REGISTER("coro", CoroAggregator);

}  // namespace
