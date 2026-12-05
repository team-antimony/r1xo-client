/* ---- game controller (XInput) on 3.19.26.22 ----
 * Neither CoDOL client reads a controller. This follows IW4x's design (iw4x-client, GPL-3.0,
 * src/Components/Modules/Gamepad.cpp; reimplemented in C for r1-mod, see NOTICE.md): the pad is polled once per frame,
 * buttons become the game's own key actions, the right stick turns the view in degrees per second like the
 * console's turn rates, and the left stick moves. Notes: build/gamepad_iw4x_notes.md (not in git).
 *
 * Engine pieces (3.19.26.22):
 * - CL_CreateCmd 0x5B2920 calls CL_AdjustAngles 0x5B1040 (eax = local client) at 0x5B295B: after it, the right stick
 *   turns cl.viewangles (client state = pointer 0x76638F4 xor 0x6891D1C7; pitch +0x3CC4, yaw +0x3CC8, cgame turn
 *   caps +0x3C6C / +0x3C70 when > 0, frozen while flags +0x18 & 0x80000800, frame msec 0xC7AF6A0).
 * - CL_KeyMove 0x5B1280 (cdecl lc, cmd) at 0x5B29D1: after it, the left stick adds to cmd forwardmove (+26) and
 *   rightmove (+27). The wire carries only a 4-bit direction mask (any value past +-10 is full speed, see
 *   MSG_WriteDeltaUsercmdKey 0x66F410), so the stick is turned into one of 8 directions at full speed here too, and
 *   the client's prediction matches what the server gets.
 * - In a match a button runs its action through the key handler 0x5B3720 (cdecl action, key; ecx = local client),
 *   as CL_KeyEvent 0x5B60A0 does for a bound key: an odd action below 87 is a "+" action and its release is
 *   action + 1. Actions are 1-based into the name list 0xE582AC (105). Keys passed are IW4's pad key codes.
 * - In menus (any key catcher, or not in a match) buttons are keyboard keys through CL_KeyEvent (cdecl lc, key, down,
 *   time): A = Enter, B / Start = Escape, D-pad and left stick = arrow keys (repeating), LB / RB = Page Up / Down,
 *   X = left click; the right stick moves the mouse cursor.
 *
 * DualSense / DualShock 4 without DS4Windows: gamepad_hid.c reads them over HID into the same XInput-shaped state.
 *
 * Button prompts: hint text gets its key names from CL_GetKeyBinding 0x5B68B0 (usercall: eax = char[2][128] out,
 * ecx = local client, stack = the command; returns how many keys are bound; caller cleans up), called at six sites.
 * While the pad is the input used last (a button, trigger or stick past the deadzone, until a key or mouse button
 * goes down), a command a pad button is bound to comes back as that button's name instead: A / B / X / Y ... for an
 * Xbox pad, Cross / Circle / Square / Triangle ... for a PlayStation one ([gamepad] prompts: 0 off, 1 by the pad,
 * 2 Xbox, 3 PlayStation). The overlay's DevGui has a Controller tab: a drawn pad with the live state, every setting
 * and every binding (cx_gpadset / cx_gpadbind underneath).
 *
 * r1xo.ini: [r1xo] gamepad=0|1 (default 1); [gamepad] settings and button actions (cx_gpadset, cx_gpadbind). */
#include "std_include.h"
#include "game/game.h"
#include "utils/hook.h"
#include "component/components.h"
#include "component/gamepad.h"
#include "component/overlay.h"
#include <math.h>

#define GP_SITE_ADJUST   0x5B295Bu
#define GP_ADJUST        0x5B1040u
#define GP_SITE_KEYMOVE  0x5B29D1u
#define GP_KEYMOVE       0x5B1280u
#define GP_KEYEVENT      0x5B60A0u
#define GP_KEYHANDLER    0x5B3720u
#define GP_ACTIONS       0xE582ACu
#define GP_ACTION_COUNT  105
#define GP_CL_PTR        0x76638F4u
#define GP_CL_XOR        0x6891D1C7u
#define GP_FRAMETIME     0xC7AF6A0u
#define GP_BINDING       0x5B68B0u /* CL_GetKeyBinding, see "Button prompts" above */
#define GP_FREEZE_DVAR_A 0x33EA5A0u /* CL_KeyMove clears the buttons and skips movement while A is set and B is not */
#define GP_FREEZE_DVAR_B 0x1C24DCCu

#define CL_FLAGS     0x18
#define CL_PITCH_CAP 0x3C6C
#define CL_YAW_CAP   0x3C70
#define CL_PITCH     0x3CC4
#define CL_YAW       0x3CC8
#define CMD_FORWARD  26
#define CMD_RIGHT    27

/* keys */
#define K_ENTER 13
#define K_ESCAPE 27
#define K_UPARROW 154
#define K_DOWNARROW 155
#define K_LEFTARROW 156
#define K_RIGHTARROW 157
#define K_PGDN 163
#define K_PGUP 164
#define K_MOUSE1 200

#define ACTION_MENU (-1) /* a button's "action" that is the Escape key */

/* XInput, loaded at run time (the exe does not import it) */
typedef DWORD(WINAPI *XInputGetState_t)(DWORD, gp_xstate *);
typedef DWORD(WINAPI *XInputSetState_t)(DWORD, WORD *); /* XINPUT_VIBRATION: left (heavy), right (light) */
static XInputGetState_t g_xget;
static XInputSetState_t g_xset;
static const char *g_xdll = "";

enum { B_A, B_B, B_X, B_Y, B_LB, B_RB, B_LT, B_RT, B_L3, B_R3, B_UP, B_DOWN, B_LEFT, B_RIGHT, B_START, B_BACK, B_COUNT };
static const struct {
    const char *name;
    WORD mask;     /* XInput bit, 0 = trigger */
    int key;       /* IW4 pad key code, passed to the key handler */
    int menu_key;  /* keyboard key in menus, 0 = none */
    const char *def;
} g_btn[B_COUNT] = {
    {"a", 0x1000, 1, K_ENTER, "+gostand"},
    {"b", 0x2000, 2, K_ESCAPE, "+stance"},
    {"x", 0x4000, 3, K_MOUSE1, "+usereload"},
    {"y", 0x8000, 4, 0, "weapnext"},
    {"lb", 0x0100, 5, K_PGUP, "+smoke"},
    {"rb", 0x0200, 6, K_PGDN, "+frag"},
    {"lt", 0, 18, 0, "+speed_throw"},
    {"rt", 0, 19, 0, "+attack"},
    {"l3", 0x0040, 16, 0, "+breath_sprint"},
    {"r3", 0x0080, 17, 0, "+melee"},
    {"up", 0x0001, 20, K_UPARROW, "+actionslot 1"},
    {"down", 0x0002, 21, K_DOWNARROW, "+actionslot 2"},
    {"left", 0x0004, 22, K_LEFTARROW, "+actionslot 3"},
    {"right", 0x0008, 23, K_RIGHTARROW, "+actionslot 4"},
    {"start", 0x0010, 14, K_ESCAPE, "menu"},
    {"back", 0x0020, 15, 0, "+scores"},
};
static int g_bind[B_COUNT]; /* action number, ACTION_MENU, or 0 */

