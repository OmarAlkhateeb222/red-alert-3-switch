#pragma once
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#ifdef __SWITCH__
#include <switch.h>
extern "C" void RexSwitchPerfSetThreadName(uint32_t handle,const char* name);
#else
#include <thread>
#endif

namespace ra3::gpu::ui {

// One producer (the command processor) and one sleeping reader. Only borrow
// the two spans for the duration of matches(). No cache or GPU state is shared.
template<auto Equal>
class ParallelScan {
  struct Job {
    const std::byte *a,*b;
    size_t bytes;
  };
  enum class State { Idle, Pending, Reading, Done, Quit };
  std::mutex mutex;
  std::condition_variable wake,finished;
  State state=State::Idle;
  Job job{};
  bool result=false,online=false;
#ifdef __SWITCH__
  Thread worker{};
#else
  std::thread worker;
#endif

  void run() {
    std::unique_lock lock(mutex);
    for (;;) {
      wake.wait(lock,[&]{ return state==State::Pending || state==State::Quit; });
      if (state==State::Quit) return;
      const auto work=job;
      state=State::Reading;
      lock.unlock();
      const bool same=Equal(work.a,work.b,work.bytes);
      lock.lock();
      result=same;
      state=State::Done;
      finished.notify_one();
    }
  }

  bool split(const std::byte* a,const std::byte* b,size_t bytes) {
    const size_t half=(bytes/2)&~size_t(63);
    {
      std::lock_guard lock(mutex);
      job={a+half,b+half,bytes-half};
      state=State::Pending;
    }
    wake.notify_one();
    const bool first=Equal(a,b,half);
    std::unique_lock lock(mutex);
    // If the worker hasn't started, reclaim the tail instead of waiting
    // for a time slice. Once claimed, always join even on an early mismatch.
    if (state==State::Pending) {
      state=State::Idle;
      job={};
      lock.unlock();
      ++stats.reclaimed;
      return first && Equal(a+half,b+half,bytes-half);
    }
    finished.wait(lock,[&]{ return state==State::Done; });
    state=State::Idle;
    job={};
    ++stats.assisted;
    return first && result;
  }

public:
  static constexpr size_t minimum=256*1024;
  struct Stats {
    uint64_t assisted=0,reclaimed=0;
    uint64_t serialBytes=0,serialUs=0,splitBytes=0,splitUs=0;
  } stats;
  bool start() {
    if (online) return true;
    stats={};
    state=State::Idle;
#ifdef __SWITCH__
    u64 mask=0;
    if (R_FAILED(svcGetInfo(&mask,InfoType_CoreMask,CUR_PROCESS_HANDLE,0)) || !(mask&(mask-1))) return false;
    auto entry=[](void* arg){ static_cast<ParallelScan*>(arg)->run(); };
    if (R_FAILED(threadCreate(&worker,entry,this,nullptr,0x10000,0x3B,-2))) return false;
    RexSwitchPerfSetThreadName(worker.handle,"Texture scan");
    if (R_FAILED(svcSetThreadCoreMask(worker.handle,-1,mask)) || R_FAILED(threadStart(&worker))) {
      threadClose(&worker);
      return false;
    }
#else
    try { worker=std::thread(&ParallelScan::run,this); }
    catch (const std::system_error&) { return false; }
#endif
    return online=true;
  }
  void stop() {
    if (!online) return;
    {
      std::lock_guard lock(mutex);
      state=State::Quit;
    }
    wake.notify_one();
#ifdef __SWITCH__
    threadWaitForExit(&worker);
    threadClose(&worker);
#else
    worker.join();
#endif
    online=false;
  }
  ~ParallelScan() { stop(); }

  bool matches(const std::byte* a,const std::byte* b,size_t bytes) {
    if (bytes<minimum || !online) return Equal(a,b,bytes);
    constexpr size_t prefix=1024;
    if (!Equal(a,b,prefix)) return false;
    a+=prefix; b+=prefix; bytes-=prefix;
    // Sample one in 17 eligible scans on the calling thread as a baseline.
    // Count only complete matches for bandwidth. Never scan a range twice.
    const bool serial=++sequence%17==0;
    using Clock=std::chrono::steady_clock;
    const auto begin=Clock::now();
    const bool same=serial ? Equal(a,b,bytes) : split(a,b,bytes);
    if (same) {
      const auto us=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-begin).count();
      (serial ? stats.serialUs : stats.splitUs)+=us;
      (serial ? stats.serialBytes : stats.splitBytes)+=bytes;
    }
    return same;
  }
private:
  unsigned sequence=0;
};
}
