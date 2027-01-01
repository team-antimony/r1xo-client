/* Standalone unit tests for voice.c codec & OOB "v" wire framing.
 * Build & run with MSVC x86:
 *   cl /nologo /W4 /DVOICE_STANDALONE /Isrc\client\component tools\test_voice.c src\client\component\voice.c /Fe:build\test_voice.exe && build\test_voice.exe
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "voice.h"

static int g_fails = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_fails++; \
    } \
} while (0)

struct rx_capture {
    int count;
    uint8_t talkers[VOICE_MAX_RX_PACKETS];
    uint8_t lens[VOICE_MAX_RX_PACKETS];
    uint8_t data[VOICE_MAX_RX_PACKETS][VOICE_FRAME_BYTES];
};

static void on_rx(uint8_t talker, const uint8_t *data, uint8_t len, void *ctx)
{
    struct rx_capture *c = (struct rx_capture *)ctx;
    if (c->count < (int)VOICE_MAX_RX_PACKETS) {
        c->talkers[c->count] = talker;
        c->lens[c->count] = len;
        if (len <= VOICE_FRAME_BYTES)
            memcpy(c->data[c->count], data, len);
        c->count++;
    }
}

static void test_adpcm_silence_and_sine(void)
{
    int16_t pcm_in[VOICE_FRAME_SAMPLES];
    int16_t pcm_out[VOICE_FRAME_SAMPLES];
    uint8_t enc[VOICE_FRAME_BYTES];
    uint8_t step = 0, seq_out = 0xFF;
    unsigned i;
    double sig_pow = 0.0, err_pow = 0.0, snr;

    /* 1. Silence round-trip */
    memset(pcm_in, 0, sizeof pcm_in);
    voice_adpcm_encode_frame(pcm_in, 7u, &step, enc);
    CHECK((enc[3] & VOICE_CODEC_MAGIC_MASK) == VOICE_CODEC_MAGIC_V1, "magic v1 set");
    CHECK((enc[3] & VOICE_SEQ_MASK) == 7u, "seq 7 preserved");
    CHECK(voice_adpcm_decode_frame(enc, sizeof enc, pcm_out, &seq_out) == 1, "decode silence ok");
    CHECK(seq_out == 7u, "decoded seq == 7");
    for (i = 0; i < VOICE_FRAME_SAMPLES; ++i) {
        if (abs((int)pcm_out[i]) > 16) {
            CHECK(0, "silence stayed near zero");
            break;
        }
    }

    /* 2. 440 Hz sine wave round-trip SNR (warm up step_idx on frame 0, measure steady-state frame 1) */
    step = 0;
    for (i = 0; i < VOICE_FRAME_SAMPLES; ++i) {
        double t = (double)i / (double)VOICE_SAMPLE_RATE;
        pcm_in[i] = (int16_t)(16000.0 * sin(2.0 * 3.14159265358979323846 * 440.0 * t));
    }
    voice_adpcm_encode_frame(pcm_in, 41u, &step, enc);
    for (i = 0; i < VOICE_FRAME_SAMPLES; ++i) {
        double t = (double)(i + VOICE_FRAME_SAMPLES) / (double)VOICE_SAMPLE_RATE;
        pcm_in[i] = (int16_t)(16000.0 * sin(2.0 * 3.14159265358979323846 * 440.0 * t));
    }
    voice_adpcm_encode_frame(pcm_in, 42u, &step, enc);
    CHECK(voice_adpcm_decode_frame(enc, sizeof enc, pcm_out, &seq_out) == 1, "decode sine ok");
    CHECK(seq_out == 42u, "decoded seq == 42");
    CHECK(pcm_out[0] == pcm_in[0], "sample[0] exact predictor");

    for (i = 0; i < VOICE_FRAME_SAMPLES; ++i) {
        double s = (double)pcm_in[i];
        double e = s - (double)pcm_out[i];
        sig_pow += s * s;
        err_pow += e * e;
    }
    snr = 10.0 * log10(sig_pow / (err_pow + 1.0));
    printf("  ADPCM 16kHz 440Hz steady-state SNR = %.2f dB (frame=%u bytes)\n", snr, (unsigned)VOICE_FRAME_BYTES);
    CHECK(snr > 30.0, "ADPCM steady-state SNR > 30 dB");

    /* 3. Invalid decoder inputs fail soft */
    CHECK(voice_adpcm_decode_frame(enc, VOICE_FRAME_BYTES - 1, pcm_out, NULL) == 0, "reject short frame");
    enc[3] ^= 0xC0u;
    CHECK(voice_adpcm_decode_frame(enc, VOICE_FRAME_BYTES, pcm_out, NULL) == 0, "reject bad magic");
    enc[3] ^= 0xC0u;
    enc[2] = 89u;
    CHECK(voice_adpcm_decode_frame(enc, VOICE_FRAME_BYTES, pcm_out, NULL) == 0, "reject step_idx > 88");
}

