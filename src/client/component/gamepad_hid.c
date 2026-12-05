/* ---- PlayStation controllers without DS4Windows ----
 * Windows does not show a DualSense or DualShock 4 through XInput, so gamepad.c reads them as HID devices here
 * (Sony 054C: DualSense 0CE6, DualSense Edge 0DF2, DualShock 4 05C4 / 09CC) and turns each input report into
 * XInput's layout; everything after that is the same as for an Xbox pad. Report layouts as in iw4x-client's
 * src/Controller/Driver (GPL-3.0):
 *   DualSense  USB 0x01, 64 bytes, data from byte 1; Bluetooth 0x31, 78 bytes, data from byte 2:
 *              +0 LX +1 LY +2 RX +3 RY +4 L2 +5 R2 +7 buttons0 +8 buttons1 +9 buttons2
 *   DualShock4 USB 0x01, 64 bytes, data from byte 1; Bluetooth 0x11, 78 bytes, data from byte 3:
 *              +0 LX +1 LY +2 RX +3 RY +4 buttons0 +5 buttons1 +6 buttons2 +7 L2 +8 R2
 *   buttons0: low nibble = d-pad hat (0 up, clockwise, 8 none), 0x10 square, 0x20 cross, 0x40 circle, 0x80 triangle;
 *   buttons1: 0x01 L1, 0x02 R1, 0x10 create/share, 0x20 options, 0x40 L3, 0x80 R3; buttons2: 0x01 PS, 0x02 touchpad.
 * Over Bluetooth both start in a short mode (report 0x01, ~10 bytes, DS4 layout); reading feature report 0x05
 * (calibration) switches them to the full reports. hid.dll and setupapi.dll are loaded at run time.
 * The pad is read on its own thread (blocking ReadFile); gamepad.c takes the latest state each frame. If DS4Windows or
 * Steam already show it as an Xbox pad, XInput is used first, so a pad never counts twice. */
#include "std_include.h"
#include "component/components.h"
#include "component/gamepad.h"

typedef struct {
    DWORD cbSize;
    GUID InterfaceClassGuid;
    DWORD Flags;
    ULONG_PTR Reserved;
} gp_ifdata;
typedef struct {
    DWORD cbSize;
    char DevicePath[1];
} gp_ifdetail;
typedef struct {
    ULONG Size;
    USHORT VendorID, ProductID, VersionNumber;
} gp_hidattr;

typedef void(WINAPI *HidD_GetHidGuid_t)(GUID *);
typedef BOOLEAN(WINAPI *HidD_GetAttributes_t)(HANDLE, gp_hidattr *);
typedef BOOLEAN(WINAPI *HidD_GetFeature_t)(HANDLE, void *, ULONG);
typedef void *(WINAPI *SetupDiGetClassDevsA_t)(const GUID *, const char *, HWND, DWORD);
typedef BOOL(WINAPI *SetupDiEnumDeviceInterfaces_t)(void *, void *, const GUID *, DWORD, gp_ifdata *);
typedef BOOL(WINAPI *SetupDiGetDeviceInterfaceDetailA_t)(void *, gp_ifdata *, gp_ifdetail *, DWORD, DWORD *, void *);
typedef BOOL(WINAPI *SetupDiDestroyDeviceInfoList_t)(void *);

static HidD_GetHidGuid_t pGetHidGuid;
static HidD_GetAttributes_t pGetAttributes;
static HidD_GetFeature_t pGetFeature;
static SetupDiGetClassDevsA_t pGetClassDevs;
static SetupDiEnumDeviceInterfaces_t pEnumInterfaces;
static SetupDiGetDeviceInterfaceDetailA_t pGetDetail;
static SetupDiDestroyDeviceInfoList_t pDestroyList;

typedef BOOLEAN(WINAPI *HidD_GetPreparsedData_t)(HANDLE, void **);
typedef BOOLEAN(WINAPI *HidD_FreePreparsedData_t)(void *);
typedef LONG(WINAPI *HidP_GetCaps_t)(void *, void *);
static HidD_GetPreparsedData_t pGetPreparsed;
static HidD_FreePreparsedData_t pFreePreparsed;
static HidP_GetCaps_t pGetCaps;

static CRITICAL_SECTION g_cs;
static gp_xstate g_state;
static volatile LONG g_connected;
static const char *g_name = "";
static int g_started;

