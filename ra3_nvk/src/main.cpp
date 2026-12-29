// ra3 - ReXGlue Recompiled Project

#include "ra3_image.h"

// The descriptor is defined by the generated translation unit. Keep it a
// required link dependency even when cross-compiling the launcher on its own.
extern const rex::PPCImageInfo PPCImageConfig;

rex::PPCImageInfo Ra3Image() { return PPCImageConfig; }
