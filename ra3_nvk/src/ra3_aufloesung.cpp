// Interne Auflösung des Spiels: Es setzt sie beim Start mit festen Werten (1280 x 720). Alles Weitere
// (Bildspeicher, Viewports, Menüs) rechnet es daraus aus, deshalb genügt es, diese beiden Werte zu ersetzen.
#include <chrono>
#include <cstdint>
#include <thread>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include "ra3_resolution.h"

REX_EXTERN(__imp__sub_822937F8);
REX_EXTERN(__imp__sub_822938B0);
REX_EXTERN(__imp__sub_827FB2A8);
REX_EXTERN(__imp__sub_829A9928);

REXCVAR_DECLARE(int32_t, ra3_breite);
REXCVAR_DECLARE(int32_t, ra3_hoehe);

REX_HOOK_RAW(sub_822937F8) {
  ra3::SetDimension(ctx, 1280, REXCVAR_GET(ra3_breite));
  __imp__sub_822937F8(ctx, base);
}

REX_HOOK_RAW(sub_822938B0) {
  ra3::SetDimension(ctx, 720, REXCVAR_GET(ra3_hoehe));
  __imp__sub_822938B0(ctx, base);
}

REX_HOOK_RAW(sub_827FB2A8) {
  REXLOG_INFO("[aufloesung] intern {} x {}", ctx.r3.u32, ctx.r4.u32);
  __imp__sub_827FB2A8(ctx, base);
}

// Direct3D wartet hier in einer Schleife auf den Grafikteil und belegt dabei dauerhaft einen der drei
// Prozessorkerne. Mit einer kurzen Pause pro Durchlauf bleibt der Kern für die anderen Threads frei.
REX_HOOK_RAW(sub_829A9928) {
  std::this_thread::sleep_for(std::chrono::microseconds(50));
  __imp__sub_829A9928(ctx, base);
}
