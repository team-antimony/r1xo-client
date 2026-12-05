/* gamepad.c / gamepad_hid.c: the controller state both read into, in XInput's layout */
#ifndef R1_GAMEPAD_H
#define R1_GAMEPAD_H

#include "std_include.h"

typedef struct {
    DWORD packet;
    WORD buttons; /* XInput bits: 0x1 up, 0x2 down, 0x4 left, 0x8 right, 0x10 start, 0x20 back, 0x40 L3, 0x80 R3,
                     0x100 LB, 0x200 RB, 0x1000 A, 0x2000 B, 0x4000 X, 0x8000 Y */
    BYTE lt, rt;
    SHORT lx, ly, rx, ry; /* +y = up */
} gp_xstate;

/* gamepad_hid.c: DualSense / DualSense Edge / DualShock 4 over USB or Bluetooth, read on its own thread */
void gamepad_hid_start(void);
int gamepad_hid_get(gp_xstate *st, const char **name); /* 1 = a PlayStation pad is connected, *st its last state */
void gamepad_hid_rumble(int heavy, int light); /* 0..255 each; sent from its own thread when it changes */

#endif
