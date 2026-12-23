// Playtime Guard for PS4 - Thread and lock helpers over pthreads.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <pthread.h>

#include <cstddef>
#include <functional>

namespace pguard
{

double now_seconds();

class Mutex
{
  public:
    Mutex() { pthread_mutex_init(&mutex_, nullptr); }
    ~Mutex() { pthread_mutex_destroy(&mutex_); }
    Mutex(const Mutex &) = delete;
    Mutex &operator=(const Mutex &) = delete;
    void lock() { pthread_mutex_lock(&mutex_); }
    void unlock() { pthread_mutex_unlock(&mutex_); }
    pthread_mutex_t *native() { return &mutex_; }

  private:
    pthread_mutex_t mutex_;
};

class Lock
{
  public:
    explicit Lock(Mutex &mutex) : mutex_(mutex) { mutex_.lock(); }
    ~Lock() { mutex_.unlock(); }
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;

  private:
    Mutex &mutex_;
};

class Signal
{
  public:
    Signal() { pthread_cond_init(&cond_, nullptr); }
    ~Signal() { pthread_cond_destroy(&cond_); }
    Signal(const Signal &) = delete;
    Signal &operator=(const Signal &) = delete;
    void wait(Mutex &mutex, double seconds);
    void notify() { pthread_cond_broadcast(&cond_); }

  private:
    pthread_cond_t cond_;
};

class Thread
{
  public:
    Thread() = default;
    ~Thread() { join(); }
    Thread(const Thread &) = delete;
    Thread &operator=(const Thread &) = delete;

    bool start(std::function<void()> body, std::size_t stack_bytes = 512 * 1024);
    void join();

  private:
    static void *entry(void *self);
    pthread_t thread_{};
    bool started_ = false;
    std::function<void()> body_;
};

} // namespace pguard
