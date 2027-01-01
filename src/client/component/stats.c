/* ---- secure stats overlay (rank, prestige, unlock flags, weapon levels), non-destructive ----
 * Rank and unlock progress live in the secure playerdata (mp/playersecuredata.def v19, checksum 0x8a317d69), a
 * 32,764-byte buffer at the stats object + 37304 (sub_6DA140() + 9326 dwords). The local backend serves none, so
 * it is all zero and the player is level 1 with every gated item, map and mode locked.
 * - rank is stored 1-based (sub_590720 returns rank - 1 as the rankTable row) and experience is XP within that
 *   rank (sub_590550 adds the row minimum), so level N = rank N, experience 0. rankVersion must equal the table
 *   version (maxrank row, column 3) or experience is clamped.
 * - Every lock (items via sub_692CE0, maps sub_5A8A20, modes sub_5B33B0, notifications sub_5C63B0, per-weapon
 *   attachment/camo levels via uf_<weapon>_mp_rank) tests unlockFlagsNew[flag] >= tier (sub_4A4CA0), a short[2048]
 *   at byte 8291 + 2 * index; the index is column 1 of mp/unlockFlags.csv. The blanket "flags N" setting raises only
 *   gate flags (*_rank, cf_ch_*, uf_mp_*, *_completed_*); any flag, state flags included, can be set by name.
 * - Weapon level is item XP (item info out[28], WL_GetWeaponRank -> sub_46EB20 over coWeapon*RankTable). Items
 *   owned only through the cx_unlock patch have no inventory record, and sub_695BC0 zeroes out[28] on that path;
 *   its owned tail at 0x695C32 is redirected to a stub that writes the weapon's XP (out[0] = item id): a per-weapon
 *   override from `weapon <name> <xp>`, else the blanket weaponxp. Nothing is written to the buffer for this.
 *
 * Non-destructive: every value the overlay writes keeps the value it replaced (the first write wins; when the
 * engine or the backend changes a value behind the overlay, that becomes the original). Each pass writes what the
 * settings want and puts back every value no setting wants any more, so removing an override, lowering a setting
 * or turning the overlay off restores the profile's own values. r1-mod never saves the secure buffer.
 *
 * The thread re-applies the settings every 2 s. On by default; r1-mod_nostats.txt next to the DLL starts with it
 * off. Settings and overrides are kept in r1-mod_stats.txt. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"
#include "component/overlay.h"

#define SD_OFFSET       37304
#define SD_SIZE         32764
#define SD_EXPERIENCE   4840
#define SD_PRESTIGE     4879
#define SD_RANK         4883
#define SD_RANKVERSION  4887
#define SD_FLAGS_NEW    8291
#define SD_FLAGS_COUNT  2048

/* 3.19.26.22 keeps the same secure buffer (32,764 bytes, mp/playersecuredata.def) at profile object 0xE54BC48 + 70112
 * (sub_512120 / sub_5120D0 with secure = 1), but its def has other offsets. They are found at run time: a marker is
 * written through the engine's own property setter and the buffer diffed (probe_offsets_319, on the game thread).
 * The wallet is the currency table 0xC8E4078: 11 entries of 32 bytes, {byte id, int balance, ...}; id 1 = COD points
 * (codPoint), 2 = coins (moneyPoint). */
#define EA319_PROFILE_OBJ   0xE54BC48u
#define SD319_OFFSET        70112
#define EA319_WALLET        0xC8E4078u
#define WALLET_ENTRIES      11
#define EA319_PROP_SET      0x50F120u /* usercall eax = path element count; (path, value text, buffer{ptr,size}, 0, secure) */
/* 3.19 DemonWare inventory hash map (sub_4A9F60 @ 0x4A9F60, key encoding sub_5E3760 @ 0x5E3760):
 * node+12 = uint32_t item_quantity, node+48 = encoded key, node+52 = next node ptr. */
#define EA319_INV_MAP       0x82E1310u
#define EA319_INV_XOR       0xE585E0u

struct inv_tracked_item {
    int item_id;
    const char *name;
    const char *category;
};

static const struct inv_tracked_item g_inv_items[] = {
    {50000, "Respawn Token",         "Consumable"},
    {60207, "Team Revive Token",     "Consumable"},
    {60208, "Ammo Resupply",         "Consumable"},
    {60134, "Repair Kit",            "Consumable"},
    {50001, "Rename Card",           "Consumable"},
    {60216, "Standard Supply Drop",  "Supply Drop"},
    {60217, "Advanced Supply Drop",  "Supply Drop"},
    {60027, "Loadout Slot 4",        "Collectible"},
    {60028, "Loadout Slot 5",        "Collectible"},
};
#define INV_TRACKED_COUNT ((int)(sizeof g_inv_items / sizeof g_inv_items[0]))
static int g_inv_backend[INV_TRACKED_COUNT];
static int g_inv_backend_init;

static int g_is319;

