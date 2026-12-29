#include "ra3_app.h"

// Register the settings with the launcher. The menu reads them before the
// resolution and save hooks in the generated game can run.
REXCVAR_DEFINE_INT32(ra3_breite, 1280, "RA3", "Interne Breite des Spiels (Vielfaches von 8)")
    .range(640, 1280);
REXCVAR_DEFINE_INT32(ra3_hoehe, 720, "RA3", "Interne Hoehe des Spiels (Vielfaches von 8)")
    .range(360, 720);
REXCVAR_DEFINE_BOOL(ra3_fps_anzeige, true, "RA3", "Bildrate oben links anzeigen");
REXCVAR_DEFINE_BOOL(ra3_spielstandname, true, "RA3", "Beim Speichern von Hand nach dem Namen des Spielstands fragen");

REX_DEFINE_APP(ra3, Ra3App::Create)
