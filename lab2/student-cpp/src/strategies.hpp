#pragma once
// Стратегии выбора следующего потока.
// FirstAlive — этап 1, Replay — этап 2, RandomPick — этап 3, Dfs — этап 4
// (ограничение bound — этап 5). enabled — номера потоков, которые могут сделать
// шаг, по возрастанию; last — прошлый выбранный (-1 в начале).
#include <algorithm>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "strategy.hpp"

namespace sched {

// Всегда первый поток из enabled.
struct FirstAlive : Strategy {
  int pick(const std::vector<int> &enabled, int) override { return enabled[0]; }
};

// Проигрывает трассу: на i-м решении выбирает поток trace[i] ('A' -> 0, 'B' ->
// 1).
struct Replay : Strategy {
  explicit Replay(std::string trace) : trace_(std::move(trace)) {}
  // Сбросить позицию в трассе перед прогоном.
  void begin_run() override { pos_ = 0; }
  int pick(const std::vector<int> &enabled, int) override {
    int target = trace_[pos_++] - 'A';
    return target;
  }

private:
  std::string trace_;
  size_t pos_ = 0;
};

// Случайный поток: enabled[rnd() % enabled.size()], rnd — std::mt19937(seed).
struct RandomPick : Strategy {
  explicit RandomPick(uint32_t seed) : gen_{seed} {}
  int pick(const std::vector<int> &enabled, int last) override {
    return enabled[gen_() % enabled.size()];
  }

private:
  std::mt19937 gen_;
};

// Stateless DFS по дереву выборов: каждый прогон с нуля, повторяет префикс
// прошлого и берёт следующий вариант. bound — максимум вытеснений (этап 5); для
// dfs runner передаёт INT_MAX.
struct Dfs : Strategy {
  explicit Dfs(int bound) : bound_{bound} {}
  // Подготовиться к новому прогону (позиция в пути, счётчик вытеснений).
  void begin_run() override {}
  int pick(const std::vector<int> &, int) override {
    throw std::logic_error("TODO этап 4: Dfs::pick");
  }
  // Выбрать следующий путь; false — дерево обойдено.
  bool end_run() override {
    throw std::logic_error("TODO этап 4: Dfs::end_run");
  }

private:
  int bound_;
  

};

} // namespace sched
