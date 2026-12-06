/* ---- 3.19 client-side voice chat (OOB "v" + Win32 waveIn/waveOut + IMA-ADPCM) ----
 *
 * Wire format (verified against r1xo-server sv_main.c:6801, sv_voice_mp.cpp:5-117,
 * and retail 3.19.26.22 cod319_1649370_unpacked.exe Netchan_Setup 0x674200,
 * NET_GetPacket 0x621E50, DW_SendPacket 0x622040):
 *
 *   Client -> Server (OOB UDP via direct_connect_send_raw -> DW_SendPacket / direct g_sock):
 *     [0..3]  0xFF 0xFF 0xFF 0xFF
 *     [4..5]  'v' 0x00
 *     [6..7]  uint16_t LE qport (0 on 3.19: Netchan_Setup 0x674200 has no qport field;
 *             r1xo-server SV_ReadPackets matches full IP:port under CODOL_DtlsQa or qport=0)
 *     [8]     uint8_t  packetCount (1..VOICE_MAX_TX_BATCH)
 *     repeat packetCount times:
 *             uint8_t  dataSize (1..255; 164 for r1xo IMA-ADPCM 16 kHz 20 ms)
 *             uint8_t  data[dataSize]
 *
 *   Server -> Client (OOB UDP intercepted in direct_connect.c recv_hook):
 *     [0..3]  0xFF 0xFF 0xFF 0xFF
 *     [4..5]  'v' 0x00
 *     [6]     uint8_t  packetCount (1..40)
 *     repeat packetCount times:
 *             uint8_t  talker (client slot 0..63)
 *             uint8_t  dataSize (1..255)
 *             uint8_t  data[dataSize]
 *
 * Codec: 16 kHz mono 16-bit PCM, 20 ms (320 samples) -> 164-byte self-contained IMA-ADPCM frame:
 *   [0..1]  int16_t LE sample[0] (initial predictor; every packet is independently decodable)
 *   [2]     uint8_t    step_index (0..88)
 *   [3]     uint8_t    0x40 | (seq & 0x3F)  (magic v1 + 6-bit sequence)
 *   [4..163]           319 x 4-bit ADPCM nibbles (low nibble first)
 *   Single-frame wire size = 174 bytes (8.7 KB/s while talking, 0 B/s when idle).
 *
 * Thread affinity:
 *   - Main thread: voice_frame() (dvars, PTT/connstate, netchan read, TX send via direct_connect_send_raw, HUD)
 *                  and voice_on_packet_in() (called from recv_hook; decodes into per-talker jitter rings).
 *   - Voice worker thread: exclusively owns HWAVEIN and HWAVEOUT (CALLBACK_EVENT), capture encode, playback mix.
 *   - Zero heap allocations on any per-packet or per-frame audio path.
 */
#include "voice.h"

#ifndef VOICE_STANDALONE
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include <mmsystem.h>
#include <math.h>
#include <ctype.h>
#pragma comment(lib, "winmm.lib")
#else
#include <string.h>
#endif

/* ---- IMA-ADPCM tables (standard DVI/IMA) ---- */

