#pragma once
// Этап 1: планировщик, который ведёт настоящие потоки строго по одному
// (передача хода через семафоры). Этап 2: обнаружение deadlock в главном цикле
// и корректное завершение застрявших потоков. Внутреннее устройство (поля,
// семафоры, вспомогательные функции для shared и sched_mutex) придумываете
// сами.
#include <functional>
#include <memory>
#include <optional>
#include <semaphore>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "strategy.hpp"

namespace sched {

enum class ThreadStatus { WORK, WAIT_MOVE, WAIT_LOCK, COND, FINISHED };

struct Thread {
  std::function<void()> body;
  ThreadStatus status = ThreadStatus::WORK;
  size_t id = 0;
  bool touched_shared = true;
  std::function<bool()> cond;
  std::string lock_name;
  std::unique_ptr<std::thread> thread = nullptr;
  std::unique_ptr<std::binary_semaphore> run_lock{new std::binary_semaphore{0}};
};

struct MutexState {
  std::string name;
  std::optional<size_t> held_by;
};

class Scheduler {
public:
  Scheduler();
  ~Scheduler();
  // Зарегистрировать поток. Потоки получают буквы A, B, C… в порядке вызова
  // spawn.
  void spawn(std::function<void()> body);
  // Запустить потоки и вести их по одному: на каждой паузе спросить
  // strategy.pick(enabled, last).
  void run(Strategy &strategy);
  // Трасса прогона: буквы потоков, выбранных во всех решениях подряд, например
  // "AAAABB".
  std::string trace_string() const;

  // Если true, каждая операция с общими данными добавляет строку в log.
  // Выставляет runner.
  bool logging = false;
  // Лог прогона: строки "<поток>  <операция>", например "A  lock mu", "A
  // balance -> 100".
  std::vector<std::string> log;
  // Пустая строка, если deadlock не было; иначе "held={a:A, b:B}" (этап 2).
  std::string deadlock;

  void pause_if_needed();
  void mark_touched(const std::string &log_msg);
  void wait_cond(std::function<bool()> cond);
  bool should_pause() const;
  void register_mut(std::string name);
  MutexState& get_mut_state(const std::string &name);
  void wait_lock(std::string lock);
  void wake_lock_waiters(const std::string &lock);
  bool is_aborted() const { return aborted; }
  static Scheduler *current();
  static int self_thread();

private:
  void yield_to_sched(ThreadStatus new_status);

  std::vector<Thread> threads;
  std::vector<MutexState> mutexes;
  std::unordered_map<std::string, size_t> name_to_mut;
  std::string trace;
  std::counting_semaphore<> sched_sem{0};
  bool aborted = false;
};

// window() из тестовых программ: пауза перед следующей операцией с общими
// данными обязательна.
void point();
// Ждать, пока cond не станет true. До этого поток не попадает в enabled.
void await(std::function<bool()> cond);

} // namespace sched
