#ifndef PS4_RUNTIME_H
#define PS4_RUNTIME_H

// Support code for the PS4 homebrew port (OpenOrbis toolchain). Everything
// PS4 specific lives in this directory; the shared sources only call the few
// functions declared here under PS4_BUILD.

#ifdef __cplusplus
extern "C" {
#endif

// Appends one line to /data/choochootracker/log.txt (truncated at the first
// call of each run). Only used for errors: the console shows nothing but an
// opaque CE code when the program fails.
void ps4Log(const char* format, ...);

// Percent (50-100) of the screen used by the tracker grid, to stay inside the
// TV safe area. Read from /data/choochootracker/safe_area.txt, created with
// the default when missing.
int ps4SafeAreaPercent(void);

// Leaves the application through the system (back to the home screen). A raw
// _exit() makes the console report a crash. Does not return.
void ps4Exit(void);

#ifdef __cplusplus
}
#endif

#endif