/* settings */
static struct {
    const char *name;
    float value, def, lo, hi;
    const char *help;
} g_set[] = {
#define S_DEADZONE 0
    {"deadzone", 0, 0.2f, 0, 0.9f, "stick inner deadzone (0..0.9 of full deflection)"},
#define S_DEADZONE_OUTER 1
    {"deadzone_outer", 0, 0.02f, 0, 0.5f, "outer deadzone: deflection past 1 - this counts as full"},
#define S_CURVE 2
    {"curve", 0, 2.0f, 1.0f, 4.0f, "look response exponent (1 linear, 2 = IW's squared)"},
#define S_YAW 3
    {"yaw", 0, 260.0f, 10.0f, 1080.0f, "full-stick turn rate, degrees per second, from the hip"},
#define S_PITCH 4
    {"pitch", 0, 90.0f, 10.0f, 1080.0f, "full-stick up/down rate, degrees per second, from the hip"},
#define S_YAW_ADS 5
    {"yaw_ads", 0, 90.0f, 10.0f, 1080.0f, "turn rate while the aim button is held"},
#define S_PITCH_ADS 6
    {"pitch_ads", 0, 55.0f, 10.0f, 1080.0f, "up/down rate while the aim button is held"},
#define S_SENS 7
    {"sensitivity", 0, 1.0f, 0.1f, 5.0f, "multiplies all turn rates"},
#define S_ACCEL 8
    {"accel", 0, 1200.0f, 0, 10000.0f, "how fast the turn speed may rise, degrees per second per second (0 = at once)"},
#define S_INVERT 9
    {"invert", 0, 0, 0, 1, "1 = stick up looks down"},
#define S_TRIGGER 10
    {"trigger", 0, 0.13f, 0.01f, 0.9f, "how far a trigger is pulled before it counts as pressed"},
#define S_CURSOR 11
    {"cursor_speed", 0, 1200.0f, 50.0f, 5000.0f, "menu cursor speed with the right stick, pixels per second"},
#define S_PROMPTS 12
    {"prompts", 0, 1.0f, 0, 3.0f, "button names in hints while the pad is used: 0 off, 1 by the pad, 2 Xbox, 3 PlayStation"},
#define S_MENU_CURSOR 13
    {"menu_cursor", 0, 1.0f, 0, 1.0f, "1 = the right stick moves the mouse cursor in menus; 0 = D-pad and left stick only"},
#define S_RUMBLE 14
    {"rumble", 0, 1.0f, 0, 1.0f, "rumble strength (0 off .. 1 full): own shots, damage, death, hard landings"},
};
#define SET_COUNT (int)(sizeof g_set / sizeof g_set[0])

static volatile LONG g_on = 1;
static int g_installed;          /* 2 = both stick hooks in */
static void *g_orig_adjust, *g_orig_keymove;

static int g_port = -1;          /* connected XInput user index */
static gp_xstate g_cur;          /* last state read */
static int g_have;               /* g_cur valid */
static const char *g_source = ""; /* where g_cur came from */

/* button state across frames */
static struct {
    int down;
    int mode;          /* 1 = pressed in a match (game action), 2 = pressed in a menu (key) */
    int sent;          /* action or key that went out */
    DWORD next_repeat; /* menu arrows */
} g_bs[B_COUNT];
static int g_stick_dir;          /* left-stick arrow key held in menus, 0 none */
static DWORD g_stick_repeat;
static float g_yaw_speed, g_pitch_speed; /* current turn speeds (accel ramp), deg/s */
static float g_cursor_fx, g_cursor_fy;
static long g_presses;
static volatile LONG g_last_pad;  /* 1: the pad was the input used last */
static int g_pretend;             /* cx_gpad pretend 1: prompts as if a pad were in use (tests) */
static int g_prompt_sites;        /* CL_GetKeyBinding calls hooked */
static void *g_orig_binding;

static void load_xinput(void)
{
    static const char *dlls[] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};
    int i;
    for (i = 0; i < 3 && !g_xget; i++) {
        HMODULE m = LoadLibraryA(dlls[i]);
        if (m && (g_xget = (XInputGetState_t)GetProcAddress(m, "XInputGetState")) != NULL) {
            g_xdll = dlls[i];
            g_xset = (XInputSetState_t)GetProcAddress(m, "XInputSetState");
        }
    }
}

/* XInputGetState on a slot with no pad is slow (it asks the device stack each time), and the game thread used to try
 * all four every 2 s while no Xbox pad was connected: a hitch every 2 s for keyboard and mouse players. The empty slots
 * are now tried on a thread of their own; it publishes the first slot that answers in g_found_port, and the game thread
 * only ever reads the slot it knows. Nothing is asked while the controller is off (gamepad=0 / cx_gpad 0). */
static volatile LONG g_found_port = -1; /* scanner -> game thread */
static HANDLE g_scan_wake;              /* set when the game thread loses its pad or the setting turns on */

static DWORD WINAPI xinput_scan_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        if (g_on && g_xget && g_port < 0 && g_found_port < 0) {
            gp_xstate st;
            int p;
            for (p = 0; p < 4; p++)
                if (g_xget((DWORD)p, &st) == ERROR_SUCCESS) {
                    InterlockedExchange(&g_found_port, p);
                    break;
                }
        }
        WaitForSingleObject(g_scan_wake, 2000);
    }
}

static void xinput_scan_start(void)
{
    if (g_scan_wake || !g_xget)
        return;
    g_scan_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    CreateThread(NULL, 0, xinput_scan_thread, NULL, 0, NULL);
}

/* main thread: refresh g_cur from the known XInput slot, else from a PlayStation pad (gamepad_hid.c) */
static void read_pad(void)
{
    LONG found;
    if (!g_on) {
        g_have = 0;
        return;
    }
    if (!g_xget) {
        g_have = gamepad_hid_get(&g_cur, &g_source);
        return;
    }
    if (g_port < 0 && (found = g_found_port) >= 0) {
        g_port = (int)found;
        out(BRAND_LOG_PREFIX "controller %d connected (%s)\n", g_port + 1, g_xdll);
    }
    if (g_port >= 0) {
        if (g_xget((DWORD)g_port, &g_cur) == ERROR_SUCCESS) {
            g_have = 1;
            g_source = g_xdll;
            return;
        }
        out(BRAND_LOG_PREFIX "controller %d disconnected\n", g_port + 1);
        g_port = -1;
        InterlockedExchange(&g_found_port, -1);
        if (g_scan_wake)
            SetEvent(g_scan_wake);
    }
    /* a DualSense / DualShock 4 read directly (gamepad_hid.c) when no Xbox pad is there */
    g_have = gamepad_hid_get(&g_cur, &g_source);
}

