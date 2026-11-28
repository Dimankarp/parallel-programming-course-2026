#pragma once
// Этап 2: лок, о котором знает планировщик. Поток, ждущий занятый лок, не
// попадает в enabled; обычный std::mutex здесь нельзя — поток уснёт с ходом в
// руках и всё зависнет. Лог: "lock <имя>", "unlock <имя>". Планировщик должен
// знать все локи, чтобы печатать held={a:A, b:B}.
#include <stdexcept>
#include <string>

#include "scheduler.hpp"

namespace sched {

class sched_mutex {
public:
  // Создаётся в setup() тестовой программы; зарегистрируйте лок в планировщике
  // s.
  sched_mutex(Scheduler &s, std::string name)
      : name(std::move(name)), sched{s} {
    s.register_mut(this->name);
  }
  sched_mutex(const sched_mutex &) = delete;

  // Пауза; если лок занят — ждать, не участвуя в выборе; затем стать
  // владельцем.
  void lock() {
    sched.pause_if_needed();
    auto &s = sched.get_mut_state(name);
    while (s.held_by.has_value()) {
      sched.wait_lock(name);
    }
    s.held_by = sched.self_thread();
    sched.mark_touched("lock " + name);
  }
  // Пауза; освободить лок, ждавшие потоки снова могут быть выбраны.
  void unlock() {
    if (sched.is_aborted()) {
      return;
    }
    sched.pause_if_needed();
    auto &s = sched.get_mut_state(name);
    s.held_by.reset();
    sched.wake_lock_waiters(name);
    sched.mark_touched("unlock " + name);
  }

  const std::string name;

private:
  Scheduler &sched;
};

// RAII: lock сейчас, unlock на закрывающей скобке. Выдан готовым.
class sched_guard {
public:
  explicit sched_guard(sched_mutex &m) : m_(m) { m_.lock(); }
  ~sched_guard() noexcept(false) { m_.unlock(); }
  sched_guard(const sched_guard &) = delete;

private:
  sched_mutex &m_;
};

} // namespace sched
