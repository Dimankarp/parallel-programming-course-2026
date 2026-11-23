// Этап 1–2: реализация Scheduler, point() и await().
// Сейчас все методы бросают исключение «TODO»: заполните их по заданию этапов 1
// и 2. Деструктор должен дождаться (join) всех запущенных потоков, в том числе
// после deadlock.
#include "scheduler.hpp"

#include <semaphore>
#include <stdexcept>

namespace sched {

namespace {
char letter(size_t thread) { return 'A' + thread; }

thread_local Scheduler *sched;
thread_local int self;

} // namespace

Scheduler::Scheduler() {}

Scheduler::~Scheduler() {}

void Scheduler::spawn(std::function<void()> body) {
  threads.emplace_back(std::move(body), ThreadStatus::WORK);
}

void Scheduler::run(Strategy &strat) {
  std::vector<int> enabled;
  int index = 0;
  for (auto &t : threads) {
    t.thread = std::make_unique<std::thread>([&, this]() {
      sched = this;
      self = index;
      t.run_lock->acquire();
      t.body();
    });

    // TODO Wait for lock?

    if (t.status != ThreadStatus::FINISHED) {
      enabled.push_back(index);
    }
    index++;
  }

  int last = index - 1;

  while (!enabled.empty()) {
    last = strat.pick(enabled, last);
    threads[last].run_lock->release();
    // TODO Wait for lock?
  }
}

std::string Scheduler::trace_string() const {
  throw std::logic_error("TODO этап 1: Scheduler::trace_string");
}

void point() { throw std::logic_error("TODO этап 1: sched::point"); }

void await(std::function<bool()>) {
  throw std::logic_error("TODO этап 1: sched::await");
}

} // namespace sched