static unsigned char *inv_find_319(unsigned int item_id)
{
    unsigned int map_ptr, xor_key, key, mask, bucket_arr, h, node, guard;
    const unsigned char *kb;
    if (!g_is319 || item_id == 0 || item_id > 0xFFFEu)
        return NULL;
    __try {
        map_ptr = *(unsigned int *)A(EA319_INV_MAP);
        if (!map_ptr || *(unsigned int *)map_ptr == 0)
            return NULL;
        xor_key = *(unsigned int *)A(EA319_INV_XOR);
        key = xor_key ^ ((item_id >> 8) | (item_id << 24));
        kb = (const unsigned char *)&key;
        h = kb[3] ^ (16777619u * (kb[2] ^ (16777619u * (kb[1] ^ (16777619u * kb[0])))));
        mask = *(unsigned int *)(map_ptr + 4) - 1u;
        bucket_arr = *(unsigned int *)(map_ptr + 16);
        if (!bucket_arr)
            return NULL;
        node = *(unsigned int *)(bucket_arr + 4u * (h & mask));
        for (guard = 0; node && guard < 256; guard++) {
            if (*(unsigned int *)(node + 48) == key)
                return (unsigned char *)node;
            node = *(unsigned int *)(node + 52);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
    return NULL;
}

static int inv_read_live_319(int item_id)
{
    unsigned char *node = inv_find_319((unsigned int)item_id);
    if (!node)
        return -1;
    __try {
        return (int)*(unsigned int *)(node + 12);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static int inv_write_live_319(int item_id, int qty)
{
    unsigned char *node = inv_find_319((unsigned int)item_id);
    if (!node)
        return 0;
    if (qty < 0)
        qty = 0;
    if (qty > 9999)
        qty = 9999;
    __try {
        *(unsigned int *)(node + 12) = (unsigned int)qty;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void inv_sync_from_backend_319(void)
{
    int i;
    if (!g_is319)
        return;
    if (!g_inv_backend_init) {
        for (i = 0; i < INV_TRACKED_COUNT; i++)
            g_inv_backend[i] = -1;
        g_inv_backend_init = 1;
    }
    for (i = 0; i < INV_TRACKED_COUNT; i++) {
        int bqty = -1;
        if (ctl_inventory_get_item(g_inv_items[i].item_id, &bqty)) {
            g_inv_backend[i] = bqty;
            inv_write_live_319(g_inv_items[i].item_id, bqty);
        }
    }
}
static int o_rank = SD_RANK, o_experience = SD_EXPERIENCE, o_prestige = SD_PRESTIGE, o_rankversion = SD_RANKVERSION;
static int o_flags_new = SD_FLAGS_NEW;
static volatile LONG g_offsets_ready_319, g_profile_ready_319;
#define VA_ITEM_OWNED_TAIL    0x695C32u
#define VA319_ITEM_OWNED_TAIL 0x5E37CDu
static const unsigned char g_tail_orig[9] = {0x83, 0xC9, 0xFF, 0x66, 0xC7, 0x40, 0x04, 0x01, 0x00};
static const unsigned char g_tail_orig_319[8] = {0x83, 0xC8, 0xFF, 0x89, 0x37, 0x89, 0x5F, 0x18};

#define MAX_SAVED     4096
#define MAX_OVERRIDES 512
#define KEY_LEN       64

enum ov_kind { OV_FLAG = 1, OV_WEAPON, OV_RAW };

struct override {
    int kind;
    char key[KEY_LEN];  /* flag or weapon name; raw: "" */
    int index;          /* flag index, item id or raw byte offset; -1 = not resolved yet */
    int size;           /* raw: 1, 2 or 4 */
    int value;
};

struct saved {
    int off, size;
    int orig;  /* the profile's value */
    int wrote; /* the overlay's value */
    int seen;  /* pass number that wanted it */
};

static volatile LONG g_stats_on;
static int g_level = 70, g_prestige = 0, g_flag_level = 100, g_experience = 0;
static int g_weapon_xp = 121230; /* top of coWeaponPrimaryRankTable (level 30); above the secondary table's top */
static int g_rank_version = -1, g_max_level = 70, g_max_prestige = 3;
static int g_cp = -1, g_coins = -1; /* wallet balances (3.19); -1 leaves the balance alone */
static short g_flag_index[SD_FLAGS_COUNT];
static int g_flag_count = -1;
static CRITICAL_SECTION g_lock;
static struct saved g_saved[MAX_SAVED];
static int g_saved_n, g_pass;
static struct override g_ov[MAX_OVERRIDES];
static int g_ov_n;
static volatile LONG g_tables_ready;
/* every unlock flag (name, index), copied from mp/unlockFlags.csv for the overlay panel, which runs on the render
 * thread and must not ask the asset system */
static struct { char name[KEY_LEN]; short index; } *g_all_flags;
static int g_all_flag_n;

static unsigned char *sd_buf(void)
{
    return g_is319 ? (unsigned char *)A(EA319_PROFILE_OBJ) + SD319_OFFSET
                   : (unsigned char *)A(VA_PD_OBJECT) + SD_OFFSET;
}

static int sd_read(const unsigned char *b, int off, int size)
{
    return size == 1 ? (int)b[off] : size == 2 ? (int)*(const short *)(b + off) : *(const int *)(b + off);
}

static void sd_write(unsigned char *b, int off, int size, int v)
{
    if (size == 1)
        b[off] = (unsigned char)v;
    else if (size == 2)
        *(short *)(b + off) = (short)v;
    else
        *(int *)(b + off) = v;
}

static struct saved *saved_find(int off)
{
    int i;
    for (i = 0; i < g_saved_n; i++)
        if (g_saved[i].off == off)
            return &g_saved[i];
    return NULL;
}

/* this pass wants value at off; returns 1 when the buffer changed. Caller holds g_lock, inside __try. */
static int sd_put(unsigned char *b, int off, int size, int v)
{
    struct saved *s = saved_find(off);
    int cur;
    if (off < 0 || off + size > SD_SIZE)
        return 0;
    cur = sd_read(b, off, size);
    if (!s) {
        if (g_saved_n == MAX_SAVED)
            return 0;
        s = &g_saved[g_saved_n++];
        s->off = off;
        s->size = size;
        s->orig = cur;
    } else if (cur != s->wrote) {
        s->orig = cur; /* changed behind the overlay: the new value is the profile's */
    }
    s->wrote = v;
    s->seen = g_pass;
    if (cur == v)
        return 0;
    sd_write(b, off, size, v);
    return 1;
}

/* put back every saved value this pass did not want; returns the number restored */
static int sd_release_unwanted(unsigned char *b)
{
    int i, n = 0;
    for (i = 0; i < g_saved_n;) {
        struct saved *s = &g_saved[i];
        if (s->seen == g_pass) {
            i++;
            continue;
        }
        if (sd_read(b, s->off, s->size) == s->wrote && s->orig != s->wrote) {
            sd_write(b, s->off, s->size, s->orig);
            n++;
        }
        *s = g_saved[--g_saved_n];
    }
    return n;
}

static int gate_flag(const char *name)
{
    size_t n = strlen(name);
    return (n > 5 && !strcmp(name + n - 5, "_rank")) || !strncmp(name, "cf_ch_", 6) ||
           !strncmp(name, "uf_mp_", 6) || strstr(name, "_completed_") != NULL;
}

/* index of an unlock flag (name or number), -1 when unknown */
static int flag_lookup(const char *key)
{
    const unsigned char *t;
    int r, rows;
    if (*key >= '0' && *key <= '9') {
        r = atoi(key);
        return r > 0 && r < SD_FLAGS_COUNT ? r : -1;
    }
    if (!(t = find_table("mp/unlockFlags.csv")))
        return -1;
    rows = *(const int *)(t + 8);
    for (r = 0; r < rows; r++)
        if (!_stricmp(table_cell(t, r, 0), key)) {
            int idx = atoi(table_cell(t, r, 1));
            return idx > 0 && idx < SD_FLAGS_COUNT ? idx : -1;
        }
    return -1;
}

/* marketplace item id of a weapon (name or number), -1 when unknown */
static int item_lookup(const char *key)
{
    const unsigned char *t;
    int r, rows;
    if (*key >= '0' && *key <= '9')
        return atoi(key);
    if (!(t = find_table("mp/coMarketplaceItems.csv")))
        return -1;
    rows = *(const int *)(t + 8);
    for (r = 0; r < rows; r++)
        if (!_stricmp(table_cell(t, r, 1), key))
            return atoi(table_cell(t, r, 0));
    return -1;
}

static void stats_load_tables(void)
{
    const unsigned char *t = find_table("mp/rankTable.csv");
    int r, rows, n = 0;
    if (t) {
        rows = *(const int *)(t + 8);
        for (r = 0; r < rows; r++) {
            if (!strcmp(table_cell(t, r, 0), "maxrank")) {
                g_max_level = atoi(table_cell(t, r, 1)) + 1;
                g_rank_version = atoi(table_cell(t, r, 3));
            } else if (!strcmp(table_cell(t, r, 0), "maxprestige")) {
                g_max_prestige = atoi(table_cell(t, r, 1));
            }
        }
    }
    t = find_table("mp/unlockFlags.csv");
    if (t) {
        rows = *(const int *)(t + 8);
        for (r = 0; r < rows && n < SD_FLAGS_COUNT; r++) {
            int idx = atoi(table_cell(t, r, 1));
            if (idx > 0 && idx < SD_FLAGS_COUNT && gate_flag(table_cell(t, r, 0)))
                g_flag_index[n++] = (short)idx;
        }
        if (!g_all_flags && rows > 0 &&
            (g_all_flags = calloc((size_t)rows, sizeof *g_all_flags)) != NULL) {
            for (r = 0; r < rows; r++) {
                int idx = atoi(table_cell(t, r, 1));
                if (idx <= 0 || idx >= SD_FLAGS_COUNT)
                    continue;
                strncpy(g_all_flags[g_all_flag_n].name, table_cell(t, r, 0), KEY_LEN - 1);
                g_all_flags[g_all_flag_n].index = (short)idx;
                g_all_flag_n++;
            }
        }
    }
    g_flag_count = n;
    g_tables_ready = 1;
    out(BRAND_LOG_PREFIX "stats tables: max level %d, prestige %d, rank version %d, %d gate flags\n", g_max_level,
        g_max_prestige, g_rank_version, g_flag_count);
}

static void resolve_overrides(void)
{
    int i;
    if (!g_tables_ready)
        return;
    for (i = 0; i < g_ov_n; i++) {
        struct override *o = &g_ov[i];
        if (o->index != -1 || o->kind == OV_RAW)
            continue; /* resolved, or reported as unknown (-2) */
        o->index = o->kind == OV_FLAG ? flag_lookup(o->key) : item_lookup(o->key);
        if (o->index < 0) {
            out(BRAND_LOG_PREFIX "stats: unknown %s '%s', override ignored\n", o->kind == OV_FLAG ? "flag" : "weapon",
                o->key);
            o->index = -2; /* reported once */
        }
    }
}

static struct override *ov_find(int kind, const char *key, int index)
{
    int i;
    for (i = 0; i < g_ov_n; i++)
        if (g_ov[i].kind == kind && (kind == OV_RAW ? g_ov[i].index == index : !_stricmp(g_ov[i].key, key)))
            return &g_ov[i];
    return NULL;
}

/* ---- 3.19: wallet and field offsets ---- */
static int wallet_put(int id, int value)
{
    unsigned char *e = (unsigned char *)A(EA319_WALLET), *free_entry = NULL;
    int i;
    if (value < 0)
        return 0;
    for (i = 0; i < WALLET_ENTRIES; i++, e += 32) {
        if (e[0] == (unsigned char)id) {
            if (*(int *)(e + 4) == value)
                return 0;
            *(int *)(e + 4) = value;
            return 1;
        }
        if (!free_entry && e[0] == 0)
            free_entry = e;
    }
    if (!free_entry)
        return 0;
    memset(free_entry, 0, 32);
    free_entry[0] = (unsigned char)id;
    *(int *)(free_entry + 4) = value;
    return 1;
}

/* the engine's property setter, as sub_5118A0 calls it: eax = path elements, then path, value text, buffer
 * {pointer, size}, 0, secure */
static void prop_set_319(const char *const *path, int count, int value)
{
    struct { void *p; int size; } buf;
    char text[32];
    void *fn = (void *)A(EA319_PROP_SET);
    _snprintf(text, sizeof text - 1, "%d", value);
    text[sizeof text - 1] = 0;
    buf.p = sd_buf();
    buf.size = SD_SIZE;
    __asm {
        push 1
        push 0
        lea ecx, buf
        push ecx
        lea edx, text
        push edx
        push path
        mov eax, count
        call fn
        add esp, 14h
    }
}

/* the offset a property lives at: write a marker through the engine, see which bytes changed, put them back. The
 * marker is small (1, else 2 when the field already holds 1) so no range check in the engine's setter can object. */
static int probe_one_319(const char *name, const char *index, int *offset)
{
    unsigned char *b = sd_buf(), *copy = (unsigned char *)malloc(SD_SIZE);
    const char *path[2];
    int i, first = -1, marker;
    if (!copy)
        return 0;
    memcpy(copy, b, SD_SIZE);
    path[0] = name;
    path[1] = index;
    for (marker = 1; marker <= 2 && first < 0; marker++) {
        prop_set_319(path, index ? 2 : 1, marker);
        for (i = 0; i < SD_SIZE; i++)
            if (b[i] != copy[i]) {
                first = i;
                break;
            }
        memcpy(b, copy, SD_SIZE);
    }
    free(copy);
    if (first < 0)
        return 0;
    *offset = first;
    return 1;
}

/* game thread (cx_stats319probe) */
static void __cdecl cmd_probe_319(void)
{
    int ok = 1, f1 = 0, f2 = 0;
    __try {
        ok &= probe_one_319("rank", NULL, &o_rank);
        ok &= probe_one_319("experience", NULL, &o_experience);
        ok &= probe_one_319("prestige", NULL, &o_prestige);
        ok &= probe_one_319("rankVersion", NULL, &o_rankversion);
        ok &= probe_one_319("unlockFlagsNew", "1", &f1);
        ok &= probe_one_319("unlockFlagsNew", "2", &f2);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out(BRAND_LOG_PREFIX "stats offset probe faulted\n");
        ok = 0;
    }
    if (ok && f2 - f1 == 2)
        o_flags_new = f1 - 2;
    else
        ok = 0;
    if (ok) {
        InterlockedExchange(&g_offsets_ready_319, 1);
        out(BRAND_LOG_PREFIX "3.19 secure fields: rank +%d, experience +%d, prestige +%d, rankVersion +%d, unlockFlagsNew +%d\n",
            o_rank, o_experience, o_prestige, o_rankversion, o_flags_new);
    } else {
        InterlockedExchange(&g_offsets_ready_319, -1);
        out(BRAND_LOG_PREFIX "3.19 secure field offsets not found (rank %d, flags %d / %d); the stats overlay stays off\n",
            o_rank, f1, f2);
    }
}

/* one pass: write every wanted value, restore the rest. Returns values changed, -1 if the buffer is unreadable. */
static int stats_apply(void)
{
    int changed = 0, i;
    EnterCriticalSection(&g_lock);
    resolve_overrides();
    g_pass++;
    __try {
        unsigned char *b = sd_buf();
        if (g_stats_on) {
            changed += sd_put(b, o_rank, 4, g_level);
            if (g_experience >= 0)
                changed += sd_put(b, o_experience, 4, g_experience);
            changed += sd_put(b, o_prestige, 4, g_prestige);
            if (g_rank_version >= 0)
                changed += sd_put(b, o_rankversion, 4, g_rank_version);
            for (i = 0; g_flag_level > 0 && i < g_flag_count; i++) {
                int off = o_flags_new + 2 * g_flag_index[i];
                struct saved *s = saved_find(off);
                int base = s ? s->orig : sd_read(b, off, 2);
                if (base < g_flag_level) /* raise only: a flag already higher keeps its value */
                    changed += sd_put(b, off, 2, g_flag_level);
            }
            if (g_is319) {
                changed += wallet_put(1, g_cp);
                changed += wallet_put(2, g_coins);
            }
            for (i = 0; i < g_ov_n; i++) {
                const struct override *o = &g_ov[i];
                if (o->kind == OV_FLAG && o->index > 0)
                    changed += sd_put(b, o_flags_new + 2 * o->index, 2, o->value);
                else if (o->kind == OV_RAW)
                    changed += sd_put(b, o->index, o->size, o->value);
            }
        }
        changed += sd_release_unwanted(b);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        changed = -1;
    }
    LeaveCriticalSection(&g_lock);
    return changed;
}

/* weapon XP for an item the inventory has no record of (called from the item info stub) */
static int __cdecl weapon_xp_for(int id)
{
    int i;
    for (i = 0; i < g_ov_n; i++)
        if (g_ov[i].kind == OV_WEAPON && g_ov[i].index == id)
            return g_ov[i].value;
    return g_weapon_xp;
}

static __declspec(naked) void item_owned_tail(void)
{
    __asm {
        or ecx, 0FFFFFFFFh
        mov word ptr [eax + 4], 1
        mov [eax + 20h], ecx
        mov [eax + 24h], ebx
        mov [eax + 8], ecx
        mov [eax + 10h], ecx
        push eax
        push edx
        push dword ptr [eax]
        call weapon_xp_for
        add esp, 4
        mov ecx, eax
        pop edx
        pop eax
        mov [eax + 1Ch], ecx
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

static __declspec(naked) void item_owned_tail_319(void)
{
    __asm {
        or eax, 0FFFFFFFFh
        mov [edi], esi
        mov [edi + 18h], ebx
        mov [edi + 20h], ebx
        mov word ptr [edi + 4], 1
        mov [edi + 28h], eax
        mov [edi + 2Ch], ebx
        mov [edi + 8], eax
        mov [edi + 10h], eax
        mov [edi + 14h], ebx
        push eax
        push edx
        push esi
        call weapon_xp_for
        add esp, 4
        mov [edi + 1Ch], eax
        pop edx
        pop eax
        pop esi
        pop ebx
        mov esp, ebp
        pop ebp
        ret
    }
}

static int set_weapon_xp_patch(int on)
{
    unsigned char *p = (unsigned char *)A(g_is319 ? VA319_ITEM_OWNED_TAIL : VA_ITEM_OWNED_TAIL);
    const unsigned char *orig = g_is319 ? g_tail_orig_319 : g_tail_orig;
    size_t orig_len = g_is319 ? sizeof g_tail_orig_319 : sizeof g_tail_orig;
    void *target = g_is319 ? (void *)item_owned_tail_319 : (void *)item_owned_tail;
    unsigned char jmp[5];
    DWORD old;
    jmp[0] = 0xE9;
    *(int *)(jmp + 1) = (int)((uintptr_t)target - ((uintptr_t)p + 5));
    if (memcmp(p, orig, orig_len) != 0 && p[0] != 0xE9)
        return 0; /* unknown code at this address: wrong build */
    if (!VirtualProtect(p, orig_len, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    if (on)
        memcpy(p, jmp, sizeof jmp);
    else
        memcpy(p, orig, orig_len);
    VirtualProtect(p, orig_len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, orig_len);
    return 1;
}

static void stats_path(char *path, size_t n)
{
    _snprintf(path, n, "%sr1-mod_stats.txt", g_dir);
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int stats_set(const char *key, int v)
{
    if (!strcmp(key, "level"))
        g_level = clampi(v, 1, g_max_level);
    else if (!strcmp(key, "prestige"))
        g_prestige = clampi(v, 0, g_max_prestige);
    else if (!strcmp(key, "flags"))
        g_flag_level = clampi(v, 0, 32767);
    else if (!strcmp(key, "weaponxp"))
        g_weapon_xp = v < 0 ? 0 : v;
    else if (!strcmp(key, "xp"))
        g_experience = v < -1 ? -1 : v;
    else if (!strcmp(key, "cp"))
        g_cp = v < -1 ? -1 : v;
    else if (!strcmp(key, "coins"))
        g_coins = v < -1 ? -1 : v;
    else if (!strcmp(key, "enabled"))
        g_stats_on = v != 0;
    else
        return 0;
    return 1;
}

/* add or replace an override; remove = 1 drops it. Returns 0 on bad input. Caller holds g_lock. */
static int ov_set(int kind, const char *key, int size, int value, int remove)
{
    struct override *o;
    int index = -1;
    if (kind == OV_RAW) {
        index = atoi(key);
        if (index < 0 || (size != 1 && size != 2 && size != 4) || index + size > SD_SIZE)
            return 0;
    } else if (!*key || strlen(key) >= KEY_LEN) {
        return 0;
    }
    o = ov_find(kind, key, index);
    if (remove) {
        if (o)
            *o = g_ov[--g_ov_n];
        return 1;
    }
    if (!o) {
        if (g_ov_n == MAX_OVERRIDES)
            return 0;
        o = &g_ov[g_ov_n++];
        o->kind = kind;
        strcpy(o->key, kind == OV_RAW ? "" : key);
        o->index = index;
    }
    o->size = kind == OV_FLAG ? 2 : kind == OV_RAW ? size : 4;
    o->value = kind == OV_FLAG ? clampi(value, 0, 32767) : value;
    if (kind != OV_RAW)
        o->index = -1; /* resolved on the next pass */
    return 1;
}

/* r1-mod_stats.txt: "key value" lines (enabled, level, prestige, xp, flags, weaponxp), plus
 * "flag <name|index> <value>", "weapon <name|item id> <xp>" and "raw <offset> <bytes> <value>" */
static void stats_read_config(void)
{
    char path[MAX_PATH], line[256], key[32], name[KEY_LEN];
    FILE *f;
    int v, size;
    stats_path(path, sizeof path);
    f = fopen(path, "rb");
    if (!f)
        return;
    EnterCriticalSection(&g_lock);
    g_ov_n = 0;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "%31s", key) != 1)
            continue;
        if (!strcmp(key, "flag") && sscanf(line, "%*s %63s %d", name, &v) == 2)
            ov_set(OV_FLAG, name, 2, v, 0);
        else if (!strcmp(key, "weapon") && sscanf(line, "%*s %63s %d", name, &v) == 2)
            ov_set(OV_WEAPON, name, 4, v, 0);
        else if (!strcmp(key, "raw") && sscanf(line, "%*s %63s %d %d", name, &size, &v) == 3)
            ov_set(OV_RAW, name, size, v, 0);
        else if (sscanf(line, "%*s %d", &v) == 1)
            stats_set(key, v);
    }
    LeaveCriticalSection(&g_lock);
    fclose(f);
}

static void stats_write_config(void)
{
    char path[MAX_PATH];
    FILE *f;
    int i;
    stats_path(path, sizeof path);
    f = fopen(path, "wb");
    if (!f)
        return;
    EnterCriticalSection(&g_lock);
    fprintf(f, "enabled %d\nlevel %d\nprestige %d\nxp %d\nflags %d\nweaponxp %d\ncp %d\ncoins %d\n",
            (int)g_stats_on, g_level, g_prestige, g_experience, g_flag_level, g_weapon_xp, g_cp, g_coins);
    for (i = 0; i < g_ov_n; i++) {
        const struct override *o = &g_ov[i];
        if (o->kind == OV_FLAG)
            fprintf(f, "flag %s %d\n", o->key, o->value);
        else if (o->kind == OV_WEAPON)
            fprintf(f, "weapon %s %d\n", o->key, o->value);
        else
            fprintf(f, "raw %d %d %d\n", o->index, o->size, o->value);
    }
    LeaveCriticalSection(&g_lock);
    fclose(f);
}

void stats_startup(void)
{
    char noun[MAX_PATH];
    InitializeCriticalSection(&g_lock);
    g_is319 = g_engine && g_engine->build == BUILD_RETAIL_319;
    _snprintf(noun, sizeof noun, "%sr1-mod_nostats.txt", g_dir);
    if (GetFileAttributesA(noun) == INVALID_FILE_ATTRIBUTES) {
        g_stats_on = 1;
        stats_read_config();
        if (g_stats_on && !set_weapon_xp_patch(1))
            out(BRAND_LOG_PREFIX "item info tail not recognised, weapon levels not raised\n");
    }
}

void stats_profile_ready_319(void)
{
    InterlockedExchange(&g_profile_ready_319, 1);
}

DWORD WINAPI stats_thread(LPVOID unused)
{
    int i, first = 1;
    (void)unused;
    /* The lobby header asks for the level once, when it is built (Scaleform GetPlayerLevel -> 0x590720, the secure
     * "rank"), right after the profile arrives. Waiting 2 s after Demonware came up and then applying every 2 s let
     * it read the profile's own rank first: the header showed level 1 "Recruit" while everything else had 70
     * (2026-11-11). So the overlay goes in as soon as the profile is there, and is checked every 100 ms for the
     * first 20 s, when the profile can still be replaced by a download, then every 2 s. */
    if (g_is319) {
        /* the profile is writable once the onboarding step machine has run (onboarding.c); the offsets are probed
         * on the game thread */
        for (i = 0; i < 2400 && !g_profile_ready_319; i++)
            Sleep(50);
        Cbuf_AddText("cx_stats319probe\n");
        for (i = 0; i < 400 && !g_offsets_ready_319; i++)
            Sleep(50);
        if (g_offsets_ready_319 <= 0)
            return 0;
    } else {
        for (i = 0; i < 2400 && dw_live_state() != 2; i++)
            Sleep(50);
    }
    stats_load_tables();
    stats_read_config(); /* again, now that the table limits are known */
    for (i = 0;; i++) {
        int n = stats_apply();
        if (n > 0 && g_stats_on)
            out(BRAND_LOG_PREFIX "stats %s (level %d, prestige %d, flags >= %d, %d overrides, %d values)\n",
                first ? "applied" : "re-applied", g_level, g_prestige, g_flag_level, g_ov_n, n);
        if (n >= 0)
            first = 0;
        if (g_is319 && (i == 0 || (i >= 200) || (i % 20 == 0)))
            inv_sync_from_backend_319();
        Sleep(i < 200 ? 100 : 2000);
    }
}

/* print the live value at off and, when the overlay changed it, the profile's own value */
static void show_value(const char *what, int off, int size)
{
    struct saved *s;
    int live;
    EnterCriticalSection(&g_lock);
    s = saved_find(off);
    __try {
        live = sd_read(sd_buf(), off, size);
        if (s)
            out("  %s: %d (overlay; profile value %d)\n", what, live, s->orig);
        else
            out("  %s: %d\n", what, live);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("  %s: secure buffer not readable\n", what);
    }
    LeaveCriticalSection(&g_lock);
}

/* cx_stats find <text>: unlock flags whose name contains text, with their live values */
static void find_flags(const char *text)
{
    const unsigned char *t = find_table("mp/unlockFlags.csv");
    char lower[KEY_LEN], name[KEY_LEN];
    int r, rows, shown = 0;
    if (!t) {
        out("cx_stats: mp/unlockFlags.csv not loaded yet\n");
        return;
    }
    strncpy(lower, text, sizeof lower - 1);
    lower[sizeof lower - 1] = 0;
    _strlwr(lower);
    rows = *(const int *)(t + 8);
    for (r = 0; r < rows && shown < 200; r++) {
        int idx = atoi(table_cell(t, r, 1));
        strncpy(name, table_cell(t, r, 0), sizeof name - 1);
        name[sizeof name - 1] = 0;
        _strlwr(name);
        if (idx <= 0 || idx >= SD_FLAGS_COUNT || !strstr(name, lower))
            continue;
        show_value(table_cell(t, r, 0), o_flags_new + 2 * idx, 2);
        shown++;
    }
    out("%d flag(s)%s\n", shown, shown == 200 ? " (first 200)" : "");
}

static void usage(void)
{
    out("cx_stats [0|1]                       overlay off (restores the profile's values) or on\n"
        "cx_stats level N prestige N xp N flags N weaponxp N   blanket settings (xp -1 leaves XP alone)\n"
        "cx_stats flag <name|index> <value>   one unlock flag (any flag; 'clear' as value removes it)\n"
        "cx_stats weapon <name|item id> <xp>  one weapon's XP ('clear' removes it)\n"
        "cx_stats raw <offset> <1|2|4> <value> any secure field by byte offset ('clear' removes it)\n"
        "cx_stats item <id> <qty>             set consumable/collectible inventory count (live + backend)\n"
        "cx_stats itemadd <id> <delta>        add signed delta (+N / -N) to an inventory slot (live + backend)\n"
        "cx_stats invsync                     sync tracked consumable/collectible counts from backend\n"
        "cx_stats show [flag X | raw O B]     current settings, or a live value with its profile value\n"
        "cx_stats find <text>                 unlock flags whose name contains text, with values\n"
        "cx_stats clearall                    drop every flag/weapon/raw override\n");
}

static void print_status(void)
{
    int i;
    out("stats overlay: %s, level %d/%d, prestige %d/%d, xp %d, flags >= %d (%d gate flags), weapon xp %d\n",
        g_stats_on ? "on" : "off", g_level, g_max_level, g_prestige, g_max_prestige, g_experience, g_flag_level,
        g_flag_count, g_weapon_xp);
    EnterCriticalSection(&g_lock);
    for (i = 0; i < g_ov_n; i++) {
        const struct override *o = &g_ov[i];
        if (o->kind == OV_FLAG)
            out("  flag %s (index %d) = %d\n", o->key, o->index, o->value);
        else if (o->kind == OV_WEAPON)
            out("  weapon %s (item %d) xp = %d\n", o->key, o->index, o->value);
        else
            out("  raw +%d (%d bytes) = %d\n", o->index, o->size, o->value);
    }
    out("  %d value(s) currently replaced by the overlay; their profile values come back when it no longer "
        "sets them\n", g_saved_n);
    LeaveCriticalSection(&g_lock);
}

static void __cdecl cmd_cx_stats(void)
{
    int i, argc = Cmd_Argc(), changed = 0, ok = 1;
    const char *a1 = argc >= 2 ? Cmd_Argv(1) : "";
    if (!strcmp(a1, "help")) {
        usage();
        return;
    }
    if (!strcmp(a1, "find") && argc >= 3) {
        find_flags(Cmd_Argv(2));
        return;
    }
    if (!strcmp(a1, "show")) {
        if (argc >= 4 && !strcmp(Cmd_Argv(2), "flag")) {
            int idx = flag_lookup(Cmd_Argv(3));
            if (idx < 0)
                out("cx_stats: unknown flag '%s'\n", Cmd_Argv(3));
            else
                show_value(Cmd_Argv(3), o_flags_new + 2 * idx, 2);
        } else if (argc >= 5 && !strcmp(Cmd_Argv(2), "raw")) {
            int off = atoi(Cmd_Argv(3)), size = atoi(Cmd_Argv(4));
            if (off < 0 || (size != 1 && size != 2 && size != 4) || off + size > SD_SIZE)
                out("cx_stats: raw <offset 0..%d> <1|2|4>\n", SD_SIZE - 4);
            else
                show_value(Cmd_Argv(3), off, size);
        } else {
            print_status();
            show_value("rank", o_rank, 4);
            show_value("experience", o_experience, 4);
            show_value("prestige", o_prestige, 4);
        }
        return;
    }
    if (argc == 2 && (!strcmp(a1, "0") || !strcmp(a1, "1"))) {
        stats_set("enabled", atoi(a1));
        if (!set_weapon_xp_patch(g_stats_on))
            out("cx_stats: item info tail not recognised, weapon levels unchanged\n");
        changed = 1;
    } else if (!strcmp(a1, "clearall")) {
        EnterCriticalSection(&g_lock);
        g_ov_n = 0;
        LeaveCriticalSection(&g_lock);
        changed = 1;
    } else if (!strcmp(a1, "flag") || !strcmp(a1, "weapon")) {
        int kind = a1[0] == 'f' ? OV_FLAG : OV_WEAPON;
        if (argc < 4) {
            usage();
            return;
        }
        EnterCriticalSection(&g_lock);
        ok = ov_set(kind, Cmd_Argv(2), 0, atoi(Cmd_Argv(3)), !strcmp(Cmd_Argv(3), "clear"));
        LeaveCriticalSection(&g_lock);
        changed = ok;
    } else if (!strcmp(a1, "invsync")) {
        inv_sync_from_backend_319();
        out("cx_stats: synced tracked inventory counts from local backend\n");
        return;
    } else if (!strcmp(a1, "item") || !strcmp(a1, "itemadd")) {
        int is_delta = (strcmp(a1, "itemadd") == 0);
        int iid, val, after = -1, k;
        if (argc < 4) {
            usage();
            return;
        }
        iid = atoi(Cmd_Argv(2));
        val = atoi(Cmd_Argv(3));
        if (iid < 1 || iid > 0xFFFE) {
            out("cx_stats: item id must be 1..65534\n");
            return;
        }
        if (ctl_inventory_mutate(iid, val, is_delta, &after) && after >= 0) {
            inv_write_live_319(iid, after);
            for (k = 0; k < INV_TRACKED_COUNT; k++) {
                if (g_inv_items[k].item_id == iid)
                    g_inv_backend[k] = after;
            }
            out("cx_stats: item %d -> %d (live + backend synced)\n", iid, after);
        } else {
            int cur = inv_read_live_319(iid);
            int target = is_delta ? ((cur >= 0 ? cur : 0) + val) : val;
            if (target < 0)
                target = 0;
            if (target > 9999)
                target = 9999;
            inv_write_live_319(iid, target);
            out("cx_stats: item %d -> %d (live memory only; backend control channel unavailable)\n", iid, target);
        }
        return;
    } else if (!strcmp(a1, "raw")) {
        int clear = argc >= 4 && !strcmp(Cmd_Argv(argc - 1), "clear");
        if (argc < 5 && !clear) {
            usage();
            return;
        }
        EnterCriticalSection(&g_lock);
        ok = ov_set(OV_RAW, Cmd_Argv(2), clear ? 4 : atoi(Cmd_Argv(3)), clear ? 0 : atoi(Cmd_Argv(4)), clear);
        if (clear && !ok) /* clearing a raw entry: size does not matter */
            ok = ov_set(OV_RAW, Cmd_Argv(2), 1, 0, 1);
        LeaveCriticalSection(&g_lock);
        changed = ok;
    } else if (argc >= 3) {
        for (i = 1; i + 1 < argc; i += 2)
            if (!stats_set(Cmd_Argv(i), atoi(Cmd_Argv(i + 1)))) {
                out("cx_stats: unknown setting '%s' (cx_stats help)\n", Cmd_Argv(i));
                ok = 0;
            }
        changed = 1;
    } else if (argc == 2) {
        usage();
        return;
    }
    if (!ok)
        out("cx_stats: not changed (bad name, offset or size, or too many overrides)\n");
    if (changed) {
        stats_write_config();
        if (stats_apply() < 0)
            out("cx_stats: secure buffer not readable\n");
    }
    print_status();
}

/* ---- read-only view for the overlay's stats panel (render thread: no asset lookups, no engine calls) ---- */
void stats_get_view(struct stats_view *v)
{
    v->on = (int)g_stats_on;
    v->level = g_level;
    v->max_level = g_max_level;
    v->prestige = g_prestige;
    v->max_prestige = g_max_prestige;
    v->xp = g_experience;
    v->flags = g_flag_level;
    v->weapon_xp = g_weapon_xp;
    v->gate_flags = g_flag_count;
    v->overrides = g_ov_n;
    v->replaced = g_saved_n;
    v->tables = (int)g_tables_ready;
    v->cp = g_cp;
    v->coins = g_coins;
    v->has_wallet = g_is319;
}

int stats_get_inventory(struct stats_inv_row *rows, int max)
{
    int i, n = 0;
    if (!g_is319 || !rows || max <= 0)
        return 0;
    for (i = 0; i < INV_TRACKED_COUNT && n < max; i++) {
        rows[n].item_id = g_inv_items[i].item_id;
        rows[n].name = g_inv_items[i].name;
        rows[n].category = g_inv_items[i].category;
        rows[n].live = inv_read_live_319(g_inv_items[i].item_id);
        rows[n].backend = g_inv_backend_init ? g_inv_backend[i] : -1;
        n++;
    }
    return n;
}

/* unlock flags whose name contains text (case-insensitive), up to max: live value, the profile's own value when
 * the overlay replaced it (else -1) and the override's value (else -1) */
int stats_find_flags(const char *text, struct stats_flag_row *rows, int max)
{
    char lower[KEY_LEN], name[KEY_LEN];
    int i, n = 0;
    strncpy(lower, text ? text : "", sizeof lower - 1);
    lower[sizeof lower - 1] = 0;
    _strlwr(lower);
    for (i = 0; i < g_all_flag_n && n < max; i++) {
        struct saved *sv;
        int off = o_flags_new + 2 * g_all_flags[i].index, j;
        strcpy(name, g_all_flags[i].name);
        _strlwr(name);
        if (lower[0] && !strstr(name, lower))
            continue;
        strcpy(rows[n].name, g_all_flags[i].name);
        rows[n].index = g_all_flags[i].index;
        __try {
            rows[n].live = sd_read(sd_buf(), off, 2);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            rows[n].live = -1;
        }
        sv = saved_find(off); /* read without the lock: a stale answer only shows for one frame */
        rows[n].profile = sv ? sv->orig : -1;
        rows[n].override = -1;
        for (j = 0; j < g_ov_n; j++)
            if (g_ov[j].kind == OV_FLAG && g_ov[j].index == g_all_flags[i].index)
                rows[n].override = g_ov[j].value;
        n++;
    }
    return n;
}

void stats_register(void)
{
    if (g_is319)
        command_add("cx_stats319probe", cmd_probe_319);
    command_add("cx_stats", cmd_cx_stats);
}
