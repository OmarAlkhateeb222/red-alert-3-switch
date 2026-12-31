// ra3 - ReXGlue Recompiled Project

#include "ra3_image.h"
#include "gpu/parallel_scan.h"
#include <atomic>
#include <cstdio>

// The descriptor is defined by the generated translation unit. Keep it a
// required link dependency even when cross-compiling the launcher on its own.
extern const rex::PPCImageInfo PPCImageConfig;

rex::PPCImageInfo Ra3Image() { return PPCImageConfig; }

// Only reached for checked, non-overlapping virtual heap ranges. Smaller
// copies stay entirely in the translated caller, without a worker lookup.
extern "C" void Ra3CopyBlocks(void* dst,const void* src,size_t bytes) {
  static ra3::CopyWorker worker;
  static std::atomic_uint assisted{};
  if (worker.copy(static_cast<std::byte*>(dst),static_cast<const std::byte*>(src),bytes)) {
    const unsigned count=assisted.fetch_add(1,std::memory_order_relaxed)+1;
    if ((count & (count-1))==0)
      std::fprintf(stderr,"[RA3 CPU] parallel copies=%u lastKiB=%u\n",count,unsigned(bytes/1024));
  }
}
