/* ---- 3.19 client-side voice chat: codec & wire framing API ----
 * Shared between src/client/component/voice.c and standalone unit tests
 * (compile voice.c with -DVOICE_STANDALONE to test without game headers). */
#ifndef R1_VOICE_H
#define R1_VOICE_H

#include <stddef.h>
#include <stdint.h>

#define VOICE_SAMPLE_RATE      16000u
#define VOICE_FRAME_SAMPLES    320u   /* 20 ms at 16 kHz mono */
#define VOICE_HEADER_BYTES     4u     /* int16 pred + u8 step_idx + u8 (magic|seq) */
#define VOICE_ADPCM_BYTES      160u   /* 319 nibbles packed 2/byte */
#define VOICE_FRAME_BYTES      (VOICE_HEADER_BYTES + VOICE_ADPCM_BYTES) /* 164 bytes, <= 255 */
#define VOICE_CODEC_MAGIC_MASK 0xC0u
#define VOICE_CODEC_MAGIC_V1   0x40u  /* 01xxxxxx = r1xo IMA-ADPCM 16 kHz mono 20 ms */
#define VOICE_SEQ_MASK         0x3Fu

#define VOICE_MAX_TALKERS      64u
#define VOICE_MAX_RX_PACKETS   40u    /* matches r1xo-server MAX_VOICEPACKETS */
#define VOICE_MAX_TX_BATCH     4u     /* max 20 ms frames per OOB "v" datagram */
#define VOICE_MAX_PACKET_DATA  255u   /* r1xo-server SV_UserVoice reads uint8 dataSize */

typedef void (*voice_rx_frame_cb)(uint8_t talker, const uint8_t *data, uint8_t len, void *ctx);

/* Encode 320 mono 16-bit PCM samples into a self-contained 164-byte IMA-ADPCM frame.
 * Maintains *step_idx_inout (clamped 0..88) across consecutive frames for smoothness,
 * while embedding sample[0] and step_idx in the header so packet loss never desyncs. */
void voice_adpcm_encode_frame(const int16_t pcm[VOICE_FRAME_SAMPLES], uint8_t seq,
                              uint8_t *step_idx_inout, uint8_t out[VOICE_FRAME_BYTES]);

/* Decode a 164-byte IMA-ADPCM frame into 320 mono 16-bit PCM samples.
 * Returns 1 on success, 0 if header magic or step index is invalid. */
int voice_adpcm_decode_frame(const uint8_t in[VOICE_FRAME_BYTES], size_t in_len,
                             int16_t pcm[VOICE_FRAME_SAMPLES], uint8_t *seq_out);

/* Build one client->server OOB "v" packet matching r1xo-server SV_VoicePacket + SV_UserVoice:
 *   "\xff\xff\xff\xffv\0" + u16_le(qport) + u8(count) + count * (u8(len) + data[len])
 * Returns total bytes written, or 0 on invalid arguments / insufficient capacity. */
size_t voice_build_tx_packet(uint16_t qport, const uint8_t *const *frames,
                             const uint8_t *lens, int count,
                             uint8_t *out, size_t cap);

/* Parse the body of a server->client OOB "v" packet (after "\xff\xff\xff\xffv\0"):
 *   u8(count) + count * (u8(talker) + u8(dataSize) + data[dataSize])
 * Calls cb for each valid sub-packet. Returns number of sub-packets delivered, or -1 on malformed input. */
int voice_parse_rx_packet(const uint8_t *payload, size_t len, voice_rx_frame_cb cb, void *ctx);

#endif
