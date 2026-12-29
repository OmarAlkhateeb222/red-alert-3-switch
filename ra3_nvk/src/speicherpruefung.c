// Über das Album gestartet (Applet-Modus) bekommt ein Homebrew nur rund 400 MB. Das Spiel braucht den
// ganzen Speicher und würde beim Start abstürzen; stattdessen sagt es, wie es gestartet werden muss.
#include <stdbool.h>
#include <switch.h>

bool Ra3SpeicherPruefen(void) {
    const AppletType typ = appletGetAppletType();
    if (typ == AppletType_Application || typ == AppletType_SystemApplication) {
        return true;
    }
    ErrorApplicationConfig meldung;
    if (R_SUCCEEDED(errorApplicationCreate(
            &meldung, "Red Alert 3 needs more memory than Album mode provides.",
            "Hold R while opening an installed game. Keep holding R until the Homebrew Menu appears, "
            "then start Red Alert 3."))) {
        errorApplicationShow(&meldung);
    }
    // The SDK's exit() hook reports an unexpected crash. Return to its UI loop
    // instead so it can shut down through the normal libnx application path.
    return false;
}