/* rumble (below): the pad found by the reader, for the writer's own handle */
static char g_path[1024];          /* under g_cs */
static volatile LONG g_pad_kind;   /* PAD_* of the connected pad */
static volatile LONG g_pad_bt;     /* 1 = Bluetooth reports */
static volatile LONG g_pad_gen;    /* +1 per connection: the writer reopens */
static volatile LONG g_ds_v2;      /* DualSense firmware with the second rumble emulation (update >= 0x0215) */
static volatile LONG g_rumble;     /* wanted motors: heavy << 8 | light */
static HANDLE g_rumble_wake;

enum { PAD_NONE, PAD_DUALSENSE, PAD_DS4 };

static int load_api(void)
{
    HMODULE hid = LoadLibraryA("hid.dll"), sapi = LoadLibraryA("setupapi.dll");
    if (!hid || !sapi)
        return 0;
    pGetHidGuid = (HidD_GetHidGuid_t)GetProcAddress(hid, "HidD_GetHidGuid");
    pGetAttributes = (HidD_GetAttributes_t)GetProcAddress(hid, "HidD_GetAttributes");
    pGetFeature = (HidD_GetFeature_t)GetProcAddress(hid, "HidD_GetFeature");
    pGetClassDevs = (SetupDiGetClassDevsA_t)GetProcAddress(sapi, "SetupDiGetClassDevsA");
    pEnumInterfaces = (SetupDiEnumDeviceInterfaces_t)GetProcAddress(sapi, "SetupDiEnumDeviceInterfaces");
    pGetDetail = (SetupDiGetDeviceInterfaceDetailA_t)GetProcAddress(sapi, "SetupDiGetDeviceInterfaceDetailA");
    pDestroyList = (SetupDiDestroyDeviceInfoList_t)GetProcAddress(sapi, "SetupDiDestroyDeviceInfoList");
    /* rumble only; reading works without them */
    pGetPreparsed = (HidD_GetPreparsedData_t)GetProcAddress(hid, "HidD_GetPreparsedData");
    pFreePreparsed = (HidD_FreePreparsedData_t)GetProcAddress(hid, "HidD_FreePreparsedData");
    pGetCaps = (HidP_GetCaps_t)GetProcAddress(hid, "HidP_GetCaps");
    return pGetHidGuid && pGetAttributes && pGetFeature && pGetClassDevs && pEnumInterfaces && pGetDetail &&
           pDestroyList;
}

static int pad_kind(USHORT vid, USHORT pid)
{
    if (vid != 0x054C)
        return PAD_NONE;
    if (pid == 0x0CE6 || pid == 0x0DF2)
        return PAD_DUALSENSE;
    if (pid == 0x05C4 || pid == 0x09CC)
        return PAD_DS4;
    return PAD_NONE;
}

