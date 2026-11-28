#pragma once
// Этап 1: общая переменная. Перед каждым чтением/записью — точка переключения (пауза планировщика),
// после — строка в лог: чтение "<имя> -> <значение>", запись "<имя> = <значение>".
// get_acquire/set_release для планировщика ведут себя так же, как get/set.
#include <format>
#include <string>

#include "scheduler.hpp"

namespace sched {

template <class T>
class shared {
public:
    shared(std::string name, T value) : name_(std::move(name)), v_(value) {}
    shared(const shared&) = delete;
    shared& operator=(const shared&) = delete;

    // Чтение с паузой перед ним.
    T get() {
        Scheduler* s = Scheduler::current();
        s->pause_if_needed();
        T val = v_;
        s->mark_touched(std::format("{} -> {}", name_, val));
        return val;
    }
    // Запись с паузой перед ней.
    void set(T v) {
        Scheduler* s = Scheduler::current();
        s->pause_if_needed();
        v_ = v;
        s->mark_touched(std::format("{} = {}", name_, v_));
    }
    // То же, что get(): планировщик не моделирует порядки памяти.
    T get_acquire() { return get(); }
    // То же, что set(x).
    void set_release(T x) { set(x); }
    // Чтение без паузы и без лога: для проверок после прогона и условий await.
    T peek() const { return v_; }

    operator T() { return get(); }
    shared& operator=(T x) { set(x); return *this; }
    // Чтение + запись: две точки переключения.
    shared& operator+=(T x) { T t = get(); set(t + x); return *this; }
    shared& operator-=(T x) { T t = get(); set(t - x); return *this; }

private:
    std::string name_;
    T v_;
};

}  // namespace sched