/* radial deadzone: (x, y) in -1..1 -> direction * t, t in 0..1 after the deadzones; returns t */
static float stick(SHORT sx, SHORT sy, float *x, float *y)
{
    float fx = sx < -32767 ? -1.0f : sx / 32767.0f, fy = sy < -32767 ? -1.0f : sy / 32767.0f,
          m = sqrtf(fx * fx + fy * fy), inner = g_set[S_DEADZONE].value, outer = g_set[S_DEADZONE_OUTER].value, t;
    if (m <= inner || m <= 0.0001f) {
        *x = *y = 0.0f;
        return 0.0f;
    }
    t = (m - inner) / (1.0f - outer - inner);
    if (t > 1.0f)
        t = 1.0f;
    *x = fx / m;
    *y = fy / m;
    return t;
}

static int is_down(int b)
{
    float thr = g_set[S_TRIGGER].value * 255.0f;
    if (b == B_LT)
        return g_cur.lt > (g_bs[b].down ? thr * 0.7f : thr);
    if (b == B_RT)
        return g_cur.rt > (g_bs[b].down ? thr * 0.7f : thr);
    return (g_cur.buttons & g_btn[b].mask) != 0;
}

static uintptr_t client_state(void)
{
    return (uintptr_t)(*(const unsigned *)A(GP_CL_PTR) ^ GP_CL_XOR);
}

static const char *action_name(int action)
{
    const char *const *names = (const char *const *)A(GP_ACTIONS);
    if (action == ACTION_MENU)
        return "menu";
    if (action <= 0 || action > GP_ACTION_COUNT)
        return "none";
    return names[action - 1] ? names[action - 1] : "?";
}

/* "+attack", "+actionslot 1", "weapnext", "menu", "none" or an action number -> action, -2 = unknown */
static int action_from(const char *s)
{
    const char *const *names = (const char *const *)A(GP_ACTIONS);
    int i;
    if (!_stricmp(s, "menu"))
        return ACTION_MENU;
    if (!*s || !_stricmp(s, "none"))
        return 0;
    if (*s >= '0' && *s <= '9') {
        i = atoi(s);
        return i >= 0 && i <= GP_ACTION_COUNT ? i : -2;
    }
    for (i = 0; i < GP_ACTION_COUNT; i++)
        if (names[i] && !_stricmp(names[i], s))
            return i + 1;
    return -2;
}

