#include "parallel_scan.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <latch>
#include <random>
#include <thread>
#include <vector>

using ra3::gpu::ui::ParallelScan;
static bool equalSpan(const std::byte* a,const std::byte* b,size_t n) {
  return !n || !std::memcmp(a,b,n);
}

// Neither half can finish until BOTH threads enter the comparison. The
// process timeout catches an accidentally serial implementation or deadlock.
static std::latch pairReady(2);
static bool rendezvous(const std::byte* a,const std::byte* b,size_t n) {
  if (n>65536) pairReady.arrive_and_wait();
  return equalSpan(a,b,n);
}

int main() {
  using Reader=ParallelScan<equalSpan>;
  constexpr size_t minimum=Reader::minimum;
  {
    // Independent producers may contend for the helper. Each destination
    // must be complete on return, including unaligned tails and guard bytes.
    ra3::CopyWorker copier;
    std::latch ready(3);
    auto exercise=[&](unsigned seed) {
      std::mt19937 rng(seed);
      std::vector<std::byte> src(3*minimum+128),dst(src.size());
      for (auto& b:src) b=std::byte(rng());
      ready.arrive_and_wait();
      for (unsigned i=0;i<150;++i) {
        const auto n=i<3 ? minimum+i-1 : minimum+rng()%(2*minimum);
        auto* from=src.data()+i%23;
        auto* to=dst.data()+1+i%61;
        to[-1]=to[n]=std::byte{91};
        from[n-1]^=std::byte{1};
        const bool assisted=copier.copy(to,from,n);
        assert(n>=minimum || !assisted);
        assert(equalSpan(to,from,n));
        assert(to[-1]==std::byte{91} && to[n]==std::byte{91});
      }
    };
    std::thread first(exercise,1),second(exercise,2);
    exercise(3);
    first.join();
    second.join();
    std::puts("PASS: 450 concurrent copy jobs, thresholds, tails and guard bytes.");
  }
  std::vector<std::byte> x(4*minimum+128),y(x.size());
  auto* a=x.data()+1;
  auto* b=y.data()+7;
  std::mt19937 rng(2617);
  for (size_t i=0;i<4*minimum;++i) a[i]=b[i]=std::byte(rng());
  {
    ParallelScan<rendezvous> reader;
    assert(reader.start());
    b[2048]^=std::byte{1};
    assert(!reader.matches(a,b,minimum));
    b[2048]^=std::byte{1};
    assert(reader.stats.assisted==1);
  }
  Reader reader;
  assert(reader.matches(a,b,minimum));
  assert(reader.start() && reader.start());
  for (size_t n:{size_t(0),size_t(1),minimum-1}) assert(reader.matches(a,b,n));
  b[1023]^=std::byte{1};
  assert(!reader.matches(a,b,minimum));
  b[1023]^=std::byte{1};
  assert(!reader.stats.assisted && !reader.stats.reclaimed);
  for (size_t n:{minimum,minimum+1,minimum+127,3*minimum,4*minimum}) {
    const size_t split=1024+((n-1024)/2&~size_t(63));
    for (size_t i:{size_t(0),size_t(1024),split-1,split,split+1,n-1}) {
      b[i]^=std::byte{128};
      assert(!reader.matches(a,b,n));
      b[i]^=std::byte{128};
      assert(reader.matches(a,b,n));
    }
  }
  // Reuse both buffers immediately after return, alternating changed and
  // unchanged data, misaligned starts, queue reclaims and restarts.
  for (unsigned t=0;t<2500;++t) {
    const auto n=minimum+rng()%(3*minimum-64);
    auto p=a+t%61,q=b+t%61;
    const auto pos=rng()%n;
    q[pos]^=std::byte(t%2);
    assert(reader.matches(p,q,n)==equalSpan(p,q,n));
    q[pos]=p[pos];
    if (t%250==249) {
      assert(reader.stats.splitBytes && reader.stats.serialBytes);
      reader.stop();
      reader.stop();
      assert(reader.matches(p,q,n));
      assert(reader.start());
    }
  }
  std::puts("PASS: concurrent texture reads, split boundaries, changes, reuse and restart.");
}
