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

struct AbortException {};

thread_local Scheduler *sched;
thread_local int self;

} // namespace

Scheduler::Scheduler() {}

Scheduler::~Scheduler() {
  for (auto &t : threads) {
    if (t.thread && t.thread->joinable()) {
      t.thread->join();
    }
  }
}

Scheduler *Scheduler::current() { return sched; }
int Scheduler::self_thread() { return self; }

void Scheduler::spawn(std::function<void()> body) {
  Thread t;
  t.body = std::move(body);
  t.status = ThreadStatus::WORK;
  t.id = threads.size();
  threads.push_back(std::move(t));
}

void Scheduler::yield_to_sched(ThreadStatus new_status) {
  threads[self].status = new_status;
  sched_sem.release();
  threads[self].run_lock->acquire();
  if (aborted) {
    throw AbortException{};
  }
}

bool Scheduler::should_pause() const { return threads[self].touched_shared; }

void Scheduler::pause_if_needed() {
  if (threads[self].touched_shared) {
    threads[self].touched_shared = false;
    yield_to_sched(ThreadStatus::WAIT_MOVE);
  }
}

void Scheduler::mark_touched(const std::string &log_msg) {
  threads[self].touched_shared = true;
  if (logging && !aborted) {
    log.push_back(std::string(1, letter(self)) + "  " + log_msg);
  }
}

void Scheduler::wait_cond(std::function<bool()> cond) {
  threads[self].touched_shared = false;
  threads[self].cond = std::move(cond);
  yield_to_sched(ThreadStatus::COND);
}

void Scheduler::register_mut(std::string name) {
  name_to_mut[name] = mutexes.size();
  mutexes.push_back(MutexState{std::move(name), std::nullopt});
}
MutexState &Scheduler::get_mut_state(const std::string &name) {
  return mutexes[name_to_mut.at(name)];
}

void Scheduler::wait_lock(std::string lock) {
  threads[self].lock_name = std::move(lock);
  yield_to_sched(ThreadStatus::WAIT_LOCK);
}

void Scheduler::wake_lock_waiters(const std::string &lock) {
  for (auto &t : threads) {
    if (t.status == ThreadStatus::WAIT_LOCK && t.lock_name == lock) {
      t.lock_name.clear();
      t.status = ThreadStatus::WAIT_MOVE;
    }
  }
}

void Scheduler::run(Strategy &strat) {
  for (auto &t : threads) {
    size_t id = t.id;
    t.thread = std::make_unique<std::thread>([this, id]() {
      sched = this;
      self = static_cast<int>(id);
      threads[id].run_lock->acquire();
      if (!aborted) {
        try {
          threads[id].body();
        } catch (const AbortException &) {
        }
      }
      threads[id].status = ThreadStatus::FINISHED;
      if (!aborted) {
        sched_sem.release();
      }
    });
    t.run_lock->release();
    sched_sem.acquire();
  }

  int last = -1;
  while (true) {
    std::vector<int> enabled;
    bool any_alive = false;
    for (auto &t : threads) {
      if (t.status == ThreadStatus::FINISHED) {
        continue;
      }
      any_alive = true;
      if (t.status == ThreadStatus::WAIT_MOVE ||
          (t.status == ThreadStatus::COND && t.cond())) {
        enabled.push_back(static_cast<int>(t.id));
      }
    }
    if (!any_alive) {
      break;
    }
    if (enabled.empty()) {
      deadlock = "held={";
      bool first = true;
      for (const auto &m : mutexes) {
        if (m.held_by.has_value()) {
          if (!first) {
            deadlock += ", ";
          }
          first = false;
          deadlock += m.name + ":" + letter(*m.held_by);
        }
      }
      deadlock += "}";
      aborted = true;
      for (auto &t : threads) {
        if (t.status != ThreadStatus::FINISHED) {
          t.run_lock->release();
        }
      }
      break;
    }

    last = strat.pick(enabled, last);
    trace += letter(last);
    threads[last].status = ThreadStatus::WORK;
    threads[last].run_lock->release();
    sched_sem.acquire();
  }

  for (auto &t : threads) {
    if (t.thread && t.thread->joinable()) {
      t.thread->join();
    }
  }
}

std::string Scheduler::trace_string() const { return trace; }

void point() { sched->mark_touched("window"); }

void await(std::function<bool()> cond) {
  if (sched->should_pause() || !cond()) {
    do {
      sched->wait_cond(cond);
    } while (!cond());
  }
  sched->mark_touched("await done");
}

} // namespace sched
