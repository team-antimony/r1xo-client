/* ---- cx_snap: the accepted snapshot and playerState, 3.19 only ----
 * Reads the client object's accepted snapshot (clientActive + 12) and prints it, read-only: the header
 * (valid word, server time, counts) at +3807*4, the playerState block (0x1B8 bytes), and the optional
 * snapshot words that sit outside it (quick-melee row, weapon view, killcam replay).
 *   cx_snap
 * Every read is bracketed by a repeat read; a changing block, a fault or an out-of-range count prints
 * "unavailable" and never a zero-filled value. The client pointer is EA319_CLIENT_TABLE[slot] ^ EA319_CLIENT_XOR.
 * The offsets are the ones restored/tools/game_tools/snapshot164.py reads (accepted PS: health 0x1A4,
 * max_health 0x1AC, armour 0x1B4; quick melee 0x3F4; weapon view 0x028 / 0x238; replay 0xC48). */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define SNAP_QUICK_MELEE 0x3F4 /* u32: the knife row a melee uses, 0 = no selection */
#define SNAP_QUICK_MELEE_MAX 20
#define SNAP_WEAPON_FLAGS 0x028u /* u32: plain PS28, bit 4 tests the weapon view */
#define SNAP_WEAPON_FLAGS_MAX 7
#define SNAP_EYE_ENTITY 0x238 /* u32: the entity the weapon view follows */
#define SNAP_EYE_ENTITY_MAX 2047
#define SNAP_REPLAY 0xC48 /* i32 displacement ms, then u32 entity (the killer during killcam) */
#define SNAP_REPLAY_ENTITY_MAX 2047

#define SNAP_FIELD_OK 0
#define SNAP_FIELD_UNAVAILABLE 1
#define SNAP_FIELD_RANGE 2

static unsigned snap_u32(const unsigned char *p)
{
    unsigned v;
    memcpy(&v, p, 4);
    return v;
}

static int snap_i32(const unsigned char *p)
{
    int v;
    memcpy(&v, p, 4);
    return v;
}

static float snap_f32(const unsigned char *p)
{
    float v;
    memcpy(&v, p, 4);
    return v;
}

/* one optional word, read twice: a fault, a change between the reads, or a value past the bound */
static int snap_field(const unsigned char *p, unsigned max, unsigned *value)
{
    unsigned a, b;
    if (IsBadReadPtr(p, 4))
        return SNAP_FIELD_UNAVAILABLE;
    a = snap_u32(p);
    b = snap_u32(p);
    if (a != b)
        return SNAP_FIELD_UNAVAILABLE;
    *value = a;
    return a <= max ? SNAP_FIELD_OK : SNAP_FIELD_RANGE;
}

static void snap_field_text(char *dst, size_t n, const unsigned char *p, unsigned max, int hex)
{
    unsigned value;
    int state = snap_field(p, max, &value);
    if (state == SNAP_FIELD_UNAVAILABLE)
        _snprintf(dst, n, "unavailable");
    else if (state == SNAP_FIELD_RANGE)
        _snprintf(dst, n, "out_of_range(%s%u)", hex ? "0x" : "", value);
    else
        _snprintf(dst, n, hex ? "0x%X" : "%u", value);
}