static void key_handler(int action, int key)
{
    uintptr_t fn = A(GP_KEYHANDLER);
    __try {
        __asm {
            xor ecx, ecx
            push key
            push action
            call fn
            add esp, 8
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out(BRAND_LOG_PREFIX "controller action %d faulted\n", action);
    }
}

static void key_event(int key, int down)
{
    typedef void(__cdecl * KeyEvent_t)(int, int, int, int);
    __try {
        ((KeyEvent_t)A(GP_KEYEVENT))(0, key, down, (int)GetTickCount());
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out(BRAND_LOG_PREFIX "controller key %d faulted\n", key);
    }
}

static void release_button(int b)
{
    if (g_bs[b].mode == 1) {
        int a = g_bs[b].sent;
        if (a == ACTION_MENU)
            key_event(K_ESCAPE, 0);
        else if (a > 0 && a < 87 && (a & 1))
            key_handler(a + 1, g_btn[b].key);
    } else if (g_bs[b].mode == 2 && g_bs[b].sent) {
        key_event(g_bs[b].sent, 0);
    }
    g_bs[b].mode = 0;
    g_bs[b].sent = 0;
}

static void release_all(void)
{
    int b;
    /* .down stays: a button still held (Start that just opened the menu) must not count as a new press */
    for (b = 0; b < B_COUNT; b++)
        if (g_bs[b].mode)
            release_button(b);
    if (g_stick_dir) {
        key_event(g_stick_dir, 0);
        g_stick_dir = 0;
    }
    g_yaw_speed = g_pitch_speed = 0.0f;
}

/* 0 = do nothing (no pad, not focused, console or r1-mod panel open), 1 = in a match, 2 = menus */
static int mode_now(void)
{
    int catchers, conn;
    HWND hwnd;
    if (!g_on || !g_have)
        return 0;
    hwnd = *(HWND *)A(EA319_HWND);
    if (!hwnd || GetForegroundWindow() != hwnd)
        return 0;
    catchers = *(const int *)A(EA319_KEYCATCHERS);
    conn = *(const int *)A(EA319_CONNSTATE);
    if (catchers & 1)
        return 0;
    return conn == 10 && (catchers & ~8) == 0 ? 1 : 2;
}

static int aiming(void)
{
    int b;
    for (b = 0; b < B_COUNT; b++) {
        const char *n;
        if (g_bs[b].mode != 1 || g_bs[b].sent <= 0)
            continue;
        n = action_name(g_bs[b].sent);
        if (!_stricmp(n, "+speed_throw") || !_stricmp(n, "+toggleads_throw"))
            return 1;
    }
    return 0;
}

/* menus: the right stick moves the Windows cursor inside the game window */
static void move_cursor(float dt)
{
    HWND hwnd = *(HWND *)A(EA319_HWND);
    float x, y, t = stick(g_cur.rx, g_cur.ry, &x, &y), speed;
    POINT p;
    RECT r;
    if (t <= 0.0f || !GetCursorPos(&p) || !GetClientRect(hwnd, &r))
        return;
    speed = g_set[S_CURSOR].value * t * t * dt;
    g_cursor_fx += x * speed;
    g_cursor_fy -= y * speed;
    p.x += (LONG)g_cursor_fx;
    p.y += (LONG)g_cursor_fy;
    g_cursor_fx -= (float)(LONG)g_cursor_fx;
    g_cursor_fy -= (float)(LONG)g_cursor_fy;
    {
        POINT tl = {r.left, r.top}, br = {r.right - 1, r.bottom - 1};
        ClientToScreen(hwnd, &tl);
        ClientToScreen(hwnd, &br);
        if (p.x < tl.x) p.x = tl.x;
        if (p.y < tl.y) p.y = tl.y;
        if (p.x > br.x) p.x = br.x;
        if (p.y > br.y) p.y = br.y;
    }
    SetCursorPos(p.x, p.y);
}

/* main thread, every frame (render.c's 2D frame) */
/* ---- rumble ----
 * The 3.19 PC client has no rumble at all (no rumble assets or code; it never imports XInput), so r1-mod makes its
 * own from the predicted player state (dword_1C1D188[dword_82C3B58] ^ 0xFBB2C97A, as checksum.c / path.c):
 *   - a shot: the clip ammo of all clip records (+1172, 12 bytes: key, hand 0, hand 1; up to 16) went down while
 *     the same weapon (+0x3F8) is held; a shot after a pause kicks harder than one in a burst;
 *   - damage: health (+420) went down, scaled by max health (+428); reaching 0 is the long death rumble;
 *   - a hard landing: the vertical speed (+68) was a fast fall and stopped.
 * Only in a match (connstate 10), only while the pad is the input used last, scaled by [gamepad] rumble.
 * Effects decay linearly; the motors run at the strongest effect's level. Xbox pads get XInputSetState, PlayStation
 * pads read directly an output report (gamepad_hid.c). cx_gpad rumble [heavy light ms] tests it anywhere. */
#define RB_CONNSTATE   0x76446B0u
#define RB_PS_KEY      0x82C3B58u
#define RB_PS_TABLE    0x1C1D188u
#define RB_PS_XOR      0xFBB2C97Au
#define RB_WEAPON      0x3F8
#define RB_CLIPS       1172
#define RB_CLIP_COUNT  16
#define RB_HEALTH      420
#define RB_MAX_HEALTH  428
#define RB_VEL_Z       68
#define RB_EFFECTS     8

/* effects of the game's own rumble files (r1-mod_rumble319.tsv, tools\data\gen_rumble319.py): two curves, low = heavy
 * motor, high = light motor, each a list of (time 0..1, amplitude 0..1) */
#define RB_DEFS    12
#define RB_POINTS  16
#define RB_WEAPONS 4096
typedef struct {
    char name[24];
    DWORD ms;
    int n[2];
    float t[2][RB_POINTS], a[2][RB_POINTS];
} rb_def;
static rb_def g_rb_def[RB_DEFS];
static int g_rb_ndef, g_rb_loaded;
static signed char g_rb_wfx[RB_WEAPONS]; /* weapon id -> g_rb_def index, -1 none */

static struct {
    float heavy, light; /* 0..1 at the start (the gain, for a curve effect) */
    DWORD start, ms;
    int test;           /* cx_gpad rumble: runs outside a match too */
    const rb_def *def;  /* the curves, or NULL for a linear decay from heavy / light */
} g_fx[RB_EFFECTS];
static int g_rb_heavy = -1, g_rb_light = -1; /* last sent, 0..255 */
static int g_rb_port = -1;                    /* XInput port it went to */
static int g_rb_seen[4];                      /* last read: weapon, clip ammo, health, max health (cx_gpad) */
static float g_rb_seen_vz;

static float rb_eval(const rb_def *d, int m, float x)
{
    int i;
    if (d->n[m] < 1)
        return 0.0f;
    if (x <= d->t[m][0])
        return d->a[m][0];
    for (i = 1; i < d->n[m]; i++)
        if (x <= d->t[m][i]) {
            float span = d->t[m][i] - d->t[m][i - 1];
            return span > 1e-6f ? d->a[m][i - 1] + (d->a[m][i] - d->a[m][i - 1]) * (x - d->t[m][i - 1]) / span
                                : d->a[m][i];
        }
    return d->a[m][d->n[m] - 1];
}

static int rb_parse_curve(char *s, float *t, float *a)
{
    int n = 0;
    while (s && *s && n < RB_POINTS) {
        char *next = strchr(s, ';');
        if (next)
            *next++ = 0;
        if (sscanf(s, "%f,%f", &t[n], &a[n]) == 2)
            n++;
        s = next;
    }
    return n;
}

/* r1-mod_rumble319.tsv next to the DLL: "fx name seconds low high" and "w weapon-id fx-name" rows; without it the
 * built-in pulses are used */
static void rumble_load(void)
{
    char path[MAX_PATH], line[1024];
    FILE *f;
    int i;
    g_rb_loaded = 1;
    for (i = 0; i < RB_WEAPONS; i++)
        g_rb_wfx[i] = -1;
    _snprintf(path, sizeof path, "%sr1-mod_rumble319.tsv", g_dir);
    path[sizeof path - 1] = 0;
    if (!(f = fopen(path, "rb")))
        return;
    while (fgets(line, sizeof line, f)) {
        char *col[5] = {0}, *p = line;
        int c = 0;
        if (line[0] == '#')
            continue;
        while (c < 5 && p) {
            col[c++] = p;
            if ((p = strpbrk(p, "\t\r\n")) != NULL) {
                char ch = *p;
                *p++ = 0;
                if (ch != '\t')
                    break;
            }
        }
        if (c >= 5 && !strcmp(col[0], "fx") && g_rb_ndef < RB_DEFS) {
            rb_def *d = &g_rb_def[g_rb_ndef];
            strncpy(d->name, col[1], sizeof d->name - 1);
            d->ms = (DWORD)(atof(col[2]) * 1000.0 + 0.5);
            d->n[0] = rb_parse_curve(col[3], d->t[0], d->a[0]);
            d->n[1] = rb_parse_curve(col[4], d->t[1], d->a[1]);
            if (d->ms >= 20 && d->ms <= 5000)
                g_rb_ndef++;
            else
                memset(d, 0, sizeof *d);
        } else if (c >= 3 && !strcmp(col[0], "w")) {
            int id = atoi(col[1]), k;
            for (k = 0; k < g_rb_ndef; k++)
                if (!strcmp(g_rb_def[k].name, col[2]) && id > 0 && id < RB_WEAPONS)
                    g_rb_wfx[id] = (signed char)k;
        }
    }
    fclose(f);
}

static const rb_def *rb_find(const char *name)
{
    int k;
    for (k = 0; k < g_rb_ndef; k++)
        if (!strcmp(g_rb_def[k].name, name))
            return &g_rb_def[k];
    return NULL;
}

/* a curve effect from the game's rumble files; gain scales both motors */
static void rumble_add_def(const rb_def *d, float gain, int test)
{
    int i, slot = 0;
    DWORD now = GetTickCount();
    float weakest = 1e9f;
    for (i = 0; i < RB_EFFECTS; i++) {
        float left = 0.0f;
        if (g_fx[i].ms && now - g_fx[i].start < g_fx[i].ms)
            left = (g_fx[i].heavy + g_fx[i].light) * (1.0f - (float)(now - g_fx[i].start) / g_fx[i].ms);
        if (left < weakest) {
            weakest = left;
            slot = i;
        }
    }
    g_fx[slot].heavy = g_fx[slot].light = gain, g_fx[slot].start = now, g_fx[slot].ms = d->ms;
    g_fx[slot].test = test, g_fx[slot].def = d;
}

static void rumble_add(float heavy, float light, DWORD ms, int test)
{
    DWORD now = GetTickCount();
    int i, slot = 0;
    float weakest = 1e9f;
    for (i = 0; i < RB_EFFECTS; i++) { /* a free slot, else the effect with the least left */
        float left = 0.0f;
        if (g_fx[i].ms && now - g_fx[i].start < g_fx[i].ms)
            left = (g_fx[i].heavy + g_fx[i].light) * (1.0f - (float)(now - g_fx[i].start) / g_fx[i].ms);
        if (left < weakest) {
            weakest = left;
            slot = i;
        }
    }
    g_fx[slot].heavy = heavy, g_fx[slot].light = light, g_fx[slot].start = now, g_fx[slot].ms = ms;
    g_fx[slot].test = test;
    g_fx[slot].def = NULL;
}

static void rumble_send(int heavy, int light)
{
    int xport = g_xset && g_port >= 0 && g_have && g_source == g_xdll ? g_port : -1;
    if (heavy == g_rb_heavy && light == g_rb_light && xport == g_rb_port)
        return;
    if (g_rb_port >= 0 && g_rb_port != xport) { /* the Xbox pad went away or another took over: stop it */
        WORD off[2] = {0, 0};
        g_xset((DWORD)g_rb_port, off);
    }
    if (xport >= 0) {
        WORD v[2];
        v[0] = (WORD)(heavy * 257), v[1] = (WORD)(light * 257);
        g_xset((DWORD)xport, v);
        gamepad_hid_rumble(0, 0);
    } else
        gamepad_hid_rumble(heavy, light);
    g_rb_heavy = heavy, g_rb_light = light, g_rb_port = xport;
}

/* game signals -> new effects; main thread */
static void rumble_signals(int active)
{
    static int valid, prev_weapon, prev_clip, prev_health;
    static float prev_vz;
    static DWORD last_shot;
    const unsigned char *ps;
    unsigned key;
    int weapon, clip = 0, health, max_health, r;
    float vz;
    if (*(volatile int *)A(RB_CONNSTATE) != 10) {
        valid = 0;
        return;
    }
    key = *(volatile unsigned *)A(RB_PS_KEY);
    if (key > 7)
        return;
    ps = (const unsigned char *)(((volatile unsigned *)A(RB_PS_TABLE))[key] ^ RB_PS_XOR);
    if ((uintptr_t)ps < 0x10000)
        return;
    weapon = *(const int *)(ps + RB_WEAPON);
    for (r = 0; r < RB_CLIP_COUNT; r++) {
        const int *rec = (const int *)(ps + RB_CLIPS + 12 * r);
        if (rec[0] > 0 && rec[1] >= 0 && rec[1] < 1000 && rec[2] >= 0 && rec[2] < 1000)
            clip += rec[1] + rec[2];
    }
    health = *(const int *)(ps + RB_HEALTH);
    max_health = *(const int *)(ps + RB_MAX_HEALTH);
    vz = *(const float *)(ps + RB_VEL_Z);
    if (vz != vz)
        vz = 0.0f;
    if (valid && active) {
        DWORD now = GetTickCount();
        if (weapon == prev_weapon && clip < prev_clip && prev_clip - clip <= 8) {
            /* single shots and the first of a burst kick; held fire is a lighter buzz */
            int burst = now - last_shot < 200;
            int wid = weapon >= 0 && weapon < RB_WEAPONS ? g_rb_wfx[weapon] : -1;
            if (wid >= 0)
                rumble_add_def(&g_rb_def[wid], burst ? 0.7f : 1.0f, 0);
            else if (burst)
                rumble_add(0.25f, 0.55f, 70, 0);
            else
                rumble_add(0.55f, 0.75f, 110, 0);
            last_shot = now;
        }
        if (max_health > 0 && max_health < 10000 && health < prev_health && prev_health > 0) {
            if (health <= 0)
                rumble_add(1.0f, 0.6f, 650, 0);
            else {
                float f = (float)(prev_health - health) / max_health;
                const rb_def *dd = rb_find(f >= 0.3f ? "damage_heavy" : "damage_light");
                if (f > 1.0f)
                    f = 1.0f;
                if (dd)
                    rumble_add_def(dd, 0.6f + 0.4f * f, 0);
                else
                    rumble_add(0.45f + 0.55f * f, 0.25f + 0.35f * f, 160 + (DWORD)(380 * f), 0);
            }
        }
        if (prev_vz < -380.0f && vz > -60.0f && health > 0) {
            float f = (-prev_vz - 380.0f) / 520.0f;
            if (f > 1.0f)
                f = 1.0f;
            rumble_add(0.35f + 0.5f * f, 0.15f, 110 + (DWORD)(120 * f), 0);
        }
    }
    g_rb_seen[0] = weapon, g_rb_seen[1] = clip, g_rb_seen[2] = health, g_rb_seen[3] = max_health;
    g_rb_seen_vz = vz;
    prev_weapon = weapon, prev_clip = clip, prev_health = health, prev_vz = vz;
    valid = 1;
}

static void rumble_frame(void)
{
    DWORD now = GetTickCount();
    float scale = g_set[S_RUMBLE].value, heavy = 0.0f, light = 0.0f;
    int active = g_on && g_have && g_last_pad && scale > 0.0f, i;
    if (!g_rb_loaded)
        rumble_load();
    __try {
        rumble_signals(active);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    for (i = 0; i < RB_EFFECTS; i++) {
        float left;
        if (!g_fx[i].ms)
            continue;
        if (now - g_fx[i].start >= g_fx[i].ms || (!active && !g_fx[i].test)) {
            g_fx[i].ms = 0;
            continue;
        }
        if (g_fx[i].def) { /* the game's own curves over the effect's duration */
            float x = (float)(now - g_fx[i].start) / g_fx[i].ms;
            float h = rb_eval(g_fx[i].def, 0, x) * g_fx[i].heavy, l = rb_eval(g_fx[i].def, 1, x) * g_fx[i].light;
            if (h > heavy)
                heavy = h;
            if (l > light)
                light = l;
            continue;
        }
        left = 1.0f - (float)(now - g_fx[i].start) / g_fx[i].ms;
        if (g_fx[i].heavy * left > heavy)
            heavy = g_fx[i].heavy * left;
        if (g_fx[i].light * left > light)
            light = g_fx[i].light * left;
    }
    if (scale <= 0.0f)
        heavy = light = 0.0f;
    rumble_send((int)(heavy * scale * 255.0f + 0.5f), (int)(light * scale * 255.0f + 0.5f));
}

void gamepad_frame(void)
{
    static int last_mode;
    static LONGLONG last_qpc, qpc_freq;
    DWORD now = GetTickCount(); /* menu key repeat times only */
    LARGE_INTEGER q;
    float dt;
    int mode, b;
    /* the menu cursor's step: GetTickCount moves in 15.6 ms steps, which made the cursor jerk at high frame rates */
    QueryPerformanceCounter(&q);
    if (!qpc_freq) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        qpc_freq = f.QuadPart;
    }
    dt = last_qpc ? (float)((double)(q.QuadPart - last_qpc) / (double)qpc_freq) : 0.0f;
    last_qpc = q.QuadPart;
    if (dt > 0.1f)
        dt = 0.1f;
    if (!g_installed)
        return;
    read_pad();
    if (g_have && !g_last_pad) { /* any button, trigger or stick in use: the pad is the input now */
        float x, y;
        if ((g_cur.buttons & 0xF3FF) || g_cur.lt > 60 || g_cur.rt > 60 || stick(g_cur.lx, g_cur.ly, &x, &y) > 0.3f ||
            stick(g_cur.rx, g_cur.ry, &x, &y) > 0.3f)
            InterlockedExchange(&g_last_pad, 1);
    }
    rumble_frame();
    __try {
        mode = mode_now();
        if (mode != last_mode) {
            release_all(); /* nothing stays held across a menu opening or the pad going away */
            last_mode = mode;
        }
        if (!mode)
            return;
        for (b = 0; b < B_COUNT; b++) {
            int d = is_down(b);
            if (d && !g_bs[b].down) {
                g_presses++;
                if (mode == 1) {
                    int a = g_bind[b];
                    g_bs[b].mode = 1;
                    g_bs[b].sent = a;
                    if (a == ACTION_MENU)
                        key_event(K_ESCAPE, 1);
                    else if (a > 0)
                        key_handler(a, g_btn[b].key);
                } else if (g_btn[b].menu_key) {
                    g_bs[b].mode = 2;
                    g_bs[b].sent = g_btn[b].menu_key;
                    g_bs[b].next_repeat = now + 420;
                    key_event(g_btn[b].menu_key, 1);
                }
            } else if (!d && g_bs[b].down) {
                release_button(b);
            } else if (d && g_bs[b].mode == 2 && b >= B_UP && b <= B_RIGHT && (LONG)(now - g_bs[b].next_repeat) >= 0) {
                g_bs[b].next_repeat = now + 140;
                key_event(g_bs[b].sent, 1);
            }
            g_bs[b].down = d;
        }
        if (mode == 2) {
            /* left stick = arrow keys, with repeat */
            float x, y, t = stick(g_cur.lx, g_cur.ly, &x, &y);
            int dir = 0;
            if (t > 0.5f || (g_stick_dir && t > 0.3f))
                dir = fabsf(x) > fabsf(y) ? (x > 0 ? K_RIGHTARROW : K_LEFTARROW) : (y > 0 ? K_UPARROW : K_DOWNARROW);
            if (dir != g_stick_dir) {
                if (g_stick_dir)
                    key_event(g_stick_dir, 0);
                if (dir)
                    key_event(dir, 1);
                g_stick_dir = dir;
                g_stick_repeat = now + 420;
            } else if (dir && (LONG)(now - g_stick_repeat) >= 0) {
                g_stick_repeat = now + 140;
                key_event(dir, 1);
            }
            if (g_set[S_MENU_CURSOR].value >= 0.5f)
                move_cursor(dt);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

/* after CL_AdjustAngles: the right stick turns the view */
static void __cdecl look_apply(int lc)
{
    uintptr_t cl;
    float x, y, t, dt, yaw_rate, pitch_rate, accel, target, cap;
    int ads;
    if (lc != 0 || mode_now() != 1)
        return;
    __try {
        read_pad();
        if (!g_have)
            return;
        cl = client_state();
        if (*(const unsigned *)(cl + CL_FLAGS) & 0x80000800u)
            return;
        dt = *(const int *)A(GP_FRAMETIME) * 0.001f;
        t = stick(g_cur.rx, g_cur.ry, &x, &y);
        t = powf(t, g_set[S_CURVE].value);
        x *= t;
        y *= t;
        ads = aiming();
        yaw_rate = g_set[ads ? S_YAW_ADS : S_YAW].value * g_set[S_SENS].value;
        pitch_rate = g_set[ads ? S_PITCH_ADS : S_PITCH].value * g_set[S_SENS].value;
        cap = *(const float *)(cl + CL_YAW_CAP);
        if (cap > 0.0f && cap < yaw_rate)
            yaw_rate = cap;
        cap = *(const float *)(cl + CL_PITCH_CAP);
        if (cap > 0.0f && cap < pitch_rate)
            pitch_rate = cap;
        /* the turn speed may drop at once but only rise at the accel rate (IW's aim_accel_turnrate_lerp) */
        accel = g_set[S_ACCEL].value * g_set[S_SENS].value * dt;
        target = fabsf(x) * yaw_rate;
        g_yaw_speed = accel <= 0.0f || target <= g_yaw_speed ? target
                      : (target - g_yaw_speed > accel ? g_yaw_speed + accel : target);
        target = fabsf(y) * pitch_rate;
        g_pitch_speed = accel <= 0.0f || target <= g_pitch_speed ? target
                        : (target - g_pitch_speed > accel ? g_pitch_speed + accel : target);
        /* IW angles: yaw grows to the left, pitch grows downwards */
        *(float *)(cl + CL_YAW) -= (x < 0 ? -1.0f : 1.0f) * g_yaw_speed * dt;
        if (g_set[S_INVERT].value >= 0.5f)
            *(float *)(cl + CL_PITCH) += (y < 0 ? -1.0f : 1.0f) * g_pitch_speed * dt;
        else
            *(float *)(cl + CL_PITCH) -= (y < 0 ? -1.0f : 1.0f) * g_pitch_speed * dt;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static signed char clamp_move(int v)
{
    return (signed char)(v > 127 ? 127 : v < -128 ? -128 : v);
}

/* after CL_KeyMove: the left stick moves, in 8 directions at full speed (what the wire can carry) */
static void __cdecl move_apply(int lc, unsigned char *cmd)
{
    float x, y;
    int fwd = 0, right = 0;
    if (lc != 0 || !cmd || mode_now() != 1)
        return;
    __try {
        uintptr_t a = *(const uintptr_t *)A(GP_FREEZE_DVAR_A), b = *(const uintptr_t *)A(GP_FREEZE_DVAR_B);
        if (a && b && *(const int *)(a + 12) && !*(const int *)(b + 12))
            return;
        if (stick(g_cur.lx, g_cur.ly, &x, &y) <= 0.0f)
            return;
        /* 0.38 = sin 22.5 degrees: eight equal sectors */
        fwd = y > 0.38f ? 127 : y < -0.38f ? -127 : 0;
        right = x > 0.38f ? 127 : x < -0.38f ? -127 : 0;
        cmd[CMD_FORWARD] = (unsigned char)clamp_move((signed char)cmd[CMD_FORWARD] + fwd);
        cmd[CMD_RIGHT] = (unsigned char)clamp_move((signed char)cmd[CMD_RIGHT] + right);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

/* in place of the call to CL_AdjustAngles (eax = local client) */
static __declspec(naked) void adjust_hook(void)
{
    __asm {
        push eax
        call dword ptr [g_orig_adjust]
        pop eax
        pushad
        push eax
        call look_apply
        add esp, 4
        popad
        ret
    }
}

/* in place of the call to CL_KeyMove (cdecl lc, cmd); registers reach the original unchanged */
static __declspec(naked) void keymove_hook(void)
{
    __asm {
        push dword ptr [esp + 8]    /* cmd */
        push dword ptr [esp + 8]    /* lc */
        call dword ptr [g_orig_keymove]
        add esp, 8
        pushad
        push dword ptr [esp + 40]   /* cmd: 32 pushad + return + lc */
        push dword ptr [esp + 40]   /* lc */
        call move_apply
        add esp, 8
        popad
        ret
    }
}

/* ---- prompts ---- */
static const char *const g_names_xbox[B_COUNT] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "LS", "RS",
                                                  "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right", "Menu",
                                                  "View"};
static const char *const g_names_ps[B_COUNT] = {"Cross", "Circle", "Square", "Triangle", "L1", "R1", "L2", "R2",
                                                "L3", "R3", "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right",
                                                "Options", "Share"};

static int is_playstation(void)
{
    return g_have && g_source && _strnicmp(g_source, "xinput", 6) != 0;
}

static const char *const *prompt_names(void)
{
    int style = (int)(g_set[S_PROMPTS].value + 0.5f);
    if (style == 3 || (style == 1 && is_playstation()))
        return g_names_ps;
    return g_names_xbox;
}

/* a key or mouse button went down (overlay.cpp's window procedure): the keyboard is the input again */
void gamepad_input_kbm(void)
{
    if (g_last_pad)
        InterlockedExchange(&g_last_pad, 0);
}

int gamepad_prompts_active(void)
{
    return g_on && ((g_have && g_last_pad) || g_pretend) && g_set[S_PROMPTS].value >= 0.5f;
}

/* after CL_GetKeyBinding: a command bound on the pad shows the pad's button while the pad is in use */
static unsigned __cdecl binding_after(char *names, int lc, const char *cmd, unsigned bound)
{
    int b;
    if (lc != 0 || !cmd || !names || !gamepad_prompts_active())
        return bound;
    __try {
        for (b = 0; b < B_COUNT; b++)
            if (g_bind[b] > 0 && !_stricmp(action_name(g_bind[b]), cmd)) {
                strncpy(names, prompt_names()[b], 127);
                names[127] = 0;
                names[128] = 0; /* no second key */
                return 1;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return bound;
}

static __declspec(naked) void binding_hook(void)
{
    __asm {
        push ebp
        mov ebp, esp
        push ebx
        push esi
        push edi
        mov esi, eax
        mov edi, ecx
        mov ebx, [ebp + 8]
        push ebx
        mov eax, esi
        mov ecx, edi
        call dword ptr [g_orig_binding]
        add esp, 4
        push eax
        push ebx
        push edi
        push esi
        call binding_after
        add esp, 16
        pop edi
        pop esi
        pop ebx
        pop ebp
        ret
    }
}

/* ---- the overlay's view (DevGui Controller tab) ---- */
void gamepad_get_view(struct gp_view *v)
{
    int i;
    const char *const *labels = prompt_names();
    memset(v, 0, sizeof *v);
    v->on = g_on;
    v->installed = g_installed == 2;
    v->connected = g_have;
    v->last_pad = g_last_pad;
    v->playstation = is_playstation();
    v->prompt_sites = g_prompt_sites;
    v->presses = g_presses;
    if (g_have && g_source)
        strncpy(v->source, g_source, sizeof v->source - 1);
    v->buttons = g_cur.buttons;
    v->lt = g_cur.lt, v->rt = g_cur.rt;
    v->lx = g_cur.lx, v->ly = g_cur.ly, v->rx = g_cur.rx, v->ry = g_cur.ry;
    v->nset = SET_COUNT < GP_VIEW_SETS ? SET_COUNT : GP_VIEW_SETS;
    for (i = 0; i < v->nset; i++) {
        v->set[i].name = g_set[i].name;
        v->set[i].help = g_set[i].help;
        v->set[i].value = g_set[i].value;
        v->set[i].lo = g_set[i].lo;
        v->set[i].hi = g_set[i].hi;
        v->set[i].def = g_set[i].def;
    }
    for (i = 0; i < B_COUNT && i < GP_VIEW_BUTTONS; i++) {
        v->button[i].name = g_btn[i].name;
        v->button[i].label = labels[i];
        v->button[i].mask = g_btn[i].mask;
        __try {
            strncpy(v->button[i].action, action_name(g_bind[i]), sizeof v->button[i].action - 1);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
}

/* the action names a button can take, for the panel's lists; returns how many */
int gamepad_action_names(const char **names, int max)
{
    const char *const *list = (const char *const *)A(GP_ACTIONS);
    int i, n = 0;
    __try {
        for (i = 0; i < GP_ACTION_COUNT && n < max; i++)
            if (list[i] && list[i][0])
                names[n++] = list[i];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return n;
}

static void ini_path(char *ini)
{
    r1cfg_ini_path(ini, sizeof ini);
    ini[MAX_PATH - 1] = 0;
}

static void load_config(void)
{
    char ini[MAX_PATH], buf[64];
    int i;
    ini_path(ini);
    g_on = r1cfg_int(ini, "gamepad", 1) != 0;
    for (i = 0; i < SET_COUNT; i++) {
        float v;
        char ikey[64];
        _snprintf(ikey, sizeof ikey, "input_%s", g_set[i].name);
        ikey[sizeof ikey - 1] = 0;
        r1cfg_get(ini, ikey, "", buf, sizeof buf);
        v = buf[0] ? (float)atof(buf) : g_set[i].def;
        g_set[i].value = v < g_set[i].lo ? g_set[i].lo : v > g_set[i].hi ? g_set[i].hi : v;
    }
    for (i = 0; i < B_COUNT; i++) {
        char key[32];
        int a;
        _snprintf(key, sizeof key, "input_bind_%s", g_btn[i].name);
        r1cfg_get(ini, key, g_btn[i].def, buf, sizeof buf);
        a = action_from(buf);
        if (a == -2) {
            out(BRAND_LOG_PREFIX "r1xo.ini [r1xo] %s=%s is not an action; %s used\n", key, buf, g_btn[i].def);
            a = action_from(g_btn[i].def);
        }
        g_bind[i] = a < -1 ? 0 : a;
    }
}

static const char *const g_mode_names[] = {"idle", "match", "menu"};

/* cx_gpad [0|1] */
/* calls the prompt wrapper the way the six hint sites do (eax = names, ecx = local client, the command pushed) */
static unsigned call_binding(const char *cmd, char *names)
{
    unsigned n = 0;
    void *hook = (void *)binding_hook;
    if (!g_orig_binding)
        return 0xFFFFFFFFu; /* no hint site was recognised */
    __try {
        __asm {
            mov eax, names
            xor ecx, ecx
            push cmd
            call hook
            add esp, 4
            mov n, eax
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        n = 0xFFFFFFFFu;
    }
    return n;
}

static void __cdecl cmd_cx_gpad(void)
{
    char ini[MAX_PATH];
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "pretend")) {
        g_pretend = Cmd_Argc() >= 3 && atoi(Cmd_Argv(2)) != 0;
        out("controller: prompts %s\n", g_pretend ? "as if a pad were in use" : "follow the real input again");
        return;
    }
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "rumble")) {
        /* cx_gpad rumble [heavy light ms]: a test pulse (0..1 each), in menus too; [gamepad] rumble still scales it */
        float h = Cmd_Argc() >= 3 ? (float)atof(Cmd_Argv(2)) : 1.0f, l = Cmd_Argc() >= 4 ? (float)atof(Cmd_Argv(3)) : 0.5f;
        int ms = Cmd_Argc() >= 5 ? atoi(Cmd_Argv(4)) : 600;
        h = h < 0 ? 0 : h > 1 ? 1 : h, l = l < 0 ? 0 : l > 1 ? 1 : l, ms = ms < 20 ? 20 : ms > 5000 ? 5000 : ms;
        rumble_add(h, l, (DWORD)ms, 1);
        out("controller: rumble test heavy %.2f light %.2f for %d ms (strength %g) on %s\n", h, l, ms,
            g_set[S_RUMBLE].value, !g_have ? "no controller" : g_rb_port >= 0 || (g_xset && g_port >= 0) ? g_xdll : g_source);
        return;
    }
    if (Cmd_Argc() >= 3 && !strcmp(Cmd_Argv(1), "keyname")) {
        static char names[256];
        unsigned n;
        memset(names, 0, sizeof names);
        n = call_binding(Cmd_Argv(2), names);
        out("controller: keyname %s -> %u key(s): \"%s\"%s%s%s (prompts %s)\n", Cmd_Argv(2), n, names,
            names[128] ? " and \"" : "", names[128] ? names + 128 : "", names[128] ? "\"" : "",
            gamepad_prompts_active() ? "on" : "off");
        return;
    }
    if (Cmd_Argc() >= 2) {
        InterlockedExchange(&g_on, atoi(Cmd_Argv(1)) != 0);
        ini_path(ini);
        r1cfg_set(ini, "gamepad", g_on ? "1" : "0");
        if (g_on) {
            gamepad_hid_start();
            if (g_scan_wake)
                SetEvent(g_scan_wake); /* look for an Xbox pad now */
        }
    }
    out("controller: %s; %s; %d of 6 hint sites hooked; the pad is %sthe input used last; %s; %ld presses\n",
        g_on ? "on" : "off", g_installed == 2 ? "hooks in" : "hooks NOT in (calls not recognised)", g_prompt_sites,
        g_last_pad ? "" : "not ",
        !g_have ? "no controller found (Xbox pads checked every 2 s, PlayStation pads read directly)" : "connected",
        g_presses);
    if (g_have) {
        out("  %s: buttons 0x%04x  LT %d RT %d  left %d,%d  right %d,%d  mode %s\n", g_source,
            g_cur.buttons, g_cur.lt, g_cur.rt, g_cur.lx, g_cur.ly, g_cur.rx, g_cur.ry,
            g_mode_names[mode_now()]);
        out("  rumble %g: motors %d/%d; seen weapon %d, clip ammo %d, health %d/%d, vertical speed %.0f\n",
            g_set[S_RUMBLE].value, g_rb_heavy, g_rb_light, g_rb_seen[0], g_rb_seen[1], g_rb_seen[2], g_rb_seen[3],
            g_rb_seen_vz);
    }
}

/* cx_gpadbind [<button> [<action>|menu|none]] */
static void __cdecl cmd_cx_gpadbind(void)
{
    char ini[MAX_PATH], key[32];
    int i, a;
    if (Cmd_Argc() < 2) {
        for (i = 0; i < B_COUNT; i++)
            out("  %-6s %s\n", g_btn[i].name, action_name(g_bind[i]));
        out("cx_gpadbind <button> <action|menu|none|default>   (actions: cx_action319 names, e.g. +attack, weapnext)\n");
        return;
    }
    for (i = 0; i < B_COUNT && _stricmp(g_btn[i].name, Cmd_Argv(1)); i++)
        ;
    if (i == B_COUNT) {
        out("cx_gpadbind: buttons are a b x y lb rb lt rt l3 r3 up down left right start back\n");
        return;
    }
    if (Cmd_Argc() < 3) {
        out("  %s %s\n", g_btn[i].name, action_name(g_bind[i]));
        return;
    }
    {
        char want[64] = "";
        int k;
        for (k = 2; k < Cmd_Argc(); k++) { /* "+actionslot 1" arrives as two words */
            if (k > 2)
                strncat(want, " ", sizeof want - strlen(want) - 1);
            strncat(want, Cmd_Argv(k), sizeof want - strlen(want) - 1);
        }
        if (!_stricmp(want, "default"))
            strncpy(want, g_btn[i].def, sizeof want - 1);
        a = action_from(want);
        if (a == -2) {
            out("cx_gpadbind: \"%s\" is not an action\n", want);
            return;
        }
        if (g_bs[i].mode)
            release_button(i);
        g_bind[i] = a;
        ini_path(ini);
        _snprintf(key, sizeof key, "input_bind_%s", g_btn[i].name);
        r1cfg_set(ini, key, action_name(a));
        out("  %s %s\n", g_btn[i].name, action_name(a));
    }
}

/* cx_gpadset [<setting> [<value>|default]] */
static void __cdecl cmd_cx_gpadset(void)
{
    char ini[MAX_PATH], buf[32];
    int i;
    if (Cmd_Argc() < 2) {
        for (i = 0; i < SET_COUNT; i++)
            out("  %-14s %g  (%s; default %g)\n", g_set[i].name, g_set[i].value, g_set[i].help, g_set[i].def);
        return;
    }
    for (i = 0; i < SET_COUNT && _stricmp(g_set[i].name, Cmd_Argv(1)); i++)
        ;
    if (i == SET_COUNT) {
        out("cx_gpadset: no setting \"%s\" (cx_gpadset lists them)\n", Cmd_Argv(1));
        return;
    }
    if (Cmd_Argc() >= 3) {
        float v = !_stricmp(Cmd_Argv(2), "default") ? g_set[i].def : (float)atof(Cmd_Argv(2));
        g_set[i].value = v < g_set[i].lo ? g_set[i].lo : v > g_set[i].hi ? g_set[i].hi : v;
        if (g_set[i].value + g_set[S_DEADZONE_OUTER].value >= 0.95f && (i == S_DEADZONE || i == S_DEADZONE_OUTER))
            g_set[i].value = 0.95f - g_set[i == S_DEADZONE ? S_DEADZONE_OUTER : S_DEADZONE].value;
        ini_path(ini);
        _snprintf(buf, sizeof buf, "%g", g_set[i].value);
        {
            char key[64];
            _snprintf(key, sizeof key, "input_%s", g_set[i].name);
            key[sizeof key - 1] = 0;
            r1cfg_set(ini, key, buf);
        }
    }
    out("  %s %g  (%s)\n", g_set[i].name, g_set[i].value, g_set[i].help);
}

void gamepad_register(void)
{
    if (!g_engine || g_engine->build != BUILD_RETAIL_319)
        return;
    load_config();
    load_xinput();
    xinput_scan_start();
    command_add("cx_gpad", cmd_cx_gpad);
    command_add("cx_gpadbind", cmd_cx_gpadbind);
    command_add("cx_gpadset", cmd_cx_gpadset);
    if (!g_xget)
        out(BRAND_LOG_PREFIX "no XInput DLL found; only PlayStation controllers can be used\n");
    if (g_on)
        gamepad_hid_start();
    g_installed = patch_call(GP_SITE_ADJUST, GP_ADJUST, (void *)adjust_hook, &g_orig_adjust);
    g_installed += patch_call(GP_SITE_KEYMOVE, GP_KEYMOVE, (void *)keymove_hook, &g_orig_keymove);
    {
        static const unsigned sites[] = {0x45AB01u, 0x45AB1Au, 0x5FE368u, 0x6A274Fu, 0x6CFC0Du, 0x6D00FEu};
        int i;
        for (i = 0; i < 6; i++)
            g_prompt_sites += patch_call(sites[i], GP_BINDING, (void *)binding_hook, &g_orig_binding);
        if (g_prompt_sites != 6)
            out(BRAND_LOG_PREFIX "controller: %d of 6 hint key-name calls recognised\n", g_prompt_sites);
    }
    if (g_installed != 2)
        out(BRAND_LOG_PREFIX "controller: %d of 2 input calls recognised; controllers unavailable\n", g_installed);
}