/* the first Sony pad that opens; *kind its type */
static HANDLE find_pad(int *kind)
{
    GUID guid;
    void *set;
    gp_ifdata ifd;
    DWORD i;
    HANDLE found = INVALID_HANDLE_VALUE;
    pGetHidGuid(&guid);
    set = pGetClassDevs(&guid, NULL, NULL, 0x12 /* DIGCF_PRESENT | DIGCF_DEVICEINTERFACE */);
    if (set == INVALID_HANDLE_VALUE)
        return found;
    for (i = 0; found == INVALID_HANDLE_VALUE; i++) {
        char buf[1024];
        gp_ifdetail *det = (gp_ifdetail *)buf;
        gp_hidattr attr;
        HANDLE h;
        ifd.cbSize = sizeof ifd;
        if (!pEnumInterfaces(set, NULL, &guid, i, &ifd))
            break;
        det->cbSize = 5; /* sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A) on x86 */
        if (!pGetDetail(set, &ifd, det, sizeof buf, NULL, NULL))
            continue;
        /* no access: enough for the ids, and harmless for keyboards and mice the system holds */
        h = CreateFileA(det->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        attr.Size = sizeof attr;
        *kind = pGetAttributes(h, &attr) ? pad_kind(attr.VendorID, attr.ProductID) : PAD_NONE;
        CloseHandle(h);
        if (*kind == PAD_NONE)
            continue;
        found = CreateFileA(det->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, 0, NULL);
        if (found == INVALID_HANDLE_VALUE) /* another program holds write access: reading is enough over USB */
            found = CreateFileA(det->DevicePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL);
        if (found != INVALID_HANDLE_VALUE) {
            EnterCriticalSection(&g_cs);
            lstrcpynA(g_path, det->DevicePath, sizeof g_path);
            LeaveCriticalSection(&g_cs);
        }
    }
    pDestroyList(set);
    return found;
}

static SHORT axis(BYTE v, int flip)
{
    int s = ((int)v - 128) * 258;
    if (flip)
        s = -s;
    return (SHORT)(s > 32767 ? 32767 : s < -32767 ? -32767 : s);
}

static WORD buttons(BYTE b0, BYTE b1, BYTE b2)
{
    static const WORD hat[8] = {0x1, 0x1 | 0x8, 0x8, 0x2 | 0x8, 0x2, 0x2 | 0x4, 0x4, 0x1 | 0x4};
    WORD w = (b0 & 0x0F) < 8 ? hat[b0 & 0x0F] : 0;
    if (b0 & 0x10) w |= 0x4000; /* square -> X */
    if (b0 & 0x20) w |= 0x1000; /* cross -> A */
    if (b0 & 0x40) w |= 0x2000; /* circle -> B */
    if (b0 & 0x80) w |= 0x8000; /* triangle -> Y */
    if (b1 & 0x01) w |= 0x0100; /* L1 */
    if (b1 & 0x02) w |= 0x0200; /* R1 */
    if (b1 & 0x10) w |= 0x0020; /* create / share -> back */
    if (b1 & 0x20) w |= 0x0010; /* options -> start */
    if (b1 & 0x40) w |= 0x0040; /* L3 */
    if (b1 & 0x80) w |= 0x0080; /* R3 */
    if (b2 & 0x02) w |= 0x0020; /* touchpad click -> back (scoreboard, as on PlayStation) */
    return w;
}

/* one input report -> st; 0 = not a report we read; *short_bt = a Bluetooth short-mode report */
static int decode(int kind, const BYTE *r, DWORD n, gp_xstate *st, int *short_bt)
{
    DWORD b;
    *short_bt = 0;
    if (n < 10)
        return 0;
    if (r[0] == 0x01 && n < 64) { /* Bluetooth short mode: not read, only switched to full reports */
        *short_bt = 1;
        return 0;
    }
    if (kind == PAD_DUALSENSE) {
        if (r[0] == 0x01 && n >= 64)
            b = 1;
        else if (r[0] == 0x31 && n >= 78)
            b = 2;
        else
            return 0;
        st->lx = axis(r[b], 0), st->ly = axis(r[b + 1], 1), st->rx = axis(r[b + 2], 0), st->ry = axis(r[b + 3], 1);
        st->lt = r[b + 4], st->rt = r[b + 5];
        st->buttons = buttons(r[b + 7], r[b + 8], r[b + 9]);
        return 1;
    }
    if (r[0] == 0x01 && n >= 64)
        b = 1;
    else if (r[0] == 0x11 && n >= 78)
        b = 3;
    else
        return 0;
    st->lx = axis(r[b], 0), st->ly = axis(r[b + 1], 1), st->rx = axis(r[b + 2], 0), st->ry = axis(r[b + 3], 1);
    st->buttons = buttons(r[b + 4], r[b + 5], r[b + 6]);
    st->lt = r[b + 7], st->rt = r[b + 8];
    return 1;
}

static DWORD WINAPI hid_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        int kind = PAD_NONE, asked_full = 0, ok_reports = 0;
        HANDLE h = find_pad(&kind);
        if (h == INVALID_HANDLE_VALUE) {
            Sleep(2000);
            continue;
        }
        g_name = kind == PAD_DUALSENSE ? "DualSense" : "DualShock 4";
        if (kind == PAD_DUALSENSE) {
            /* firmware info (feature 0x20): from update 0x0215 the rumble emulation is switched on by valid_flag2
             * bit 2 instead of valid_flag0 bit 0 (Linux hid-playstation, use_vibration_v2) */
            BYTE f[64];
            memset(f, 0, sizeof f);
            f[0] = 0x20;
            InterlockedExchange(&g_ds_v2, pGetFeature(h, f, sizeof f) && (f[44] | f[45] << 8) >= 0x0215);
        }
        InterlockedExchange(&g_pad_kind, kind);
        for (;;) {
            BYTE r[128];
            DWORD n = 0;
            gp_xstate st;
            int short_bt;
            if (!ReadFile(h, r, sizeof r, &n, NULL))
                break;
            memset(&st, 0, sizeof st);
            if (!decode(kind, r, n, &st, &short_bt)) {
                if (short_bt && !asked_full) {
                    /* calibration feature report: the pad switches to full Bluetooth reports */
                    BYTE f[64];
                    asked_full = 1;
                    memset(f, 0, sizeof f);
                    f[0] = 0x05;
                    if (!pGetFeature(h, f, 41)) {
                        memset(f, 0, sizeof f);
                        f[0] = 0x05;
                        if (!pGetFeature(h, f, sizeof f))
                            out(BRAND_LOG_PREFIX "%s over Bluetooth did not switch to full reports (another program may hold "
                                "it); try USB\n", g_name);
                    }
                }
                continue;
            }
            EnterCriticalSection(&g_cs);
            st.packet = g_state.packet + 1;
            g_state = st;
            LeaveCriticalSection(&g_cs);
            if (!ok_reports++) {
                InterlockedExchange(&g_pad_bt, r[0] == 0x31 || r[0] == 0x11);
                InterlockedIncrement(&g_pad_gen);
                InterlockedExchange(&g_connected, 1);
                if (g_rumble_wake)
                    SetEvent(g_rumble_wake);
                out(BRAND_LOG_PREFIX "%s connected (%s)\n", g_name,
                    r[0] == 0x31 || r[0] == 0x11 ? "Bluetooth" : "USB");
            }
        }
        CloseHandle(h);
        InterlockedExchange(&g_pad_kind, PAD_NONE);
        if (InterlockedExchange(&g_connected, 0))
            out(BRAND_LOG_PREFIX "%s disconnected\n", g_name);
        if (g_rumble_wake)
            SetEvent(g_rumble_wake); /* the writer drops its handle */
        Sleep(500);
    }
}

