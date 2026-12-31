#pragma once
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#ifdef __SWITCH__
#include <switch.h>
extern "C" void RexSwitchPerfSetThreadName(uint32_t handle,const char* name);
#else
#include <thread>
#endif

namespace ra3 {

// One producer and one sleeping worker. Borrow the spans only until split()
// returns. The operation must be independent on the two disjoint halves.
template<auto Apply,class Output>
class BlockWorker {
  struct Job {
    Output* a;
    const std::byte* b;
    size_t bytes;
  };
  enum class State { Idle, Pending, Running, Done, Quit };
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
      state=State::Running;
      lock.unlock();
      const bool ok=Apply(work.a,work.b,work.bytes);
      lock.lock();
      result=ok;
      state=State::Done;
      finished.notify_one();
    }
  }

protected:
  bool split(Output* a,const std::byte* b,size_t bytes) {
    const size_t half=(bytes/2)&~size_t(63);
    {
      std::lock_guard lock(mutex);
      job={a+half,b+half,bytes-half};
      state=State::Pending;
    }
    wake.notify_one();
    const bool first=Apply(a,b,half);
    std::unique_lock lock(mutex);
    // If the worker hasn't started, reclaim the tail instead of waiting
    // for a time slice. Once claimed, always join even on an early mismatch.
    if (state==State::Pending) {
      state=State::Idle;
      job={};
      lock.unlock();
      ++stats.reclaimed;
      return first && Apply(a+half,b+half,bytes-half);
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
  bool active() const { return online; }
  bool start([[maybe_unused]] const char* name="Texture scan") {
    if (online) return true;
    stats={};
    state=State::Idle;
#ifdef __SWITCH__
    u64 mask=0;
    if (R_FAILED(svcGetInfo(&mask,InfoType_CoreMask,CUR_PROCESS_HANDLE,0)) || !(mask&(mask-1))) return false;
    auto entry=[](void* arg){ static_cast<BlockWorker*>(arg)->run(); };
    if (R_FAILED(threadCreate(&worker,entry,this,nullptr,0x10000,0x3B,-2))) return false;
    RexSwitchPerfSetThreadName(worker.handle,name);
    if (R_FAILED(svcSetThreadCoreMask(worker.handle,-1,mask)) || R_FAILED(threadStart(&worker))) {
      threadClose(&worker);
      return false;
    }
#else
    try { worker=std::thread(&BlockWorker::run,this); }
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
  ~BlockWorker() { stop(); }
};

// The fast path in the translator checks guest ranges and overlap. Several
// game threads can reach it. Never queue a producer behind another copy.
inline bool copyPart(std::byte* dst,const std::byte* src,size_t n) {
  std::memcpy(dst,src,n);
  return true;
}

class CopyWorker : private BlockWorker<copyPart,std::byte> {
  std::mutex producer;
  bool attempted=false;
public:
  using BlockWorker::minimum;
  bool copy(std::byte* dst,const std::byte* src,size_t n) {
    auto serial=[&]{ copyPart(dst,src,n); return false; };
    if (n<minimum) return serial();
    std::unique_lock lock(producer,std::try_to_lock);
    if (!lock) return serial();
    if (!attempted) {
      attempted=true;
      start("CPU copy");
    }
    if (!active()) return serial();
    const auto previous=stats.assisted;
    split(dst,src,n);
    return previous!=stats.assisted;
  }
};

namespace gpu::ui {
template<auto Equal>
class ParallelScan : public BlockWorker<Equal,const std::byte> {
  using Worker=BlockWorker<Equal,const std::byte>;
  unsigned sequence=0;
public:
  using Worker::minimum;
  using Worker::stats;
  bool matches(const std::byte* a,const std::byte* b,size_t bytes) {
    if (bytes<minimum || !this->active()) return Equal(a,b,bytes);
    constexpr size_t prefix=1024;
    if (!Equal(a,b,prefix)) return false;
    a+=prefix; b+=prefix; bytes-=prefix;
    // Sample one in 17 eligible scans on the calling thread as a baseline.
    // Count only complete matches for bandwidth. Never scan a range twice.
    const bool serial=++sequence%17==0;
    using Clock=std::chrono::steady_clock;
    const auto begin=Clock::now();
    const bool same=serial ? Equal(a,b,bytes) : this->split(a,b,bytes);
    if (same) {
      const auto us=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-begin).count();
      (serial ? stats.serialUs : stats.splitUs)+=us;
      (serial ? stats.serialBytes : stats.splitBytes)+=bytes;
    }
    return same;
  }
};
}
}