static const int16_t g_ima_step_table[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static const int8_t g_ima_index_table[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

static int clamp_int(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void voice_adpcm_encode_frame(const int16_t pcm[VOICE_FRAME_SAMPLES], uint8_t seq,
                              uint8_t *step_idx_inout, uint8_t out[VOICE_FRAME_BYTES])
{
    int pred = pcm[0];
    int idx = step_idx_inout ? clamp_int((int)*step_idx_inout, 0, 88) : 0;
    unsigned i;

    out[0] = (uint8_t)(pred & 0xFF);
    out[1] = (uint8_t)((pred >> 8) & 0xFF);
    out[2] = (uint8_t)idx;
    out[3] = (uint8_t)(VOICE_CODEC_MAGIC_V1 | (seq & VOICE_SEQ_MASK));
    memset(out + VOICE_HEADER_BYTES, 0, VOICE_ADPCM_BYTES);

    for (i = 1; i < VOICE_FRAME_SAMPLES; ++i) {
        int step = g_ima_step_table[idx];
        int diff = (int)pcm[i] - pred;
        int code = 0;
        int delta;
        unsigned nib_idx = i - 1u;

        if (diff < 0) {
            code = 8;
            diff = -diff;
        }
        delta = step >> 3;
        if (diff >= step) {
            code |= 4;
            diff -= step;
            delta += step;
        }
        step >>= 1;
        if (diff >= step) {
            code |= 2;
            diff -= step;
            delta += step;
        }
        step >>= 1;
        if (diff >= step) {
            code |= 1;
            delta += step;
        }
        if (code & 8)
            pred -= delta;
        else
            pred += delta;
        pred = clamp_int(pred, -32768, 32767);
        idx = clamp_int(idx + g_ima_index_table[code], 0, 88);

        if ((nib_idx & 1u) == 0u)
            out[VOICE_HEADER_BYTES + (nib_idx >> 1)] = (uint8_t)(code & 0x0F);
        else
            out[VOICE_HEADER_BYTES + (nib_idx >> 1)] |= (uint8_t)((code & 0x0F) << 4);
    }

    if (step_idx_inout)
        *step_idx_inout = (uint8_t)idx;
}

int voice_adpcm_decode_frame(const uint8_t in[VOICE_FRAME_BYTES], size_t in_len,
                             int16_t pcm[VOICE_FRAME_SAMPLES], uint8_t *seq_out)
{
    int pred;
    int idx;
    unsigned i;

    if (!in || !pcm || in_len != VOICE_FRAME_BYTES)
        return 0;
    if ((in[3] & VOICE_CODEC_MAGIC_MASK) != VOICE_CODEC_MAGIC_V1)
        return 0;
    if (in[2] > 88u)
        return 0;

    pred = (int16_t)((uint16_t)in[0] | ((uint16_t)in[1] << 8));
    idx = (int)in[2];
    if (seq_out)
        *seq_out = (uint8_t)(in[3] & VOICE_SEQ_MASK);

    pcm[0] = (int16_t)pred;
    for (i = 1; i < VOICE_FRAME_SAMPLES; ++i) {
        unsigned nib_idx = i - 1u;
        uint8_t byte_val = in[VOICE_HEADER_BYTES + (nib_idx >> 1)];
        int code = ((nib_idx & 1u) == 0u) ? (byte_val & 0x0F) : ((byte_val >> 4) & 0x0F);
        int step = g_ima_step_table[idx];
        int delta = step >> 3;

        if (code & 4) delta += step;
        if (code & 2) delta += step >> 1;
        if (code & 1) delta += step >> 2;
        if (code & 8)
            pred -= delta;
        else
            pred += delta;
        pred = clamp_int(pred, -32768, 32767);
        idx = clamp_int(idx + g_ima_index_table[code], 0, 88);
        pcm[i] = (int16_t)pred;
    }
    return 1;
}

size_t voice_build_tx_packet(uint16_t qport, const uint8_t *const *frames,
                             const uint8_t *lens, int count,
                             uint8_t *out, size_t cap)
{
    size_t pos = 0;
    int i;

    if (!frames || !lens || !out || count <= 0 || count > (int)VOICE_MAX_TX_BATCH)
        return 0;
    if (cap < 9u)
        return 0;

    out[pos++] = 0xFFu;
    out[pos++] = 0xFFu;
    out[pos++] = 0xFFu;
    out[pos++] = 0xFFu;
    out[pos++] = (uint8_t)'v';
    out[pos++] = 0x00u;
    out[pos++] = (uint8_t)(qport & 0xFFu);
    out[pos++] = (uint8_t)((qport >> 8) & 0xFFu);
    out[pos++] = (uint8_t)count;

    for (i = 0; i < count; ++i) {
        uint8_t flen = lens[i];
        if (!frames[i] || flen == 0u)
            return 0;
        if (pos + 1u + (size_t)flen > cap)
            return 0;
        out[pos++] = flen;
        memcpy(out + pos, frames[i], flen);
        pos += flen;
    }
    return pos;
}

int voice_parse_rx_packet(const uint8_t *payload, size_t len, voice_rx_frame_cb cb, void *ctx)
{
    uint8_t count;
    size_t pos = 0;
    int i;

    if (!payload || len < 1u)
        return -1;
    count = payload[pos++];
    if (count == 0u || count > VOICE_MAX_RX_PACKETS)
        return -1;

    for (i = 0; i < (int)count; ++i) {
        uint8_t talker;
        uint8_t data_size;
        if (pos + 2u > len)
            return -1;
        talker = payload[pos++];
        data_size = payload[pos++];
        if (data_size == 0u || pos + (size_t)data_size > len)
            return -1;
        if (cb)
            cb(talker, payload + pos, data_size, ctx);
        pos += data_size;
    }
    return (int)count;
}

#ifndef VOICE_STANDALONE

/* ---- Retail 3.19.26.22 engine addresses (verified via IDA / REA) ---- */
#define VA319_CLIENT_STATE_XOR 0x331C0C8u  /* *(u32) ^ key = clientState (CL_ConnectionlessPacket_Dispatch 0x5C13A0) */
#define CLIENT_STATE_KEY_319   0xD362501Fu
#define NETCHAN_OFFSET_319     1086032u    /* clientState + 1086032 = netchan (Netchan_Setup 0x674200) */
#define NETCHAN_REMOTE_319     0x10u       /* 6 x u32: type, ip(net), port(net), x, y, handle */
#define CONNSTATE_ACTIVE       10
#define DVAR_USERINFO_FLAG     0x02        /* IW DVAR_USERINFO */
#define DVAR_VAL_OFF           0x0C

typedef unsigned char *(__cdecl *reg_bool_fn)(const char *, char, int, const char *);
typedef unsigned char *(__cdecl *reg_int_fn)(const char *, int, int, int, int, const char *);
typedef unsigned char *(__cdecl *reg_float_fn)(const char *, float, float, float, int, const char *);
typedef const char *(__cdecl *draw_text_fn)(const char *, int, int, float, float, float, float, float, int, int);

/* ---- Ring buffers & audio constants (zero per-packet heap allocation) ---- */
#define VOICE_CAP_BUFS         4u
#define VOICE_PLAY_BUFS        6u
#define VOICE_TX_SLOTS         8u
#define VOICE_JITTER_SLOTS     8u          /* 160 ms per talker */
#define VOICE_TALK_HOLD_MS     350u        /* HUD talker indicator hold */
#define VOICE_VAD_HANG_FRAMES  15u         /* 300 ms VAD hangover */

struct voice_tx_ring {
    uint8_t frames[VOICE_TX_SLOTS][VOICE_FRAME_BYTES];
    uint8_t lens[VOICE_TX_SLOTS];
    uint32_t head;
    uint32_t tail;
};

struct voice_talker_ring {
    int16_t pcm[VOICE_JITTER_SLOTS][VOICE_FRAME_SAMPLES];
    uint32_t head;
    uint32_t tail;
    DWORD last_rx_ms;
};

static SRWLOCK g_tx_lock = SRWLOCK_INIT;
static SRWLOCK g_rx_lock = SRWLOCK_INIT;
static struct voice_tx_ring g_tx;
static struct voice_talker_ring g_talkers[VOICE_MAX_TALKERS];
static uint8_t g_player_muted[VOICE_MAX_TALKERS];

/* ---- Settings (synced between r1xo.ini, dvars, and console commands) ---- */
/* Off by default while voice chat is introduced as an experimental/untested feature
 * (opt in with voice_enabled=1 in r1xo.ini, cx_voice on, or r1_voice 1). */
static volatile LONG g_enabled = 0;
static volatile LONG g_mode = 0;           /* 0 = PTT, 1 = VAD */
static volatile LONG g_mute_self = 0;
static volatile LONG g_loopback = 0;
static volatile LONG g_ptt_cmd_down = 0;   /* +talk / -talk */
static volatile LONG g_ptt_active = 0;     /* effective PTT state (main thread -> worker) */
static volatile LONG g_in_match = 0;       /* connstate == 10 */
static volatile LONG g_tx_active_ui = 0;   /* worker -> HUD: currently transmitting */
static volatile LONG g_stop_worker = 0;
static volatile LONG g_started = 0;

static float g_volume = 1.0f;
static float g_mic_gain = 1.0f;
static float g_vad_thresh = 0.02f;
static int g_ptt_vk = 'Z';
static char g_ptt_name[16] = "z";

/* Dvar pointers (registered on main thread) */
static int g_dvars_ready = 0;
static unsigned char *g_dv_cl_voice;
static unsigned char *g_dv_enable;
static unsigned char *g_dv_vol;
static unsigned char *g_dv_gain;
static unsigned char *g_dv_mode;
static unsigned char *g_dv_vad;
static unsigned char *g_dv_mute;
static unsigned char *g_dv_loopback;

/* Last saved values to detect dvar edits from console/DevGui */
static int g_saved_enable = 0, g_saved_mode = 0, g_saved_mute = 0;
static float g_saved_vol = 1.0f, g_saved_gain = 1.0f, g_saved_vad = 0.02f;

/* Stats */
static volatile LONG g_stat_tx_pkts;
static volatile LONG g_stat_tx_frames;
static volatile LONG g_stat_rx_pkts;
static volatile LONG g_stat_rx_frames;
static volatile LONG g_stat_rx_bad;
static volatile LONG g_stat_tx_fail;

/* Worker thread & events */
static HANDLE g_worker_thread;
static HANDLE g_wake_event;
static HANDLE g_in_event;
static HANDLE g_out_event;

/* Static WinMM buffers (exclusively touched by voice_worker) */
static WAVEHDR g_cap_hdr[VOICE_CAP_BUFS];
static int16_t g_cap_pcm[VOICE_CAP_BUFS][VOICE_FRAME_SAMPLES];
static WAVEHDR g_play_hdr[VOICE_PLAY_BUFS];
static int16_t g_play_pcm[VOICE_PLAY_BUFS][VOICE_FRAME_SAMPLES];

static int is_319(void)
{
    return g_engine && g_engine->build == BUILD_RETAIL_319;
}

static float clamp_f(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int parse_ptt_key(const char *name)
{
    if (!name || !name[0])
        return -1;
    if (!name[1]) {
        char c = (char)tolower((unsigned char)name[0]);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            return toupper((unsigned char)c);
    }
    if (!_stricmp(name, "mouse4") || !_stricmp(name, "xbutton1")) return VK_XBUTTON1;
    if (!_stricmp(name, "mouse5") || !_stricmp(name, "xbutton2")) return VK_XBUTTON2;
    if (!_stricmp(name, "mouse3") || !_stricmp(name, "mbutton"))  return VK_MBUTTON;
    if (!_stricmp(name, "capslock") || !_stricmp(name, "caps"))   return VK_CAPITAL;
    if (!_stricmp(name, "alt") || !_stricmp(name, "lalt"))        return VK_LMENU;
    if (!_stricmp(name, "ralt"))                                  return VK_RMENU;
    if (!_stricmp(name, "ctrl") || !_stricmp(name, "lctrl"))      return VK_LCONTROL;
    if (!_stricmp(name, "tab"))                                   return VK_TAB;
    if (!_stricmp(name, "f1"))  return VK_F1;
    if (!_stricmp(name, "f2"))  return VK_F2;
    if (!_stricmp(name, "f3"))  return VK_F3;
    if (!_stricmp(name, "f4"))  return VK_F4;
    if (!_stricmp(name, "f5"))  return VK_F5;
    if (!_stricmp(name, "f6"))  return VK_F6;
    if (!_stricmp(name, "f7"))  return VK_F7;
    if (!_stricmp(name, "f8"))  return VK_F8;
    if (!_stricmp(name, "f9"))  return VK_F9;
    if (!_stricmp(name, "f10")) return VK_F10;
    if (!_stricmp(name, "f11")) return VK_F11;
    if (!_stricmp(name, "f12")) return VK_F12;
    if (!_stricmp(name, "none") || !_stricmp(name, "off"))        return 0;
    return -1;
}

static void save_int_ini(const char *key, int v)
{
    char buf[16];
    _snprintf(buf, sizeof buf, "%d", v);
    buf[sizeof buf - 1] = 0;
    ini_save(key, buf);
}

static void save_float_ini(const char *key, float v)
{
    char buf[32];
    _snprintf(buf, sizeof buf, "%.3f", (double)v);
    buf[sizeof buf - 1] = 0;
    ini_save(key, buf);
}

/* ---- Safe netchan remoteAddress read (main thread only) ---- */

static int read_netchan_remote_319(unsigned na_out[6])
{
    unsigned state = 0;
    unsigned netchan;
    int ok = 0;

    __try {
        state = *(volatile unsigned *)A(VA319_CLIENT_STATE_XOR) ^ CLIENT_STATE_KEY_319;
        if (state > 0x10000u) {
            netchan = state + NETCHAN_OFFSET_319;
            memcpy(na_out, (const void *)(uintptr_t)(netchan + NETCHAN_REMOTE_319), 6u * sizeof(unsigned));
            if ((na_out[0] == 4u && na_out[1] != 0u && (na_out[2] & 0xFFFFu) != 0u) || na_out[0] == 2u)
                ok = 1;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = 0;
    }
    return ok;
}

/* ---- TX / RX ring helpers ---- */

static void tx_ring_push(const uint8_t frame[VOICE_FRAME_BYTES])
{
    AcquireSRWLockExclusive(&g_tx_lock);
    if (g_tx.head - g_tx.tail >= VOICE_TX_SLOTS)
        g_tx.tail++; /* drop oldest to bound latency */
    memcpy(g_tx.frames[g_tx.head % VOICE_TX_SLOTS], frame, VOICE_FRAME_BYTES);
    g_tx.lens[g_tx.head % VOICE_TX_SLOTS] = (uint8_t)VOICE_FRAME_BYTES;
    g_tx.head++;
    ReleaseSRWLockExclusive(&g_tx_lock);
}

static void rx_ring_push(uint8_t talker, const int16_t pcm[VOICE_FRAME_SAMPLES], DWORD now)
{
    struct voice_talker_ring *tr;
    if (talker >= VOICE_MAX_TALKERS)
        return;
    tr = &g_talkers[talker];
    AcquireSRWLockExclusive(&g_rx_lock);
    if (tr->head - tr->tail >= VOICE_JITTER_SLOTS)
        tr->tail++; /* drop oldest to keep jitter bounded */
    memcpy(tr->pcm[tr->head % VOICE_JITTER_SLOTS], pcm, VOICE_FRAME_SAMPLES * sizeof(int16_t));
    tr->head++;
    tr->last_rx_ms = now;
    ReleaseSRWLockExclusive(&g_rx_lock);
    if (g_wake_event)
        SetEvent(g_wake_event);
}

static void rx_on_subpacket(uint8_t talker, const uint8_t *data, uint8_t len, void *ctx)
{
    int16_t pcm[VOICE_FRAME_SAMPLES];
    DWORD now = *(const DWORD *)ctx;

    if (talker >= VOICE_MAX_TALKERS)
        return;
    if (g_player_muted[talker])
        return;
    if (!voice_adpcm_decode_frame(data, (size_t)len, pcm, NULL)) {
        InterlockedIncrement(&g_stat_rx_bad);
        return;
    }
    InterlockedIncrement(&g_stat_rx_frames);
    rx_ring_push(talker, pcm, now);
}

/* Called from direct_connect.c recv_hook (main thread) on incoming "\xff\xff\xff\xffv\0" */
void voice_on_packet_in(const unsigned *from_na, const unsigned char *payload, int len)
{
    DWORD now;
    int n;
    (void)from_na;

    if (!is_319() || !InterlockedCompareExchange(&g_enabled, 0, 0))
        return;
    if (!payload || len <= 0) {
        InterlockedIncrement(&g_stat_rx_bad);
        return;
    }
    now = GetTickCount();
    n = voice_parse_rx_packet(payload, (size_t)len, rx_on_subpacket, &now);
    if (n < 0)
        InterlockedIncrement(&g_stat_rx_bad);
    else
        InterlockedIncrement(&g_stat_rx_pkts);
}

/* ---- Win32 waveIn / waveOut worker thread ---- */

static void fill_pcm_format(WAVEFORMATEX *wfx)
{
    memset(wfx, 0, sizeof *wfx);
    wfx->wFormatTag = WAVE_FORMAT_PCM;
    wfx->nChannels = 1;
    wfx->nSamplesPerSec = VOICE_SAMPLE_RATE;
    wfx->wBitsPerSample = 16;
    wfx->nBlockAlign = 2;
    wfx->nAvgBytesPerSec = VOICE_SAMPLE_RATE * 2u;
}

static void close_wave_in(HWAVEIN *phwi)
{
    unsigned i;
    if (!*phwi)
        return;
    waveInReset(*phwi);
    for (i = 0; i < VOICE_CAP_BUFS; ++i) {
        if (g_cap_hdr[i].dwFlags & WHDR_PREPARED)
            waveInUnprepareHeader(*phwi, &g_cap_hdr[i], sizeof g_cap_hdr[i]);
    }
    waveInClose(*phwi);
    *phwi = NULL;
    InterlockedExchange(&g_tx_active_ui, 0);
}

static int open_wave_in(HWAVEIN *phwi)
{
    WAVEFORMATEX wfx;
    unsigned i;
    if (*phwi)
        return 1;
    fill_pcm_format(&wfx);
    if (waveInOpen(phwi, WAVE_MAPPER, &wfx, (DWORD_PTR)g_in_event, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        *phwi = NULL;
        return 0;
    }
    for (i = 0; i < VOICE_CAP_BUFS; ++i) {
        memset(&g_cap_hdr[i], 0, sizeof g_cap_hdr[i]);
        g_cap_hdr[i].lpData = (LPSTR)g_cap_pcm[i];
        g_cap_hdr[i].dwBufferLength = VOICE_FRAME_SAMPLES * sizeof(int16_t);
        waveInPrepareHeader(*phwi, &g_cap_hdr[i], sizeof g_cap_hdr[i]);
        waveInAddBuffer(*phwi, &g_cap_hdr[i], sizeof g_cap_hdr[i]);
    }
    if (waveInStart(*phwi) != MMSYSERR_NOERROR) {
        close_wave_in(phwi);
        return 0;
    }
    return 1;
}

static void close_wave_out(HWAVEOUT *phwo)
{
    unsigned i;
    if (!*phwo)
        return;
    waveOutReset(*phwo);
    for (i = 0; i < VOICE_PLAY_BUFS; ++i) {
        if (g_play_hdr[i].dwFlags & WHDR_PREPARED)
            waveOutUnprepareHeader(*phwo, &g_play_hdr[i], sizeof g_play_hdr[i]);
    }
    waveOutClose(*phwo);
    *phwo = NULL;
}

static int open_wave_out(HWAVEOUT *phwo)
{
    WAVEFORMATEX wfx;
    unsigned i;
    if (*phwo)
        return 1;
    fill_pcm_format(&wfx);
    if (waveOutOpen(phwo, WAVE_MAPPER, &wfx, (DWORD_PTR)g_out_event, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        *phwo = NULL;
        return 0;
    }
    for (i = 0; i < VOICE_PLAY_BUFS; ++i) {
        memset(&g_play_hdr[i], 0, sizeof g_play_hdr[i]);
        g_play_hdr[i].lpData = (LPSTR)g_play_pcm[i];
        g_play_hdr[i].dwBufferLength = VOICE_FRAME_SAMPLES * sizeof(int16_t);
        waveOutPrepareHeader(*phwo, &g_play_hdr[i], sizeof g_play_hdr[i]);
        g_play_hdr[i].dwFlags |= WHDR_DONE; /* mark free for initial submission */
    }
    return 1;
}

/* Mix one 20 ms frame across all active talkers. Returns 1 if any talker contributed audio. */
static int mix_playback_frame(int16_t out_pcm[VOICE_FRAME_SAMPLES], float vol)
{
    int32_t acc[VOICE_FRAME_SAMPLES];
    int active = 0;
    unsigned t, s;

    memset(acc, 0, sizeof acc);
    AcquireSRWLockExclusive(&g_rx_lock);
    for (t = 0; t < VOICE_MAX_TALKERS; ++t) {
        struct voice_talker_ring *tr = &g_talkers[t];
        if (tr->head != tr->tail) {
            const int16_t *src = tr->pcm[tr->tail % VOICE_JITTER_SLOTS];
            tr->tail++;
            for (s = 0; s < VOICE_FRAME_SAMPLES; ++s)
                acc[s] += (int32_t)src[s];
            active++;
        }
    }
    ReleaseSRWLockExclusive(&g_rx_lock);

    if (!active)
        return 0;

    for (s = 0; s < VOICE_FRAME_SAMPLES; ++s) {
        int v = (int)((float)acc[s] * vol);
        out_pcm[s] = (int16_t)clamp_int(v, -32768, 32767);
    }
    return 1;
}

static DWORD WINAPI voice_worker(LPVOID unused)
{
    HWAVEIN hwi = NULL;
    HWAVEOUT hwo = NULL;
    HANDLE waits[3];
    uint8_t adpcm_step = 0;
    uint8_t adpcm_seq = 0;
    unsigned vad_hang = 0;
    DWORD last_open_fail_in = 0;
    DWORD last_open_fail_out = 0;
    (void)unused;

    waits[0] = g_wake_event;
    waits[1] = g_in_event;
    waits[2] = g_out_event;

    while (!InterlockedCompareExchange(&g_stop_worker, 0, 0)) {
        int enabled = InterlockedCompareExchange(&g_enabled, 0, 0) != 0;
        int in_match = InterlockedCompareExchange(&g_in_match, 0, 0) != 0;
        int mute_self = InterlockedCompareExchange(&g_mute_self, 0, 0) != 0;
        int loopback = InterlockedCompareExchange(&g_loopback, 0, 0) != 0;
        int want_in = enabled && !mute_self && (in_match || loopback);
        int want_out = enabled && (in_match || loopback);
        DWORD now = GetTickCount();
        unsigned i;

        if (want_in && !hwi) {
            if (!last_open_fail_in || now - last_open_fail_in >= 5000u) {
                if (!open_wave_in(&hwi))
                    last_open_fail_in = now;
            }
        } else if (!want_in && hwi) {
            close_wave_in(&hwi);
            adpcm_step = 0;
            vad_hang = 0;
        }

        if (want_out && !hwo) {
            if (!last_open_fail_out || now - last_open_fail_out >= 5000u) {
                if (!open_wave_out(&hwo))
                    last_open_fail_out = now;
            }
        } else if (!want_out && hwo) {
            close_wave_out(&hwo);
        }

        /* Drain completed capture buffers */
        if (hwi) {
            int ptt = InterlockedCompareExchange(&g_ptt_active, 0, 0) != 0;
            int mode = (int)InterlockedCompareExchange(&g_mode, 0, 0);
            float gain = g_mic_gain;
            float vad_th = g_vad_thresh;

            for (i = 0; i < VOICE_CAP_BUFS; ++i) {
                if (g_cap_hdr[i].dwFlags & WHDR_DONE) {
                    int transmit = 0;
                    int16_t scaled[VOICE_FRAME_SAMPLES];
                    double sum_sq = 0.0;
                    unsigned s;

                    for (s = 0; s < VOICE_FRAME_SAMPLES; ++s) {
                        int v = (int)((float)g_cap_pcm[i][s] * gain);
                        int16_t sv = (int16_t)clamp_int(v, -32768, 32767);
                        double nf = (double)sv / 32768.0;
                        scaled[s] = sv;
                        sum_sq += nf * nf;
                    }

                    if (mode == 0) {
                        transmit = ptt;
                    } else {
                        double rms = sqrt(sum_sq / (double)VOICE_FRAME_SAMPLES);
                        if (rms >= (double)vad_th) {
                            vad_hang = VOICE_VAD_HANG_FRAMES;
                            transmit = 1;
                        } else if (vad_hang > 0u) {
                            vad_hang--;
                            transmit = 1;
                        }
                    }

                    if (transmit) {
                        uint8_t enc[VOICE_FRAME_BYTES];
                        voice_adpcm_encode_frame(scaled, adpcm_seq++, &adpcm_step, enc);
                        if (in_match)
                            tx_ring_push(enc);
                        if (loopback) {
                            int16_t dec[VOICE_FRAME_SAMPLES];
                            if (voice_adpcm_decode_frame(enc, sizeof enc, dec, NULL))
                                rx_ring_push(0u, dec, now);
                        }
                        InterlockedExchange(&g_tx_active_ui, 1);
                    } else {
                        InterlockedExchange(&g_tx_active_ui, 0);
                    }

                    g_cap_hdr[i].dwFlags &= ~WHDR_DONE;
                    waveInAddBuffer(hwi, &g_cap_hdr[i], sizeof g_cap_hdr[i]);
                }
            }
        }

        /* Feed free playback buffers while talkers have audio queued */
        if (hwo) {
            float vol = g_volume;
            for (i = 0; i < VOICE_PLAY_BUFS; ++i) {
                if (g_play_hdr[i].dwFlags & WHDR_DONE) {
                    if (vol > 0.001f && mix_playback_frame(g_play_pcm[i], vol)) {
                        g_play_hdr[i].dwFlags &= ~WHDR_DONE;
                        waveOutWrite(hwo, &g_play_hdr[i], sizeof g_play_hdr[i]);
                    } else {
                        break;
                    }
                }
            }
        }

        WaitForMultipleObjects(3, waits, FALSE, 50);
    }

    close_wave_in(&hwi);
    close_wave_out(&hwo);
    return 0;
}

/* ---- Dvars & config ---- */

static void voice_load_config(void)
{
    char ini[MAX_PATH], buf[64];
    r1cfg_ini_path(ini, sizeof ini);
    ini[MAX_PATH - 1] = 0;

    g_enabled = r1cfg_int(ini, "voice_enabled", 0) ? 1 : 0;
    g_mode = r1cfg_int(ini, "voice_mode", 0) ? 1 : 0;
    g_mute_self = r1cfg_int(ini, "voice_mute", 0) ? 1 : 0;

    r1cfg_get(ini, "voice_volume", "1.0", buf, sizeof buf);
    g_volume = clamp_f((float)atof(buf), 0.0f, 2.0f);

    r1cfg_get(ini, "voice_mic_gain", "1.0", buf, sizeof buf);
    g_mic_gain = clamp_f((float)atof(buf), 0.0f, 4.0f);

    r1cfg_get(ini, "voice_vad_threshold", "0.02", buf, sizeof buf);
    g_vad_thresh = clamp_f((float)atof(buf), 0.001f, 0.5f);

    r1cfg_get(ini, "voice_ptt_key", "z", buf, sizeof buf);
    {
        int vk = parse_ptt_key(buf);
        if (vk >= 0) {
            g_ptt_vk = vk;
            _snprintf(g_ptt_name, sizeof g_ptt_name - 1, "%s", buf);
            g_ptt_name[sizeof g_ptt_name - 1] = 0;
        }
    }

    g_saved_enable = (int)g_enabled;
    g_saved_mode = (int)g_mode;
    g_saved_mute = (int)g_mute_self;
    g_saved_vol = g_volume;
    g_saved_gain = g_mic_gain;
    g_saved_vad = g_vad_thresh;
}

static void voice_register_dvars_319(void)
{
    reg_bool_fn reg_bool = (reg_bool_fn)A(EA319_DVAR_REGISTER_BOOL);
    reg_int_fn reg_int = (reg_int_fn)A(EA319_DVAR_REGISTER_INT);
    reg_float_fn reg_float = (reg_float_fn)A(EA319_DVAR_REGISTER_FLOAT);

    /* cl_voice (DVAR_USERINFO): tells r1xo-server SV_UserinfoChanged we want voice packets */
    g_dv_cl_voice = reg_bool("cl_voice", (char)(g_enabled ? 1 : 0), DVAR_USERINFO_FLAG,
                             "Receive voice chat from server");
    g_dv_enable = reg_int("r1_voice", (int)g_enabled, 0, 1, 0,
                          "Enable client-side voice chat (experimental/untested: 0 off, 1 on)");
    g_dv_vol = reg_float("r1_voiceVolume", g_volume, 0.0f, 2.0f, 0,
                         "Voice chat playback volume (0.0-2.0)");
    g_dv_gain = reg_float("r1_voiceMicGain", g_mic_gain, 0.0f, 4.0f, 0,
                          "Voice chat microphone gain (0.0-4.0)");
    g_dv_mode = reg_int("r1_voiceMode", (int)g_mode, 0, 1, 0,
                        "Voice transmit mode: 0 push-to-talk, 1 voice-activated (VAD)");
    g_dv_vad = reg_float("r1_voiceVadThreshold", g_vad_thresh, 0.001f, 0.5f, 0,
                         "Voice-activated mic RMS threshold (0.001-0.5)");
    g_dv_mute = reg_int("r1_voiceMute", (int)g_mute_self, 0, 1, 0,
                        "Mute own microphone (0 unmuted, 1 muted)");
    g_dv_loopback = reg_int("r1_voiceLoopback", 0, 0, 1, 0,
                            "Local voice loopback test (0 off, 1 on)");
    g_dvars_ready = 1;
}

static void voice_sync_dvars(void)
{
    int en, md, mu, lb;
    float vol, gain, vad;

    if (!g_dvars_ready)
        return;

    en = g_dv_enable ? (*(int *)(g_dv_enable + DVAR_VAL_OFF) ? 1 : 0) : (int)g_enabled;
    md = g_dv_mode ? (*(int *)(g_dv_mode + DVAR_VAL_OFF) ? 1 : 0) : (int)g_mode;
    mu = g_dv_mute ? (*(int *)(g_dv_mute + DVAR_VAL_OFF) ? 1 : 0) : (int)g_mute_self;
    lb = g_dv_loopback ? (*(int *)(g_dv_loopback + DVAR_VAL_OFF) ? 1 : 0) : (int)g_loopback;
    vol = g_dv_vol ? clamp_f(*(float *)(g_dv_vol + DVAR_VAL_OFF), 0.0f, 2.0f) : g_volume;
    gain = g_dv_gain ? clamp_f(*(float *)(g_dv_gain + DVAR_VAL_OFF), 0.0f, 4.0f) : g_mic_gain;
    vad = g_dv_vad ? clamp_f(*(float *)(g_dv_vad + DVAR_VAL_OFF), 0.001f, 0.5f) : g_vad_thresh;

    if (en != (int)g_enabled) {
        InterlockedExchange(&g_enabled, en);
        if (g_dv_cl_voice)
            g_dv_cl_voice[DVAR_VAL_OFF] = (unsigned char)en;
        if (g_wake_event) SetEvent(g_wake_event);
    }
    if (md != (int)g_mode) InterlockedExchange(&g_mode, md);
    if (mu != (int)g_mute_self) {
        InterlockedExchange(&g_mute_self, mu);
        if (g_wake_event) SetEvent(g_wake_event);
    }
    if (lb != (int)g_loopback) {
        InterlockedExchange(&g_loopback, lb);
        if (g_wake_event) SetEvent(g_wake_event);
    }
    g_volume = vol;
    g_mic_gain = gain;
    g_vad_thresh = vad;

    if (en != g_saved_enable) { g_saved_enable = en; save_int_ini("voice_enabled", en); }
    if (md != g_saved_mode)   { g_saved_mode = md;   save_int_ini("voice_mode", md); }
    if (mu != g_saved_mute)   { g_saved_mute = mu;   save_int_ini("voice_mute", mu); }
    if (fabsf(vol - g_saved_vol) > 0.0005f)   { g_saved_vol = vol;   save_float_ini("voice_volume", vol); }
    if (fabsf(gain - g_saved_gain) > 0.0005f) { g_saved_gain = gain; save_float_ini("voice_mic_gain", gain); }
    if (fabsf(vad - g_saved_vad) > 0.0001f)   { g_saved_vad = vad;   save_float_ini("voice_vad_threshold", vad); }
}

static void set_int_dvar(unsigned char *dv, int v)
{
    if (dv) {
        *(int *)(dv + DVAR_VAL_OFF) = v;
        dv[0x09] = 1;
    }
}

static void set_float_dvar(unsigned char *dv, float v)
{
    if (dv) {
        *(float *)(dv + DVAR_VAL_OFF) = v;
        dv[0x09] = 1;
    }
}

/* ---- Per-frame main-thread tick (called from render.c draw_banner on 3.19) ---- */

static float g_hud_color_white[4] = {1.0f, 1.0f, 1.0f, 0.90f};
static float g_hud_color_shadow[4] = {0.0f, 0.0f, 0.0f, 0.60f};

void voice_frame(int connstate, uintptr_t draw_text_addr, int font, const float *sc)
{
    int in_match;
    int ptt = 0;
    unsigned na[6];

    if (!is_319())
        return;
    if (!g_dvars_ready)
        voice_register_dvars_319();

    voice_sync_dvars();

    in_match = (connstate == CONNSTATE_ACTIVE);
    if (in_match != (int)InterlockedCompareExchange(&g_in_match, in_match, !in_match)) {
        if (g_wake_event)
            SetEvent(g_wake_event);
    }

    /* PTT: +talk command OR configured virtual key while foreground and no keycatcher */
    if (InterlockedCompareExchange(&g_ptt_cmd_down, 0, 0) != 0) {
        ptt = 1;
    } else if (g_ptt_vk > 0 && (in_match || InterlockedCompareExchange(&g_loopback, 0, 0))) {
        HWND hwnd = *(HWND *)A(EA319_HWND);
        unsigned kc = *(const unsigned *)A(EA319_KEYCATCHERS);
        if (hwnd && GetForegroundWindow() == hwnd && kc == 0u) {
            if (GetAsyncKeyState(g_ptt_vk) & 0x8000)
                ptt = 1;
        }
    }
    InterlockedExchange(&g_ptt_active, ptt);

    /* Flush TX frames on the main thread via direct_connect_send_raw */
    if (in_match && InterlockedCompareExchange(&g_enabled, 0, 0) && read_netchan_remote_319(na)) {
        uint8_t local_frames[VOICE_MAX_TX_BATCH][VOICE_FRAME_BYTES];
        const uint8_t *ptrs[VOICE_MAX_TX_BATCH];
        uint8_t lens[VOICE_MAX_TX_BATCH];
        int count = 0;

        AcquireSRWLockExclusive(&g_tx_lock);
        while (g_tx.head != g_tx.tail && count < (int)VOICE_MAX_TX_BATCH) {
            uint32_t slot = g_tx.tail % VOICE_TX_SLOTS;
            memcpy(local_frames[count], g_tx.frames[slot], VOICE_FRAME_BYTES);
            ptrs[count] = local_frames[count];
            lens[count] = g_tx.lens[slot];
            g_tx.tail++;
            count++;
        }
        ReleaseSRWLockExclusive(&g_tx_lock);

        if (count > 0) {
            uint8_t pkt[1024];
            size_t pkt_len = voice_build_tx_packet(0u, ptrs, lens, count, pkt, sizeof pkt);
            if (pkt_len > 0u) {
                int sent = direct_connect_send_raw(na, pkt, (int)pkt_len);
                if (sent >= 0) {
                    InterlockedIncrement(&g_stat_tx_pkts);
                    InterlockedExchangeAdd(&g_stat_tx_frames, count);
                } else {
                    InterlockedIncrement(&g_stat_tx_fail);
                }
            }
        }
    } else {
        /* Discard stale queued frames when not in an active match */
        AcquireSRWLockExclusive(&g_tx_lock);
        g_tx.tail = g_tx.head;
        ReleaseSRWLockExclusive(&g_tx_lock);
    }

    /* Compact HUD indicator when transmitting or receiving voice */
    if (draw_text_addr && font && font != -1 && sc && InterlockedCompareExchange(&g_enabled, 0, 0)) {
        char line[128];
        size_t pos = 0;
        int tx_on = InterlockedCompareExchange(&g_tx_active_ui, 0, 0) != 0;
        DWORD now = GetTickCount();
        unsigned t;
        int rx_shown = 0;

        line[0] = 0;
        if (tx_on) {
            int n = _snprintf(line + pos, sizeof line - pos, "^2[MIC]%s ",
                              InterlockedCompareExchange(&g_loopback, 0, 0) ? "(LOOP)" : "");
            if (n > 0) pos += (size_t)n;
        }
        for (t = 0; t < VOICE_MAX_TALKERS && rx_shown < 4 && pos + 16u < sizeof line; ++t) {
            DWORD last = g_talkers[t].last_rx_ms;
            if (last && now - last <= VOICE_TALK_HOLD_MS) {
                int n = _snprintf(line + pos, sizeof line - pos, "^3[VOICE #%u] ", t);
                if (n > 0) pos += (size_t)n;
                rx_shown++;
            }
        }
        if (pos > 0u) {
            float x = sc[0] * 6.0f;
            float y = sc[9] - sc[1] * 30.0f;
            float xs = sc[0] * 0.5f;
            float ys = sc[1] * 0.5f;
            ((draw_text_fn)draw_text_addr)(line, 0x7FFFFFFF, font, x + 1.0f, y + 1.0f, xs, ys, 0.0f,
                                           (int)g_hud_color_shadow, 0);
            ((draw_text_fn)draw_text_addr)(line, 0x7FFFFFFF, font, x, y, xs, ys, 0.0f,
                                           (int)g_hud_color_white, 0);
        }
    }
}

/* ---- Console commands ---- */

static void __cdecl cmd_talk_down(void)
{
    InterlockedExchange(&g_ptt_cmd_down, 1);
}

static void __cdecl cmd_talk_up(void)
{
    InterlockedExchange(&g_ptt_cmd_down, 0);
}

static void __cdecl cmd_cx_voice(void)
{
    int argc = Cmd_Argc();
    const char *sub;

    if (!is_319()) {
        out("cx_voice: 3.19 only\n");
        return;
    }
    if (argc < 2 || !_stricmp(Cmd_Argv(1), "status")) {
        out("voice (experimental, untested): %s  mode=%s  ptt=%s(vk=0x%x)  mute=%d  vol=%.2f  gain=%.2f  vad=%.3f  loopback=%d\n"
            "  tx: %ld pkts (%ld frames, %ld fail)  rx: %ld pkts (%ld frames, %ld bad)\n",
            g_enabled ? "on" : "off",
            g_mode ? "vad" : "ptt",
            g_ptt_name, g_ptt_vk,
            (int)g_mute_self,
            (double)g_volume, (double)g_mic_gain, (double)g_vad_thresh,
            (int)g_loopback,
            (long)g_stat_tx_pkts, (long)g_stat_tx_frames, (long)g_stat_tx_fail,
            (long)g_stat_rx_pkts, (long)g_stat_rx_frames, (long)g_stat_rx_bad);
        return;
    }

    sub = Cmd_Argv(1);
    if (!_stricmp(sub, "on") || !strcmp(sub, "1")) {
        set_int_dvar(g_dv_enable, 1);
        InterlockedExchange(&g_enabled, 1);
        save_int_ini("voice_enabled", 1);
        g_saved_enable = 1;
        if (g_wake_event) SetEvent(g_wake_event);
        out("voice: on\n");
    } else if (!_stricmp(sub, "off") || !strcmp(sub, "0")) {
        set_int_dvar(g_dv_enable, 0);
        InterlockedExchange(&g_enabled, 0);
        save_int_ini("voice_enabled", 0);
        g_saved_enable = 0;
        if (g_wake_event) SetEvent(g_wake_event);
        out("voice: off\n");
    } else if (!_stricmp(sub, "mute")) {
        set_int_dvar(g_dv_mute, 1);
        InterlockedExchange(&g_mute_self, 1);
        save_int_ini("voice_mute", 1);
        g_saved_mute = 1;
        if (g_wake_event) SetEvent(g_wake_event);
        out("voice: mic muted\n");
    } else if (!_stricmp(sub, "unmute")) {
        set_int_dvar(g_dv_mute, 0);
        InterlockedExchange(&g_mute_self, 0);
        save_int_ini("voice_mute", 0);
        g_saved_mute = 0;
        if (g_wake_event) SetEvent(g_wake_event);
        out("voice: mic unmuted\n");
    } else if (!_stricmp(sub, "vol") && argc >= 3) {
        float v = clamp_f((float)atof(Cmd_Argv(2)), 0.0f, 2.0f);
        g_volume = v;
        set_float_dvar(g_dv_vol, v);
        save_float_ini("voice_volume", v);
        g_saved_vol = v;
        out("voice: volume %.2f\n", (double)v);
    } else if (!_stricmp(sub, "gain") && argc >= 3) {
        float v = clamp_f((float)atof(Cmd_Argv(2)), 0.0f, 4.0f);
        g_mic_gain = v;
        set_float_dvar(g_dv_gain, v);
        save_float_ini("voice_mic_gain", v);
        g_saved_gain = v;
        out("voice: mic gain %.2f\n", (double)v);
    } else if (!_stricmp(sub, "mode") && argc >= 3) {
        int m = (!_stricmp(Cmd_Argv(2), "vad") || !strcmp(Cmd_Argv(2), "1")) ? 1 : 0;
        InterlockedExchange(&g_mode, m);
        set_int_dvar(g_dv_mode, m);
        save_int_ini("voice_mode", m);
        g_saved_mode = m;
        out("voice: mode %s\n", m ? "vad" : "ptt");
    } else if (!_stricmp(sub, "ptt") && argc >= 3) {
        int vk = parse_ptt_key(Cmd_Argv(2));
        if (vk < 0) {
            out("voice: unknown key '%s' (use a-z, 0-9, f1-f12, mouse3-5, capslock, alt, ctrl, tab, off)\n", Cmd_Argv(2));
            return;
        }
        g_ptt_vk = vk;
        _snprintf(g_ptt_name, sizeof g_ptt_name - 1, "%s", Cmd_Argv(2));
        g_ptt_name[sizeof g_ptt_name - 1] = 0;
        ini_save("voice_ptt_key", g_ptt_name);
        out("voice: ptt key %s (vk=0x%x)\n", g_ptt_name, g_ptt_vk);
    } else if (!_stricmp(sub, "loopback") && argc >= 3) {
        int lb = atoi(Cmd_Argv(2)) ? 1 : 0;
        InterlockedExchange(&g_loopback, lb);
        set_int_dvar(g_dv_loopback, lb);
        if (g_wake_event) SetEvent(g_wake_event);
        out("voice: loopback %s\n", lb ? "on" : "off");
    } else if (!_stricmp(sub, "mute_player") && argc >= 3) {
        int slot = atoi(Cmd_Argv(2));
        if (slot < 0 || slot >= (int)VOICE_MAX_TALKERS) {
            out("voice: slot must be 0..%u\n", VOICE_MAX_TALKERS - 1u);
            return;
        }
        g_player_muted[slot] = 1;
        out("voice: muted player #%d\n", slot);
    } else if (!_stricmp(sub, "unmute_player") && argc >= 3) {
        int slot = atoi(Cmd_Argv(2));
        if (slot < 0 || slot >= (int)VOICE_MAX_TALKERS) {
            out("voice: slot must be 0..%u\n", VOICE_MAX_TALKERS - 1u);
            return;
        }
        g_player_muted[slot] = 0;
        out("voice: unmuted player #%d\n", slot);
    } else {
        out("usage: cx_voice [status|on|off|mute|unmute|vol <0..2>|gain <0..4>|mode <ptt|vad>|ptt <key>|loopback <0|1>|mute_player <slot>|unmute_player <slot>]\n");
    }
}

/* Send one valid silent 164-byte IMA-ADPCM voice frame over the active netchan transport. */
static void __cdecl cmd_cx_voiceprobe(void)
{
    unsigned na[6];
    int16_t silence[VOICE_FRAME_SAMPLES];
    uint8_t frame[VOICE_FRAME_BYTES];
    const uint8_t *ptrs[1];
    uint8_t lens[1];
    uint8_t pkt[256];
    uint8_t step = 0;
    size_t pkt_len;
    int sent;

    if (!is_319()) {
        out("cx_voiceprobe: 3.19 only\n");
        return;
    }
    if (!read_netchan_remote_319(na)) {
        out("cx_voiceprobe: netchan has no active server address (join a match first)\n");
        return;
    }

    memset(silence, 0, sizeof silence);
    voice_adpcm_encode_frame(silence, 0u, &step, frame);
    ptrs[0] = frame;
    lens[0] = (uint8_t)VOICE_FRAME_BYTES;
    pkt_len = voice_build_tx_packet(0u, ptrs, lens, 1, pkt, sizeof pkt);
    if (pkt_len == 0u) {
        out("cx_voiceprobe: failed to build packet\n");
        return;
    }

    sent = direct_connect_send_raw(na, pkt, (int)pkt_len);
    out("cx_voiceprobe: type=%u ip=0x%08x port=%u handle=0x%x send(%u bytes) -> %d\n",
        na[0], na[1], (unsigned)ntohs((unsigned short)(na[2] & 0xFFFFu)), na[5],
        (unsigned)pkt_len, sent);
}

static void voice_shutdown(void)
{
    InterlockedExchange(&g_stop_worker, 1);
    if (g_wake_event)
        SetEvent(g_wake_event);
    if (g_worker_thread) {
        WaitForSingleObject(g_worker_thread, 1000);
        CloseHandle(g_worker_thread);
        g_worker_thread = NULL;
    }
    if (g_wake_event) { CloseHandle(g_wake_event); g_wake_event = NULL; }
    if (g_in_event)   { CloseHandle(g_in_event);   g_in_event = NULL; }
    if (g_out_event)  { CloseHandle(g_out_event);  g_out_event = NULL; }
}

void voice_start(void)
{
    if (!is_319())
        return;
    if (InterlockedCompareExchange(&g_started, 1, 0) != 0)
        return;
    voice_load_config();
    g_wake_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_in_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_out_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!g_wake_event || !g_in_event || !g_out_event) {
        out("voice: failed to create audio events\n");
        voice_shutdown();
        return;
    }
    atexit(voice_shutdown);
    g_worker_thread = CreateThread(NULL, 0, voice_worker, NULL, 0, NULL);
    if (!g_worker_thread) {
        out("voice: failed to start audio thread\n");
        voice_shutdown();
    }
}

void voice_register(void)
{
    command_add("+talk", cmd_talk_down);
    command_add("-talk", cmd_talk_up);
    command_add("cx_voice", cmd_cx_voice);
    command_add("cx_voiceprobe", cmd_cx_voiceprobe);
}

#endif /* VOICE_STANDALONE */
