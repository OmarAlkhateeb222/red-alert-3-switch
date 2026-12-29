// Host-only libnx calls for the launch guard. Deliberate exit() must fail this test.
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <switch.h>

extern bool Ra3SpeicherPruefen(void);
static AppletType mode;
static unsigned creates, shows;
static bool fail_create;

AppletType appletGetAppletType(void) { return mode; }

int errorApplicationCreate(ErrorApplicationConfig* config, const char* text, const char* detail) {
    assert(strstr(text, "Album") && strstr(detail, "Hold R"));
    ++creates;
    *config = 42;
    return fail_create ? 1 : 0;
}

void errorApplicationShow(ErrorApplicationConfig* config) {
    assert(*config == 42);
    ++shows;
}

int main(void) {
    mode = AppletType_Application;
    assert(Ra3SpeicherPruefen());
    mode = AppletType_SystemApplication;
    assert(Ra3SpeicherPruefen());
    assert(!creates && !shows);
    mode = AppletType_LibraryApplet;
    assert(!Ra3SpeicherPruefen());
    assert(creates == 1 && shows == 1);
    fail_create = true;
    assert(!Ra3SpeicherPruefen());
    assert(creates == 2 && shows == 1);
    puts("returned to caller");
    return 0;
}
