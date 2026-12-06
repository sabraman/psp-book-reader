#pragma once

#if defined(__PSP__) || defined(PSPEPUB_USE_SDL_THREADS) || defined(_SDL_H) || defined(SDL_h_)
#define PSPEPUB_USE_SDL_THREADING 1
#include <SDL2/SDL.h>
#include <SDL2/SDL_mutex.h>
#include <SDL2/SDL_thread.h>
#else
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

#include <atomic>
#include <cstdint>

namespace pspepub {

#if defined(PSPEPUB_USE_SDL_THREADING)

class RecursiveMutex {
public:
  RecursiveMutex() : mutex_(SDL_CreateMutex()) {}
  ~RecursiveMutex() {
    if (mutex_) {
      SDL_DestroyMutex(mutex_);
      mutex_ = nullptr;
    }
  }

  RecursiveMutex(const RecursiveMutex &) = delete;
  RecursiveMutex &operator=(const RecursiveMutex &) = delete;

  void Lock() {
    if (mutex_)
      SDL_LockMutex(mutex_);
  }

  void Unlock() {
    if (mutex_)
      SDL_UnlockMutex(mutex_);
  }

  SDL_mutex *Native() { return mutex_; }

private:
  SDL_mutex *mutex_;
};

class LockGuard {
public:
  explicit LockGuard(RecursiveMutex &m) : mutex_(m) { mutex_.Lock(); }
  ~LockGuard() { mutex_.Unlock(); }

  LockGuard(const LockGuard &) = delete;
  LockGuard &operator=(const LockGuard &) = delete;

private:
  RecursiveMutex &mutex_;
};

class CondVar {
public:
  CondVar() : cond_(SDL_CreateCond()) {}
  ~CondVar() {
    if (cond_) {
      SDL_DestroyCond(cond_);
      cond_ = nullptr;
    }
  }

  CondVar(const CondVar &) = delete;
  CondVar &operator=(const CondVar &) = delete;

  void Signal() {
    if (cond_)
      SDL_CondSignal(cond_);
  }

  void Broadcast() {
    if (cond_)
      SDL_CondBroadcast(cond_);
  }

  void Wait(RecursiveMutex &mutex) {
    if (cond_ && mutex.Native())
      SDL_CondWait(cond_, mutex.Native());
  }

  bool WaitTimeout(RecursiveMutex &mutex, uint32_t ms) {
    if (cond_ && mutex.Native()) {
      return SDL_CondWaitTimeout(cond_, mutex.Native(), ms) == 0;
    }
    return false;
  }

private:
  SDL_cond *cond_;
};

class Thread {
public:
  typedef int (*ThreadFunc)(void *data);

  Thread() : thread_(nullptr) {}
  ~Thread() { Wait(); }

  Thread(const Thread &) = delete;
  Thread &operator=(const Thread &) = delete;

  bool Start(ThreadFunc func, const char *name, void *data,
             bool lowPriority = true) {
    Wait();
    thread_ = SDL_CreateThread(func, name, data);
    if (thread_ && lowPriority) {
      SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
    }
    return thread_ != nullptr;
  }

  void Wait() {
    if (thread_) {
      SDL_WaitThread(thread_, nullptr);
      thread_ = nullptr;
    }
  }

  bool IsRunning() const { return thread_ != nullptr; }

private:
  SDL_Thread *thread_;
};

#else // C++11 fallback for testing environments without SDL

class RecursiveMutex {
public:
  RecursiveMutex() = default;
  ~RecursiveMutex() = default;

  RecursiveMutex(const RecursiveMutex &) = delete;
  RecursiveMutex &operator=(const RecursiveMutex &) = delete;

  void Lock() { mutex_.lock(); }
  void Unlock() { mutex_.unlock(); }
  std::recursive_mutex &Native() { return mutex_; }

private:
  std::recursive_mutex mutex_;
};

class LockGuard {
public:
  explicit LockGuard(RecursiveMutex &m) : lock_(m.Native()) {}
  ~LockGuard() = default;

  LockGuard(const LockGuard &) = delete;
  LockGuard &operator=(const LockGuard &) = delete;

private:
  std::unique_lock<std::recursive_mutex> lock_;
};

class CondVar {
public:
  CondVar() = default;
  ~CondVar() = default;

  CondVar(const CondVar &) = delete;
  CondVar &operator=(const CondVar &) = delete;

  void Signal() { cond_.notify_one(); }
  void Broadcast() { cond_.notify_all(); }

  void Wait(RecursiveMutex &mutex) {
    // std::condition_variable_any works with recursive_mutex
    std::unique_lock<std::recursive_mutex> lk(mutex.Native(), std::adopt_lock);
    cond_.wait(lk);
    lk.release();
  }

  bool WaitTimeout(RecursiveMutex &mutex, uint32_t ms) {
    std::unique_lock<std::recursive_mutex> lk(mutex.Native(), std::adopt_lock);
    auto status = cond_.wait_for(lk, std::chrono::milliseconds(ms));
    lk.release();
    return status == std::cv_status::no_timeout;
  }

private:
  std::condition_variable_any cond_;
};

class Thread {
public:
  typedef int (*ThreadFunc)(void *data);

  Thread() = default;
  ~Thread() { Wait(); }

  Thread(const Thread &) = delete;
  Thread &operator=(const Thread &) = delete;

  bool Start(ThreadFunc func, const char * /*name*/, void *data,
             bool /*lowPriority*/ = true) {
    Wait();
    thread_ = std::thread([func, data]() { func(data); });
    return true;
  }

  void Wait() {
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  bool IsRunning() const { return thread_.joinable(); }

private:
  std::thread thread_;
};

#endif

inline void ThreadYieldMs(uint32_t ms) {
#if defined(PSPEPUB_USE_SDL_THREADING)
  SDL_Delay(ms);
#else
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#endif
}

} // namespace pspepub