static void test_tx_rx_wire_framing(void)
{
    uint8_t f0[VOICE_FRAME_BYTES], f1[VOICE_FRAME_BYTES];
    const uint8_t *ptrs[2] = { f0, f1 };
    uint8_t lens[2] = { VOICE_FRAME_BYTES, VOICE_FRAME_BYTES };
    uint8_t pkt[512];
    size_t n;

    memset(f0, 0x11, sizeof f0);
    memset(f1, 0x22, sizeof f1);
    f0[2] = 0; f0[3] = VOICE_CODEC_MAGIC_V1 | 1u;
    f1[2] = 0; f1[3] = VOICE_CODEC_MAGIC_V1 | 2u;

    /* Single-frame TX packet: 4(ff) + 2(v\0) + 2(qport) + 1(count) + 1(len) + 164 = 174 */
    n = voice_build_tx_packet(0x1234u, ptrs, lens, 1, pkt, sizeof pkt);
    CHECK(n == 174u, "single-frame TX packet is exactly 174 bytes");
    CHECK(pkt[0] == 0xFF && pkt[1] == 0xFF && pkt[2] == 0xFF && pkt[3] == 0xFF, "OOB prefix");
    CHECK(pkt[4] == 'v' && pkt[5] == 0, "OOB 'v\\0'");
    CHECK(pkt[6] == 0x34 && pkt[7] == 0x12, "qport LE");
    CHECK(pkt[8] == 1u, "count == 1");
    CHECK(pkt[9] == VOICE_FRAME_BYTES, "dataSize == 164");
    CHECK(memcmp(pkt + 10, f0, VOICE_FRAME_BYTES) == 0, "payload[0] matches");

    /* Two-frame batch TX packet: 9 + 2*(1 + 164) = 339 */
    n = voice_build_tx_packet(0u, ptrs, lens, 2, pkt, sizeof pkt);
    CHECK(n == 339u, "two-frame TX packet is 339 bytes");
    CHECK(pkt[8] == 2u, "count == 2");

    /* Buffer too small fails deterministically (returns 0, no partial write) */
    CHECK(voice_build_tx_packet(0u, ptrs, lens, 1, pkt, 173u) == 0u, "reject cap == 173");
    CHECK(voice_build_tx_packet(0u, ptrs, lens, 0, pkt, sizeof pkt) == 0u, "reject count == 0");
    CHECK(voice_build_tx_packet(0u, ptrs, lens, VOICE_MAX_TX_BATCH + 1, pkt, sizeof pkt) == 0u, "reject count > max");

    /* Server -> Client RX packet parsing */
    {
        uint8_t rx_buf[512];
        struct rx_capture cap;
        size_t pos = 0;
        int rc;

        rx_buf[pos++] = 2u; /* count */
        rx_buf[pos++] = 3u; /* talker 3 */
        rx_buf[pos++] = (uint8_t)VOICE_FRAME_BYTES;
        memcpy(rx_buf + pos, f0, VOICE_FRAME_BYTES);
        pos += VOICE_FRAME_BYTES;
        rx_buf[pos++] = 12u; /* talker 12 */
        rx_buf[pos++] = (uint8_t)VOICE_FRAME_BYTES;
        memcpy(rx_buf + pos, f1, VOICE_FRAME_BYTES);
        pos += VOICE_FRAME_BYTES;

        memset(&cap, 0, sizeof cap);
        rc = voice_parse_rx_packet(rx_buf, pos, on_rx, &cap);
        CHECK(rc == 2, "parsed 2 RX sub-packets");
        CHECK(cap.count == 2, "callback fired twice");
        CHECK(cap.talkers[0] == 3u && cap.lens[0] == VOICE_FRAME_BYTES, "slot 0 talker/len");
        CHECK(cap.talkers[1] == 12u && cap.lens[1] == VOICE_FRAME_BYTES, "slot 1 talker/len");
        CHECK(memcmp(cap.data[0], f0, VOICE_FRAME_BYTES) == 0, "slot 0 bytes");
        CHECK(memcmp(cap.data[1], f1, VOICE_FRAME_BYTES) == 0, "slot 1 bytes");

        /* Truncated RX packet rejected */
        CHECK(voice_parse_rx_packet(rx_buf, pos - 1u, NULL, NULL) == -1, "reject truncated RX");
        rx_buf[0] = 0u;
        CHECK(voice_parse_rx_packet(rx_buf, pos, NULL, NULL) == -1, "reject count == 0");
        rx_buf[0] = 41u;
        CHECK(voice_parse_rx_packet(rx_buf, pos, NULL, NULL) == -1, "reject count > 40");
        rx_buf[0] = 1u; rx_buf[2] = 0u;
        CHECK(voice_parse_rx_packet(rx_buf, pos, NULL, NULL) == -1, "reject dataSize == 0");
    }
}

int main(void)
{
    printf("test_voice: running codec & wire tests...\n");
    test_adpcm_silence_and_sine();
    test_tx_rx_wire_framing();
    if (g_fails) {
        fprintf(stderr, "test_voice: %d FAILED\n", g_fails);
        return 1;
    }
    printf("test_voice: ALL PASS\n");
    return 0;
}