/* ---- rumble: output reports ----
 * Layouts as in Linux drivers/hid/hid-playstation.c (GPL-2.0, read for the format only):
 *   DualSense  USB 0x02, Bluetooth 0x31 (+1 seq_tag, +2 tag 0x10, CRC32 at 74). Common part from byte 1 (USB) / 3
 *              (BT): +0 valid_flag0 (0x01 compatible vibration, 0x02 haptics select), +1 valid_flag1 (0: lights left
 *              alone), +2 right motor (light), +3 left motor (heavy), +38 valid_flag2 (0x04 vibration v2).
 *   DualShock4 USB 0x05, Bluetooth 0x11 (+1 hw_control 0xC0, CRC32 at 74). Common part from byte 1 / 3:
 *              +0 valid_flag0 (0x01 motors), +3 right motor (light), +4 left motor (heavy).
 * Bluetooth CRC32 (zlib's) runs over the byte 0xA2 and the first 74 report bytes. A report shorter than the device's
 * output length is padded with zeros. The writer has its own handle, so a write never waits behind the reader's
 * blocking ReadFile, and it writes only when the wanted value changes (plus a refresh every 250 ms while on). */
static DWORD crc32_bytes(DWORD crc, const BYTE *p, DWORD n)
{
    DWORD i;
    int k;
    crc = ~crc;
    for (i = 0; i < n; i++) {
        crc ^= p[i];
        for (k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

/* -> bytes to write (0 = no report for this pad) */
static DWORD build_rumble(BYTE *rep, DWORD cap, int kind, int bt, BYTE heavy, BYTE light)
{
    static BYTE seq;
    DWORD len = bt ? 78 : kind == PAD_DUALSENSE ? 48 : 32, c = bt ? 3 : 1;
    if (cap < len)
        return 0;
    memset(rep, 0, cap);
    if (kind == PAD_DUALSENSE) {
        rep[0] = bt ? 0x31 : 0x02;
        if (bt) {
            rep[1] = (BYTE)(seq << 4);
            seq = (BYTE)((seq + 1) & 15);
            rep[2] = 0x10;
        }
        rep[c] = (BYTE)(g_ds_v2 ? 0x02 : 0x03);
        if (g_ds_v2)
            rep[c + 38] = 0x04;
        rep[c + 2] = light;
        rep[c + 3] = heavy;
    } else if (kind == PAD_DS4) {
        rep[0] = bt ? 0x11 : 0x05;
        if (bt)
            rep[1] = 0xC0;
        rep[c] = 0x01;
        rep[c + 3] = light;
        rep[c + 4] = heavy;
    } else
        return 0;
    if (bt) {
        BYTE seed = 0xA2;
        DWORD crc = crc32_bytes(crc32_bytes(0, &seed, 1), rep, 74);
        rep[74] = (BYTE)crc, rep[75] = (BYTE)(crc >> 8), rep[76] = (BYTE)(crc >> 16), rep[77] = (BYTE)(crc >> 24);
    }
    return len;
}

/* the device's output report length (HidP_GetCaps), 0 when unknown */
static DWORD output_length(HANDLE h)
{
    void *pp = NULL;
    USHORT caps[32]; /* HIDP_CAPS: Usage, UsagePage, InputReportByteLength, OutputReportByteLength, ... (64 bytes) */
    DWORD n = 0;
    if (!pGetPreparsed || !pFreePreparsed || !pGetCaps || !pGetPreparsed(h, &pp))
        return 0;
    memset(caps, 0, sizeof caps);
    if (pGetCaps(pp, caps) == 0x00110000 /* HIDP_STATUS_SUCCESS */)
        n = caps[3];
    pFreePreparsed(pp);
    return n;
}

static DWORD WINAPI rumble_thread(LPVOID unused)
{
    HANDLE w = INVALID_HANDLE_VALUE;
    LONG gen = -1, sent = -1;
    DWORD cap = 0, last = 0, fails = 0;
    BYTE rep[1024];
    (void)unused;
    for (;;) {
        LONG want = g_rumble, kind = g_pad_kind;
        DWORD now;
        WaitForSingleObject(g_rumble_wake, want ? 250 : 1000);
        want = g_rumble, kind = g_pad_kind;
        if (!g_connected || kind == PAD_NONE || gen != g_pad_gen) {
            if (w != INVALID_HANDLE_VALUE)
                CloseHandle(w);
            w = INVALID_HANDLE_VALUE;
            sent = -1;
            if (!g_connected || kind == PAD_NONE)
                continue;
        }
        if (w == INVALID_HANDLE_VALUE) {
            char path[1024];
            gen = g_pad_gen;
            EnterCriticalSection(&g_cs);
            lstrcpynA(path, g_path, sizeof path);
            LeaveCriticalSection(&g_cs);
            w = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (w == INVALID_HANDLE_VALUE) {
                if (!fails++)
                    out(BRAND_LOG_PREFIX "%s rumble: the pad cannot be written to (another program holds it?)\n", g_name);
                continue;
            }
            cap = output_length(w);
            if (!cap)
                cap = g_pad_bt ? 78 : kind == PAD_DUALSENSE ? 48 : 32;
            if (cap > sizeof rep)
                cap = sizeof rep;
            fails = 0;
        }
        now = GetTickCount();
        if (want != sent || (want && now - last >= 250)) {
            DWORD len = build_rumble(rep, cap, kind, g_pad_bt, (BYTE)(want >> 8), (BYTE)want), done = 0;
            if (!len)
                continue;
            if (len < cap)
                len = cap; /* the device takes reports of its own length */
            if (WriteFile(w, rep, len, &done, NULL)) {
                sent = want;
                last = now;
            } else {
                if (!fails++)
                    out(BRAND_LOG_PREFIX "%s rumble: write failed (%lu, %lu bytes)\n", g_name, GetLastError(), len);
                CloseHandle(w);
                w = INVALID_HANDLE_VALUE;
                Sleep(500);
            }
        }
    }
}

/* any thread: the motors a PlayStation pad should run, 0..255 each */
void gamepad_hid_rumble(int heavy, int light)
{
    LONG v = (LONG)((heavy < 0 ? 0 : heavy > 255 ? 255 : heavy) << 8 | (light < 0 ? 0 : light > 255 ? 255 : light));
    if (!g_started || !g_rumble_wake)
        return;
    if (InterlockedExchange(&g_rumble, v) != v)
        SetEvent(g_rumble_wake);
}

void gamepad_hid_start(void)
{
    if (g_started)
        return;
    g_started = 1;
    InitializeCriticalSection(&g_cs);
    if (!load_api()) {
        out(BRAND_LOG_PREFIX "hid.dll / setupapi.dll not usable; PlayStation controllers need DS4Windows\n");
        return;
    }
    g_rumble_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    CreateThread(NULL, 0, hid_thread, NULL, 0, NULL);
    if (g_rumble_wake)
        CreateThread(NULL, 0, rumble_thread, NULL, 0, NULL);
}

int gamepad_hid_get(gp_xstate *st, const char **name)
{
    if (!g_started || !g_connected)
        return 0;
    EnterCriticalSection(&g_cs);
    *st = g_state;
    LeaveCriticalSection(&g_cs);
    if (name)
        *name = g_name;
    return 1;
}