static void __cdecl cmd_cx_snap(void)
{
    unsigned key, entities, clients, actors, anims;
    uintptr_t client;
    const unsigned char *b;
    unsigned hdr[EA319_SNAP_HEADER_DW], hdr_again[EA319_SNAP_HEADER_DW];
    unsigned char ps[EA319_SNAP_PS_SIZE], ps_again[EA319_SNAP_PS_SIZE];
    int command_time, view_height_target, health, max_health, armor;
    unsigned pm_type, client_num, arms_model;
    float origin[3], velocity[3], viewangles[3], view_height_current;
    char melee[32], wvf[32], eye[32], replay_ms[32], replay_entity[32];

    __try {
        key = *(const unsigned *)A(EA319_CLIENT_SLOT);
        if (key > 7) {
            out("cx_snap: no client (key %u)\n", key);
            return;
        }
        client = (uintptr_t)(((const unsigned *)A(EA319_CLIENT_TABLE))[key] ^ EA319_CLIENT_XOR);
        if (client < 0x10000 || IsBadReadPtr((const void *)client, 0x1000)) {
            out("cx_snap: no client (key %u)\n", key);
            return;
        }
        if (*(const int *)A(EA319_CONNSTATE) != 10) {
            out("cx_snap: not in a match (connState=%d)\n", *(const int *)A(EA319_CONNSTATE));
            return;
        }
        b = (const unsigned char *)client + EA319_SNAP_BASE;
        if (IsBadReadPtr(b + EA319_SNAP_HEADER_OFF, sizeof hdr)) {
            out("cx_snap: unavailable (header unreadable)\n");
            return;
        }
        memcpy(hdr, b + EA319_SNAP_HEADER_OFF, sizeof hdr);
        memcpy(hdr_again, b + EA319_SNAP_HEADER_OFF, sizeof hdr);
        if (memcmp(hdr, hdr_again, sizeof hdr)) {
            out("cx_snap: unavailable (header changed during read)\n");
            return;
        }
        if (hdr[0] != 1) {
            out("cx_snap: no valid snapshot (valid=%u)\n", hdr[0]);
            return;
        }
        entities = hdr[7];
        clients = hdr[8];
        actors = hdr[9];
        anims = hdr[10];
        if (entities > 1024 || clients > 32 || actors > 32 || anims > 1024) {
            out("cx_snap: unavailable (count range entities=%u clients=%u actors=%u anims=%u)\n", entities, clients,
                actors, anims);
            return;
        }
        if (IsBadReadPtr(b, sizeof ps)) {
            out("cx_snap: unavailable (playerState unreadable)\n");
            return;
        }
        memcpy(ps, b, sizeof ps);
        memcpy(ps_again, b, sizeof ps);
        if (memcmp(ps, ps_again, sizeof ps)) {
            out("cx_snap: unavailable (playerState changed during read)\n");
            return;
        }

        command_time = snap_i32(ps + 0x000);
        pm_type = snap_u32(ps + 0x004);
        origin[0] = snap_f32(ps + 0x030);
        origin[1] = snap_f32(ps + 0x034);
        origin[2] = snap_f32(ps + 0x038);
        velocity[0] = snap_f32(ps + 0x03C);
        velocity[1] = snap_f32(ps + 0x040);
        velocity[2] = snap_f32(ps + 0x044);
        client_num = snap_u32(ps + 0x158);
        arms_model = snap_u32(ps + 0x15C);
        viewangles[0] = snap_f32(ps + 0x160);
        viewangles[1] = snap_f32(ps + 0x164);
        viewangles[2] = snap_f32(ps + 0x168);
        view_height_target = snap_i32(ps + 0x16C);
        view_height_current = snap_f32(ps + 0x170);
        health = snap_i32(ps + 0x1A4);
        max_health = snap_i32(ps + 0x1AC);
        armor = snap_i32(ps + 0x1B4);

        out("cx_snap: client 0x%08X (key %u)\n", (unsigned)client, key);
        out("  header: valid=%u message=%u serverTime=%d flags=0x%X counts entities=%u clients=%u actors=%u anims=%u\n",
            hdr[0], hdr[3], (int)hdr[2], hdr[1], entities, clients, actors, anims);
        out("  player: cmdtime=%d pm_type=%u clientNum=%u armsModel=%u origin=%.1f %.1f %.1f velocity=%.1f %.1f "
            "%.1f viewangles=%.1f %.1f %.1f\n",
            command_time, pm_type, client_num, arms_model, origin[0], origin[1], origin[2], velocity[0], velocity[1],
            velocity[2], viewangles[0], viewangles[1], viewangles[2]);
        out("  health: %d/%d armor=%d viewHeight=%d/%.1f\n", health, max_health, armor, view_height_target,
            view_height_current);

        snap_field_text(melee, sizeof melee, b + SNAP_QUICK_MELEE, SNAP_QUICK_MELEE_MAX, 0);
        snap_field_text(wvf, sizeof wvf, b + SNAP_WEAPON_FLAGS, SNAP_WEAPON_FLAGS_MAX, 1);
        snap_field_text(eye, sizeof eye, b + SNAP_EYE_ENTITY, SNAP_EYE_ENTITY_MAX, 0);
        _snprintf(replay_ms, sizeof replay_ms, "unavailable");
        _snprintf(replay_entity, sizeof replay_entity, "unavailable");
        {
            unsigned char rec[8], rec_again[8];
            int ms;
            unsigned entity;
            if (!IsBadReadPtr(b + SNAP_REPLAY, sizeof rec)) {
                memcpy(rec, b + SNAP_REPLAY, sizeof rec);
                memcpy(rec_again, b + SNAP_REPLAY, sizeof rec);
                if (!memcmp(rec, rec_again, sizeof rec)) {
                    memcpy(&ms, rec, 4);
                    memcpy(&entity, rec + 4, 4);
                    _snprintf(replay_ms, sizeof replay_ms, "%d", ms);
                    if (entity <= SNAP_REPLAY_ENTITY_MAX)
                        _snprintf(replay_entity, sizeof replay_entity, "%d", (int)entity);
                    else
                        _snprintf(replay_entity, sizeof replay_entity, "out_of_range(%u)", entity);
                }
            }
        }
        out("  extra:  meleeRow=%s weaponViewFlags=%s eyeEntity=%s replayMs=%s replayEntity=%s\n", melee, wvf, eye,
            replay_ms, replay_entity);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("cx_snap: read faulted (0x%08X)\n", GetExceptionCode());
    }
}

void snapshot319_register(void)
{
    if (g_engine && g_engine->build == BUILD_RETAIL_319)
        command_add("cx_snap", cmd_cx_snap);
}
