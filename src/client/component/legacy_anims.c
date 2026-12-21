/* ---- legacy (MW2 / IW4) weapon behaviour on 3.19.26.22 ----
 * Three switches, each set by the server (sent like the movement dvars), 0 = 3.19 as shipped, back to 0 in the lobby:
 *   bg_legacyTimings 1    (a) every 3.19 weapon that is an MW2 gun (its skins and attachment builds included) takes
 *                         MW2's times
 *   bg_legacyDoubleTap 1  (b) switching back to the gun being put away cancels the change and the gun is ready at
 *                         once (double tap)
 *   bg_legacyAnims 1      (d) a bolt-action reload rebolts the gun at rechamberBoltTime into the reload, as MW2 did, so
 *                         a reload cut after that point leaves the gun ready to fire;
 *                         (c) quick drop / quick raise play the gun's below-the-hip "_quick" clip where the bundle has
 *                         one; the normal drop / raise keep the over-the-shoulder putaway / pullout, as in MW2;
 *                         (e) any offhand (a throwing knife too) may cut a melee short, as in MW2
 *   bg_legacyTimings 1 or bg_legacyAnims 1: (f) switching to an MW2 gun is a quick drop only when MW2 calls it a pistol
 * codoMP_319 does (a), (b) and (d) in its own copy of the 3.19 weapon code, so prediction and server agree; (c) is the
 * client's view model only.
 *
 * (d) Rebolt by reload: MW2's PM_SetWeaponReloadAddAmmoDelay (retail 0x575C50) shortens a bolt-action's reload
 * delay to rechamberBoltTime while the bolt is pending (the hand's byte +3 of the weapon record), and the delayed
 * action sub_576850 then clears that byte (the bolt is done) before adding ammo later. 3.19 has the same pair
 * (0x423820, 0x424B30), but their test 0x4237C0 adds a rule: a gun with segmentedReload (+0xEF0) or any
 * rechamberTime (+0x83C, every bolt action) rebolts only in weaponstate 12 (a staged reload's end), so a magazine
 * reload never rebolts. With the dvar at 1 the rule is skipped at 0x4237E8 (the pending byte alone answers).
 * codoMP_319 skips it the same way in its copy (tools/r319/gen_pmweapon319.py FIXUP 4237C0).
 *
 * (e) Offhand out of a melee: 3.19's offhand check 0x429E10 refuses the offhand during a melee (weaponstate 13-15)
 * when the offhand's definition has +3847 set (the throwing knives and hatchets, semtex, C4, claymores, Betties;
 * frags and flashes do not), a rule MW2's PM_Weapon_CheckForOffHand (retail 0x579030) lacks, so a knife could be cut
 * with a frag but not with a throwing knife. With bg_legacyAnims at 1 the test at 0x429EB3 is skipped; codoMP_319
 * skips it in its copy (FIXUP 429E10).
 *
 * (f) Quick drop by class: switching to a weaponClass "pistol" gun makes the change a quick drop in both games (MW2
 * retail 0x575F70, 3.19 0x423CF0). 3.19 files the machine pistols (tmp, g18, pp2000) as pistols, MW2 as SMGs, so a
 * CheyTac -> TMP swap took the quick path (with (c), the below-the-hip clip and quickDropTime) where MW2 puts the
 * CheyTac away over the shoulder. With either switch at 1 the test at 0x423DDD asks MW2's class for an MW2 gun
 * (iw4t_gun[].pistol); codoMP_319 does the same (FIXUP 423CF0, CODOL_319SwitchQuickClass).
 *
 * (c) Holster clips: 3.19 fills the quick slots with the normal clips (cheytac slot 24 viewmodel_cheytac_pullout, 25
 * viewmodel_cheytac_putaway), as QA does. iw4_quick_xanims.bin (the 1.1.1.13 zones' "_quick" clips, built by
 * weapon_anims.c's R1XA loader; XAnimParts is 88 bytes in QA and 3.19 alike) has MW2's hip versions for the AA-12,
 * AK-47, AS50, Barrett, CheyTac, M1014, M16, SPAS-12 and Striker. 3.19's clip player sub_58CE50 (cdecl weapon, hand,
 * slot, blend) reads the hand's anim set at **((0x1C1D188[0x82C3B68] ^ 0x39641402) + 24 * hand + 4), the slot's clip
 * at +20 + 12 * slot (sub_58CDA0), and scales it to the weapon's time for the slot (dword_E57AD8: 24 -> +0x89C
 * quickRaiseTime, 25 -> +0x898 quickDropTime), so a swapped clip keeps the server's timing. Its entry is detoured:
 * with the dvar at 1, slot 24 / 25 gets "<clip>_quick" from the bundle before the clip plays. Swapped slots are put
 * back when the dvar goes to 0 and forgotten in the lobby (anim sets are rebuilt per map).
 *
 * (b) Switch back: MW2's PM_Weapon_CheckForChangeWeapon (retail 0x578BC0) hands a drop (weaponstate 3/4/5) to the gun
 * already held to sub_5777A0: offhand flag and pm_flags 0x200 cleared, every hand ready with no time and no delay,
 * then the idle clip (anim 1). 3.19's 0x425EE0 calls a new raise, sub_424470, at 0x4260DB instead, then restarts anim
 * 1 per hand only when the old weaponTime (ebx, +0x2C0) was above 1 (0x4260E3). With the dvar at 1 that call does
 * MW2's cancel and sets ebx to 2, so 3.19's own loop starts the idle clip on every hand.
 *
 * Why: the 3.19 weapon-state code is MW2's (switch, rechamber and offhand gates match, r1-mod private notes
 * iw4_weapon_behaviour.md), but its data is QA's tuning: reloadAddTime differs on 32 of 40 guns, the pumps lost
 * their bolt point, the CheyTac's quick raise is 500 ms instead of 250, sniper ADS-out 400 instead of 600, sprint out
 * faster on every gun (iw4_vs_319_times.md). MW2 trickshot binds count frames from MW2's values.
 *
 * How: every 250 ms while connected, walk the client's weapon definitions (bg_weaponDefs, dword_1988B50[1..2047]) and
 * write the times of iw4_weapon_times.h (generated by the private gen_iw4_timings.py; codoMP_319 includes the
 * same header and writes the same values into its own records, so prediction and server agree). A definition is
 * matched by name; an attachment build ("*a <base> <parts>", ids from 1224) by its base gun's name. Each written
 * record's own values are kept and written back when the dvar goes to 0 or the client returns to the lobby. A record
 * that changed under us (rebuilt, reloaded) is taken again on the next walk; an attachment build made from an already
 * written base gun gets the base gun's kept times as its own. Writes are single aligned ints, which
 * the game thread reads whole. Not overridden yet: the bool flags (segmentedReload, boltAction) and the likely
 * ADS-reload transition time (+0xC90). */
#include "std_include.h"
#include "game/game.h"
#include "utils/hook.h"
#include "component/components.h"
#include "component/iw4_weapon_times.h"

#define VA_DVAR_REG_INT 0x770940u /* 3.19 Dvar_RegisterInt (name, value, min, max, flags, desc) */
#define VA_CONNSTATE    0x76446B0u
#define CONNSTATE_ACTIVE 10 /* in a map (cx_frametime prints the state) */
#define VA_WEAPON_DEFS  0x1988B50u /* bg_weaponDefs: 2048 definition pointers */
#define WEAPON_SLOTS    2048
#define WEAPON_DEF_SIZE 4124
#define DVAR_VALUE      0x0C
#define DVAR_LATCHED    0x1C
#define TRACK_SIZE      4096 /* open addressing by definition pointer */
#define WALK_MS         250
#define VA_CHANGE_BACK  0x4260DBu /* in 0x425EE0: call sub_424470, the raise of the gun being put away */
#define VA_RAISE        0x424470u
#define VA_HAND_COUNT   0x433030u /* usercall eax = playerState: the last hand index (1 akimbo) */
#define VA_PLAY_CLIP    0x58CE50u /* cdecl (weapon, hand, slot, float blend): the view model's clip player */
#define VA_VM_TABLE     0x1C1D188u
#define VA_VM_KEY       0x82C3B68u
#define VM_XOR          0x39641402u
#define VA_CG_TABLE     0x1C1D188u
#define VA_CG_KEY       0x82C3B58u
#define CG_XOR          0xFBB2C97Au
#define SLOT_QUICK_RAISE 24
#define SLOT_QUICK_DROP  25
#define SLOT_EMPTY_DROP  27
#define MAX_HOLSTER_SWAPS 64
#define VA_REBOLT_NO    0x4237E2u /* pop esi; xor al, al; pop ebx; pop ebp; ret */
#define VA_REBOLT_RULE  0x4237E8u /* cmp byte ptr [ebx+0EF0h], 0 (7 bytes); then jnz 0x423800, 0x4237F1 */
#define VA_REBOLT_YES   0x4237FAu /* pop esi; mov al, 1; ... ret */
#define VA_REBOLT_STATE 0x423800u /* the weaponstate == 12 answer */
#define VA_REBOLT_TIME  0x4237F1u /* cmp dword ptr [ebx+83Ch], 0 */
#define VA_UPDATE_RELOAD_DELAY 0x423820u /* usercall (eax=hand, [esp+4]=ps): sets weaponDelay during reload */
#define VA_GET_WEAP_REC        0x4219F0u /* usercall (edx=weapon, esi=ps): weapon record ptr */
#define VA_RELOAD_END_CALL1    0x424E09u /* in sub_424CD0 (FinishReloadStart): call 0x423820 on entering state 12 */
#define VA_RELOAD_END_CALL2    0x424F90u /* in sub_424E50 (FinishReload): call 0x423820 on entering state 12 */
#define VA_SPLIT_CLIP_CALL     0x424442u /* in sub_424400 (sync_dual_ammo_on_raise): call 0x42C5D0 (cdecl) */
#define VA_SPLIT_CLIP_DUAL     0x42C5D0u /* int __cdecl (ps, int *new_w, int *old_w) */
#define VA_CLIP_SIZE           0x432E90u /* int __usercall (eax=weapon, [esp+4]=ps): effective single-hand clip size */
#define VA_OFFHAND_RULE 0x429EB3u /* cmp byte ptr [ecx+0F07h], 0; jz 0x429ED7 (9 bytes) */
#define VA_OFFHAND_OK   0x429ED7u /* the offhand goes ahead */
#define VA_OFFHAND_MELEE 0x429EBCu /* cmp eax, 0Dh: the melee-state test */
#define VA_QUICK_CLASS  0x423DDDu /* cmp dword ptr [eax+58Ch], 5; jnz 0x423DEA (9 bytes), eax = the new gun's record */
#define VA_QUICK_YES    0x423DE6u /* mov [ebp+a3], 1: a quick drop */
#define VA_QUICK_NO     0x423DEAu
#define DEF_WEAP_CLASS  0x58C

struct tracked {
    unsigned char *def;
    const char *name; /* the record's name pointer when it was taken */
    unsigned id;      /* its slot in bg_weaponDefs */
    int gun;          /* iw4t_gun index */
    int orig[IW4T_FIELDS];
    float orig_rate[2];
};

static unsigned char *g_dvar;      /* bg_legacyAnims: (c) hip holster clips, (d) rebolt by reload */
static unsigned char *g_timings;   /* bg_legacyTimings: (a) MW2's times */
static unsigned char *g_doubletap; /* bg_legacyDoubleTap: (b) the switch back */
static unsigned char *g_swapstyle; /* bg_weaponSwapStyle: 1 = hip holster quick swap clips */
static int g_installed;
static void *g_raise, *g_hand_count; /* rebased 0x424470, 0x433030 */
static int g_change_back;            /* the 0x4260DB call is ours */
static volatile LONG g_cancels;

struct holster_swap {
    void **entry;
    void *orig, *quick;
};
static const unsigned char g_play_prologue[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14};
static uintptr_t g_play_resume; /* VA_PLAY_CLIP + 6 */
static int g_holster_hooked, g_holster_clips;
static struct holster_swap g_holster[MAX_HOLSTER_SWAPS];
static volatile LONG g_holster_n, g_holster_played;
static const unsigned char g_rebolt_rule[7] = {0x80, 0xBB, 0xF0, 0x0E, 0x00, 0x00, 0x00};
static uintptr_t g_rebolt_no, g_rebolt_yes, g_rebolt_state, g_rebolt_time;
static int g_rebolt_hooked;
static void *g_update_reload_delay, *g_get_weap_rec;
static int g_reload_end_hooked;
static void *g_split_clip_dual, *g_clip_size;
static int g_split_clip_hooked;
static const unsigned char g_offhand_rule[9] = {0x80, 0xB9, 0x07, 0x0F, 0x00, 0x00, 0x00, 0x74, 0x1B};
static uintptr_t g_offhand_ok, g_offhand_melee;
static int g_offhand_hooked;
static const unsigned char g_quick_class[9] = {0x83, 0xB8, 0x8C, 0x05, 0x00, 0x00, 0x05, 0x75, 0x04};
static uintptr_t g_quick_yes, g_quick_no;
static int g_quick_hooked;
static volatile LONG g_quick_mw2; /* changes whose answer MW2's class decided */
static struct tracked g_track[TRACK_SIZE];
static int g_track_n;
static volatile LONG g_written, g_restored;
/* a slot's definition pointer whose record or name failed the pointer checks: skipped until the slot changes. Each
 * IsBad*Ptr miss is an access violation that the crash logger would see first (2026-11-18: ~6 per walk, 550k lines,
 * 127 MB of r1xo.log and a slow game) */
static unsigned char *g_skip[WEAPON_SLOTS];

static int dvar_value(void)
{
    return g_dvar ? *(volatile int *)(g_dvar + DVAR_VALUE) : 0;
}

static int swapstyle_value(void)
{
    return g_swapstyle ? *(volatile int *)(g_swapstyle + DVAR_VALUE) : 0;
}

static int holster_enabled(void)
{
    return dvar_value() == 1 || swapstyle_value() == 1;
}

static struct tracked *track_slot(unsigned char *def, int add)
{
    unsigned h = ((unsigned)(uintptr_t)def >> 4) * 2654435761u, k;
    for (k = 0; k < TRACK_SIZE; k++) {
        struct tracked *t = &g_track[(h + k) & (TRACK_SIZE - 1)];
        if (t->def == def)
            return t;
        if (!t->def) {
            if (!add || g_track_n >= TRACK_SIZE * 3 / 4)
                return NULL;
            t->def = def;
            g_track_n++;
            return t;
        }
    }
    return NULL;
}

/* the MW2 gun of a definition: its own name, or for an attachment build its base gun's (*base_def set);
 * -1 not an MW2 gun, -2 the base gun's record or name is not readable */
static int gun_of(const unsigned *table, const char *name, unsigned char **base_def)
{
    *base_def = NULL;
    if (name[0] == '*') {
        unsigned base = 0;
        unsigned char *bdef;
        const char *bname;
        if (sscanf(name, "%*s %u", &base) != 1 || !base || base >= WEAPON_SLOTS)
            return -1;
        bdef = (unsigned char *)table[base];
        if (!bdef || IsBadReadPtr(bdef, 4))
            return -2;
        bname = *(const char *const *)bdef;
        if (!bname || IsBadStringPtrA(bname, 96))
            return -2;
        if (bname[0] == '*')
            return -1;
        *base_def = bdef;
        return iw4t_find(bname);
    }
    return iw4t_find(name);
}


/* 3.19's ADS code reads the rates (+0xD08 in, +0xD0C out: 1 / ms, float), not the ms fields (+0xC28 / +0xC2C); the
 * definition loader derives them once. Writing only the times left every loaded gun on 3.19's ADS speed, while an
 * attachment build the client composes after the write derived MW2's (composed CheyTac out: client 1/600, server
 * 1/400: the zoom-out ran at two speeds; 2026-11-25). Both sides now write the rates with the times. */
#define IW4T_RATE_IN 0xD08
#define IW4T_RATE_OUT 0xD0C
static float iw4t_rate(int gun, unsigned ms_off)
{
    int f;
    for (f = 0; f < IW4T_FIELDS; ++f)
        if (iw4t_off319[f] == ms_off) return iw4t_gun[gun].ms[f] > 0 ? 1.0f / (float)iw4t_gun[gun].ms[f] : 0.0f;
    return 0.0f;
}

static int holds_iw4(const unsigned char *def, int gun)
{
    int f;
    for (f = 0; f < IW4T_FIELDS; f++)
        if (*(const int *)(def + iw4t_off319[f]) != iw4t_gun[gun].ms[f])
            return 0;
    if (iw4t_rate(gun, 0xC28) > 0.0f && *(const float *)(def + IW4T_RATE_IN) != iw4t_rate(gun, 0xC28))
        return 0;
    if (iw4t_rate(gun, 0xC2C) > 0.0f && *(const float *)(def + IW4T_RATE_OUT) != iw4t_rate(gun, 0xC2C))
        return 0;
    return 1;
}

static int is_writable_mem(const void *p, size_t len)
{
    MEMORY_BASIC_INFORMATION mbi;
    uintptr_t start = (uintptr_t)p, end = start + len;
    if (start < 0x10000 || end < start)
        return 0;
    while (start < end) {
        uintptr_t r_end;
        if (!VirtualQuery((const void *)start, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT)
            return 0;
        if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))
            return 0;
        if (!(mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            return 0;
        r_end = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (r_end <= start)
            return 0;
        start = r_end;
    }
    return 1;
}

static void walk_apply(void)
{
    const unsigned *table = (const unsigned *)A(VA_WEAPON_DEFS);
    unsigned i;
    g_fault_expected_tid = GetCurrentThreadId();
    for (i = 1; i < WEAPON_SLOTS; i++) {
        __try {
            unsigned char *def = (unsigned char *)table[i];
            const char *name;
            unsigned char *base_def;
            struct tracked *t, *base;
            int gun, f;
            if (!def || def == g_skip[i])
                continue;
            if (!is_writable_mem(def, WEAPON_DEF_SIZE)) {
                g_skip[i] = def;
                continue;
            }
            name = *(const char *const *)def;
            if (!name || (uintptr_t)name < 0x10000) {
                g_skip[i] = def;
                continue;
            }
            if ((gun = gun_of(table, name, &base_def)) < 0) {
                if (gun == -2)
                    g_skip[i] = def;
                continue;
            }
            t = track_slot(def, 0);
            if (t && t->name == name && t->gun == gun && holds_iw4(def, gun))
                continue;
            if (!t && !(t = track_slot(def, 1)))
                continue;
            t->name = name;
            t->id = i;
            t->gun = gun;
            /* an attachment build made from the already written base gun copied MW2's values: its own are the base
             * gun's kept ones (an attachment's change to such a time is not recovered) */
            base = base_def ? track_slot(base_def, 0) : NULL;
            for (f = 0; f < IW4T_FIELDS; f++) {
                int v = *(const int *)(def + iw4t_off319[f]);
                t->orig[f] = base && base->gun == gun && v == iw4t_gun[gun].ms[f] ? base->orig[f] : v;
                *(int *)(def + iw4t_off319[f]) = iw4t_gun[gun].ms[f];
            }
            for (f = 0; f < 2; f++) {
                unsigned roff = f ? IW4T_RATE_OUT : IW4T_RATE_IN;
                float want = iw4t_rate(gun, f ? 0xC2C : 0xC28), r = *(const float *)(def + roff);
                if (want <= 0.0f)
                    continue;
                t->orig_rate[f] = base && base->gun == gun && r == want ? base->orig_rate[f] : r;
                *(float *)(def + roff) = want;
            }
            InterlockedIncrement(&g_written);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            g_skip[i] = (unsigned char *)table[i];
        }
    }
    g_fault_expected_tid = 0;
}

/* the records' own times back, where the table still holds the record taken and it still holds the MW2 value */
static void restore_all(void)
{
    const unsigned *table = (const unsigned *)A(VA_WEAPON_DEFS);
    int k, f;
    g_fault_expected_tid = GetCurrentThreadId();
    for (k = 0; k < TRACK_SIZE; k++) {
        struct tracked *t = &g_track[k];
        if (!t->def)
            continue;
        __try {
            if ((unsigned char *)table[t->id] == t->def && is_writable_mem(t->def, WEAPON_DEF_SIZE) &&
                *(const char *const *)t->def == t->name) {
                for (f = 0; f < IW4T_FIELDS; f++)
                    if (*(const int *)(t->def + iw4t_off319[f]) == iw4t_gun[t->gun].ms[f])
                        *(int *)(t->def + iw4t_off319[f]) = t->orig[f];
                for (f = 0; f < 2; f++) {
                    unsigned roff = f ? IW4T_RATE_OUT : IW4T_RATE_IN;
                    float want = iw4t_rate(t->gun, f ? 0xC2C : 0xC28);
                    if (want > 0.0f && *(const float *)(t->def + roff) == want && t->orig_rate[f] > 0.0f)
                        *(float *)(t->def + roff) = t->orig_rate[f];
                }
                InterlockedIncrement(&g_restored);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    g_fault_expected_tid = 0;
    memset(g_track, 0, sizeof g_track);
    g_track_n = 0;
}

/* Diagnostic ring (cx_legacyanims log): the last view model clip plays and switch-back cancels with their time, to see
 * what the view model is asked to do around a double tap (a gun left in the drop pose after a cancel, 2026-11-20). */
#define LOG_SIZE 128
struct anim_event {
    DWORD tick;
    int kind; /* 1 clip play, 2 switch-back cancel */
    int weapon, hand, slot, a, b;
    float blend;
    char clip[48];
};
static struct anim_event g_log[LOG_SIZE];
static volatile LONG g_log_n;
static volatile LONG g_log_play_on;

static struct anim_event *log_next(int kind)
{
    LONG i = InterlockedIncrement(&g_log_n) - 1;
    struct anim_event *e = &g_log[i % LOG_SIZE];
    memset(e, 0, sizeof *e);
    e->tick = GetTickCount();
    e->kind = kind;
    return e;
}

/* (b) MW2's sub_5777A0 on every hand: ready, no time, no delay, and 3.19's instant-cut idle anim (2, 0.0 s blend in
 * sub_58DC50 instead of anim 1's 0.5 s blend); the offhand-in-use flag and pm_flags 0x200 cleared */
static void __cdecl cancel_change(unsigned char *ps, int last_hand)
{
    int hand;
    {
        struct anim_event *e = log_next(2);
        e->hand = last_hand;
        e->a = *(int *)(ps + 700 + 16); /* hand 0 weaponstate before the cancel */
        e->b = *(int *)(ps + 700 + 4);  /* its weaponTime */
        e->weapon = *(int *)(ps + 1016);
        e->slot = *(int *)(ps + 700); /* hand 0 anim word (id | toggle << 10) */
    }
    *(unsigned *)(ps + 1024) &= ~2u;
    *(unsigned *)(ps + 12) &= ~0x200u;
    for (hand = 0; hand <= last_hand && hand < 2; hand++) {
        unsigned char *h = ps + 700 + 28 * hand;
        *(int *)(h + 4) = 0;  /* weaponTime */
        *(int *)(h + 8) = 0;  /* weaponDelay */
        *(int *)(h + 16) = 0; /* weaponstate: ready */
        if (*(int *)(ps + 4) < 8) {
            unsigned cur = *(unsigned *)h;
            *(unsigned *)h = (((((cur >> 10) & 3u) + 1u) & 3u) << 10) | 2u;
        }
    }
    InterlockedIncrement(&g_cancels);
}

/* replaces call sub_424470 at 0x4260DB: stack [ret][pmove][state], esi = playerState, ebx = old weaponTime */
static __declspec(naked) void change_back_stub(void)
{
    __asm {
        push eax
        mov eax, g_doubletap
        cmp dword ptr [eax + DVAR_VALUE], 1
        pop eax
        jne l_raise
        mov eax, esi
        call dword ptr [g_hand_count]
        push eax
        push esi
        call cancel_change
        add esp, 8
        xor ebx, ebx
        ret
    l_raise:
        jmp dword ptr [g_raise]
    }
}

/* (c) before a clip plays: with the dvar at 1, a quick raise / quick drop gets the gun's hip clip */
static void log_play(int weapon, int hand, int slot, float blend)
{
    struct anim_event *e = log_next(1);
    e->weapon = weapon;
    e->hand = hand;
    e->slot = slot;
    e->blend = blend;
    __try {
        unsigned key = *(volatile unsigned *)A(VA_VM_KEY);
        unsigned base = ((volatile unsigned *)A(VA_VM_TABLE))[key] ^ VM_XOR;
        unsigned char **pp = hand >= 0 && hand <= 1 ? *(unsigned char ***)(base + 24u * (unsigned)hand + 4) : 0;
        if (pp && *pp && slot >= 0 && slot < 64) {
            const char *const *clip = *(const char *const **)(*pp + 20 + 12 * slot);
            const char *name = clip ? *clip : 0;
            if (name) {
                strncpy_s(e->clip, sizeof e->clip, name, _TRUNCATE);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static int is_quick_empty_drop(int hand)
{
    int quick = 0;
    __try {
        unsigned key = *(volatile unsigned *)A(VA_CG_KEY);
        if (key <= 7u) {
            const unsigned char *cg = (const unsigned char *)(((volatile unsigned *)A(VA_CG_TABLE))[key] ^ CG_XOR);
            if (cg && *(const int *)(cg + 700 + 28 * hand + 16) == 4)
                quick = 1;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return quick;
}

/* Resolve the MW2 below-the-hip "_quick" clip for a 3.19 weapon slot: first try "<current_clip>_quick" (keeps
 * attachment variants like m16_gl / aa12_grip), then fall back to the weapon's MW2 base name via gun_of() so 3.19
 * skins (e.g. cheytacair_mp -> viewmodel_cheytac_putaway_quick) and 1.1.1.13 bundle aliases (spas12_hb, ak47_tac)
 * still get their hip clip. */
static void *find_holster_clip(int weapon, int slot, const char *name)
{
    char want[160];
    size_t n = name ? strlen(name) : 0;
    void *quick;
    if (n && n + 7 <= sizeof want && !strstr(name, "_quick")) {
        memcpy(want, name, n);
        memcpy(want + n, "_quick", 7);
        if ((quick = weapon_anims_bundle_clip(want)) != NULL)
            return quick;
    }
    if (weapon > 0 && weapon < WEAPON_SLOTS) {
        const unsigned *table = (const unsigned *)A(VA_WEAPON_DEFS);
        const unsigned char *def = (const unsigned char *)table[weapon];
        if (def && !IsBadReadPtr(def, 4)) {
            const char *wname = *(const char *const *)def;
            unsigned char *base_def;
            int gun;
            if (wname && !IsBadStringPtrA(wname, 96) && (gun = gun_of(table, wname, &base_def)) >= 0) {
                const char *iw4 = iw4t_gun[gun].iw4;
                const char *act = slot == SLOT_QUICK_RAISE ? "pullout" : "putaway";
                _snprintf(want, sizeof want, "viewmodel_%s_%s_quick", iw4, act);
                want[sizeof want - 1] = 0;
                if ((quick = weapon_anims_bundle_clip(want)) != NULL)
                    return quick;
                if (!strcmp(iw4, "spas12")) {
                    _snprintf(want, sizeof want, "viewmodel_spas12_hb_%s_quick", act);
                    want[sizeof want - 1] = 0;
                    if ((quick = weapon_anims_bundle_clip(want)) != NULL)
                        return quick;
                } else if (!strcmp(iw4, "ak47")) {
                    _snprintf(want, sizeof want, "viewmodel_ak47_tac_%s_quick", act);
                    want[sizeof want - 1] = 0;
                    if ((quick = weapon_anims_bundle_clip(want)) != NULL)
                        return quick;
                }
            }
        }
    }
    return NULL;
}

static void __cdecl before_play(int weapon, int hand, int slot, float blend)
{
    void **entry, *clip, *quick;
    const char *name;
    unsigned key, base;
    int i, want_quick;
    if (g_log_play_on)
        log_play(weapon, hand, slot, blend);
    if ((slot != SLOT_QUICK_RAISE && slot != SLOT_QUICK_DROP && slot != SLOT_EMPTY_DROP) || hand < 0 || hand > 1)
        return;
    want_quick = holster_enabled() && (slot != SLOT_EMPTY_DROP || is_quick_empty_drop(hand));
    if (!want_quick && slot != SLOT_EMPTY_DROP)
        return;
    __try {
        unsigned char **pp;
        key = *(volatile unsigned *)A(VA_VM_KEY);
        base = ((volatile unsigned *)A(VA_VM_TABLE))[key] ^ VM_XOR;
        pp = *(unsigned char ***)(base + 24u * (unsigned)hand + 4);
        if (!pp || !*pp)
            return;
        entry = (void **)(*pp + 20 + 12 * slot);
        clip = *entry;
        if (!clip)
            return;
        if (!want_quick) {
            /* normal empty drop (weaponState == 3) or holster turned off: restore slot 27 to its original clip */
            for (i = 0; i < g_holster_n; i++)
                if (g_holster[i].entry == entry && clip == g_holster[i].quick) {
                    *entry = g_holster[i].orig;
                    return;
                }
            return;
        }
        for (i = 0; i < g_holster_n; i++)
            if (g_holster[i].entry == entry && (clip == g_holster[i].quick || clip == g_holster[i].orig)) {
                if (clip != g_holster[i].quick)
                    *entry = g_holster[i].quick;
                InterlockedIncrement(&g_holster_played);
                return;
            }
        name = *(const char *const *)clip; /* XAnimParts: name at +0 */
        if (!(quick = find_holster_clip(weapon, slot, name)) || g_holster_n >= MAX_HOLSTER_SWAPS)
            return;
        g_holster[g_holster_n].entry = entry;
        g_holster[g_holster_n].orig = clip;
        g_holster[g_holster_n].quick = quick;
        g_holster_n++;
        *entry = quick;
        InterlockedIncrement(&g_holster_played);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

/* the clip player's entry: [esp] ret, +4 weapon, +8 hand, +12 slot, +16 blend */
static __declspec(naked) void play_clip_stub(void)
{
    __asm {
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        call before_play
        add esp, 16
        push ebp
        mov ebp, esp
        sub esp, 0x14
        jmp dword ptr [g_play_resume]
    }
}

static int install_play_hook(void)
{
    unsigned char *p = (unsigned char *)A(VA_PLAY_CLIP);
    DWORD old;
    if (memcmp(p, g_play_prologue, sizeof g_play_prologue) || !VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    g_play_resume = (uintptr_t)p + 6;
    p[0] = 0xE9;
    *(int *)(p + 1) = (int)((uintptr_t)play_clip_stub - ((uintptr_t)p + 5));
    p[5] = 0x90;
    VirtualProtect(p, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 6);
    return 1;
}

/* the dvar went to 0: every swapped slot that still holds the hip clip gets its own clip back; in the lobby the
 * slots are only forgotten (the anim sets are rebuilt per map) */
static volatile LONG g_refreshes, g_refresh_changed; /* map entries, ids put right on the last one */

static void holster_restore(int forget_only)
{
    int i;
    for (i = 0; i < g_holster_n && !forget_only; i++)
        __try {
            if (*g_holster[i].entry == g_holster[i].quick)
                *g_holster[i].entry = g_holster[i].orig;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    g_holster_n = 0;
}

/* (d) in 0x4237C0 after the pending-bolt byte was found set (ebx = weapon definition): legacy answers true
 * only when iRechamberBoltTime (+0x844) > 0, so the 76 3.19 bolt-action guns with iRechamberBoltTime == 0 do not
 * get clamped to a 1 ms weaponDelay (frame-1 instant swap on reload). */
static __declspec(naked) void rebolt_rule_stub(void)
{
    __asm {
        push eax
        mov eax, g_dvar
        cmp dword ptr [eax + DVAR_VALUE], 1
        pop eax
        jne l_stock
        cmp dword ptr [ebx + 0x844], 0
        jle l_no
        jmp dword ptr [g_rebolt_yes]
    l_no:
        jmp dword ptr [g_rebolt_no]
    l_stock:
        cmp byte ptr [ebx + 0x0EF0], 0
        jne l_state
        jmp dword ptr [g_rebolt_time]
    l_state:
        jmp dword ptr [g_rebolt_state]
    }
}

static int install_rebolt_hook(void)
{
    unsigned char *p = (unsigned char *)A(VA_REBOLT_RULE);
    DWORD old;
    if (memcmp(p, g_rebolt_rule, sizeof g_rebolt_rule) || !VirtualProtect(p, 7, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    g_rebolt_no = A(VA_REBOLT_NO);
    g_rebolt_yes = A(VA_REBOLT_YES);
    g_rebolt_state = A(VA_REBOLT_STATE);
    g_rebolt_time = A(VA_REBOLT_TIME);
    p[0] = 0xE9;
    *(int *)(p + 1) = (int)((uintptr_t)rebolt_rule_stub - ((uintptr_t)p + 5));
    p[5] = p[6] = 0x90;
    VirtualProtect(p, 7, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 7);
    return 1;
}

/* (d2) call 0x423820 (update_reload_delay, eax=hand, [esp+4]=ps) on entering state 12 (WEAPON_RELOAD_END) in
 * 0x424CD0 and 0x424E50. IW4 (0x578460 / 0x578592) clears pending rechamber and never sets weaponDelay in state 12;
 * 3.19 set a mid-end reload delay that let state 12 trigger a bogus instant swap or cut WEAPON_RELOAD_END short. */
static __declspec(naked) void reload_end_delay_stub(void)
{
    __asm {
        push ecx
        mov ecx, g_dvar
        test ecx, ecx
        jz l_orig
        cmp dword ptr [ecx + DVAR_VALUE], 1
        jne l_orig
        pop ecx
        push esi
        push edi
        mov edi, eax
        mov esi, dword ptr [esp + 12]
        mov edx, dword ptr [esi + 0x3F8]
        call dword ptr [g_get_weap_rec]
        test eax, eax
        jz l_done
        mov byte ptr [eax + edi + 3], 0
    l_done:
        pop edi
        pop esi
        ret
    l_orig:
        pop ecx
        jmp dword ptr [g_update_reload_delay]
    }
}

/* (d3) call 0x42C5D0 (sub_42C5D0: split_clip_dual) inside 0x424400 (sync_dual_ammo_on_raise).
 * 3.19 re-splits ammo[0]+ammo[1] in half on every akimbo raise (intended for single<->dual transforming alt-mode
 * weapons sharing a clipIndex), which redistributed rounds across normal swaps and forced both hands to reload
 * when only one gun had been fired. Match codoMP_319's sync_dual_ammo_on_raise: only split when switching from
 * a single-wield mode on the same clipIndex, when ammoPerShot > 1 or a remainder is pending, or when hand 0
 * exceeds single-hand clip capacity. */
static int call_clip_size_319(int weapon, const unsigned char *ps)
{
    int res;
    __asm {
        push ps
        mov eax, weapon
        call dword ptr [g_clip_size]
        add esp, 4
        mov res, eax
    }
    return res;
}

static int __cdecl split_clip_dual_hook(unsigned char *ps, int *new_weap, int *old_weap)
{
    typedef int (__cdecl *split_fn_t)(unsigned char *, int *, int *);
    int nw = new_weap ? *new_weap : 0;
    int ow = old_weap ? *old_weap : 0;
    const unsigned *table = (const unsigned *)A(VA_WEAPON_DEFS);
    const unsigned char *ndef = (nw > 0 && nw < WEAPON_SLOTS) ? (const unsigned char *)table[nw] : NULL;
    const unsigned char *odef = (ow > 0 && ow < WEAPON_SLOTS) ? (const unsigned char *)table[ow] : NULL;
    if (ps && ndef) {
        int new_clip = *(const int *)(ndef + 2036);
        int old_clip = odef ? *(const int *)(odef + 2036) : -1;
        int old_single_shared = (odef != NULL && old_clip == new_clip && *(const unsigned char *)(odef + 3820) == 0);
        int step = *(const int *)(ndef + 2060);
        int prev_rem = *(const int *)(ps + 1352);
        int ammo0 = 0, ammo1 = 0, found = 0, i;
        for (i = 0; i < 15; ++i) {
            const int *slot = (const int *)(ps + 1172 + 12 * i);
            if (slot[0] == new_clip) {
                ammo0 = slot[1];
                ammo1 = slot[2];
                found = 1;
                break;
            }
        }
        if (!old_single_shared && step <= 1 && prev_rem <= 0) {
            int max_c = g_clip_size ? call_clip_size_319(nw, ps) : *(const int *)(ndef + 3688);
            if (!found || max_c <= 0 || ammo0 <= max_c)
                return ammo1;
        }
    }
    return ((split_fn_t)g_split_clip_dual)(ps, new_weap, old_weap);
}

/* (e) in 0x429E10 (ecx = the offhand's definition, eax = weaponstate): legacy lets the offhand through */
static __declspec(naked) void offhand_rule_stub(void)
{
    __asm {
        push eax
        mov eax, g_dvar
        cmp dword ptr [eax + DVAR_VALUE], 1
        pop eax
        je l_ok
        cmp byte ptr [ecx + 0x0F07], 0
        je l_ok
        jmp dword ptr [g_offhand_melee]
    l_ok:
        jmp dword ptr [g_offhand_ok]
    }
}

static int install_offhand_hook(void)
{
    unsigned char *p = (unsigned char *)A(VA_OFFHAND_RULE);
    DWORD old;
    int i;
    if (memcmp(p, g_offhand_rule, sizeof g_offhand_rule) || !VirtualProtect(p, 9, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    g_offhand_ok = A(VA_OFFHAND_OK);
    g_offhand_melee = A(VA_OFFHAND_MELEE);
    p[0] = 0xE9;
    *(int *)(p + 1) = (int)((uintptr_t)offhand_rule_stub - ((uintptr_t)p + 5));
    for (i = 5; i < 9; i++)
        p[i] = 0x90;
    VirtualProtect(p, 9, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 9);
    return 1;
}

/* (f) 1 when switching to def is a quick drop: 3.19's weaponClass pistol test, or with a legacy switch on, MW2's class
 * for an MW2 gun (the same answer as codoMP_319's CODOL_319SwitchQuickClass) */
static int __cdecl switch_quick_class(unsigned char *def)
{
    int pistol = 0, gun;
    unsigned char *base_def;
    const char *name;
    __try {
        pistol = *(const int *)(def + DEF_WEAP_CLASS) == 5;
        if (dvar_value() != 1 && !(g_timings && *(volatile int *)(g_timings + DVAR_VALUE) == 1))
            return pistol;
        name = *(const char *const *)def;
        if (name && (gun = gun_of((const unsigned *)A(VA_WEAPON_DEFS), name, &base_def)) >= 0) {
            pistol = iw4t_gun[gun].pistol;
            InterlockedIncrement(&g_quick_mw2);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return pistol;
}

static __declspec(naked) void quick_class_stub(void)
{
    __asm {
        push eax
        call switch_quick_class
        add esp, 4
        test eax, eax
        jnz l_quick
        jmp dword ptr [g_quick_no]
    l_quick:
        jmp dword ptr [g_quick_yes]
    }
}

static int install_quick_class_hook(void)
{
    unsigned char *p = (unsigned char *)A(VA_QUICK_CLASS);
    DWORD old;
    int i;
    if (memcmp(p, g_quick_class, sizeof g_quick_class) || !VirtualProtect(p, 9, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    g_quick_yes = A(VA_QUICK_YES);
    g_quick_no = A(VA_QUICK_NO);
    p[0] = 0xE9;
    *(int *)(p + 1) = (int)((uintptr_t)quick_class_stub - ((uintptr_t)p + 5));
    for (i = 5; i < 9; i++)
        p[i] = 0x90;
    VirtualProtect(p, 9, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 9);
    return 1;
}

/* (g) weapnext / weapprev (3.19 0x594980) only reach weapons up to the SECOND filled slot of the cycled types: the
 * slot scan counts matches (cmp eax, 2 at 0x594B55) and stores the second one as the highest slot a switch may land
 * on. That made a class's third weapon (swordWpn: nailbat_mp, swords) replace the secondary. The count limit is raised
 * to 127 so the scan never finishes early and the cap stays at its start value 15 (every slot). */
static int install_cycle_cap_patch(void)
{
    static const unsigned char expect[] = {0x83, 0xF8, 0x02, 0x7D, 0x0B};
    unsigned char *p = (unsigned char *)A(0x594B55u);
    DWORD old;
    if (memcmp(p, expect, sizeof expect) || !VirtualProtect(p + 2, 1, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    p[2] = 0x7F;
    VirtualProtect(p + 2, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return 1;
}

/* (h) weapprev (key 2) cycled type 0 only, weapnext (key 1) types 0 and 6, so the class melee weapon (inventoryType 6)
 * took three presses of the one key from the primary (primary -> secondary -> melee). 3.19 has no bind for it. The
 * second inventory type of the scan (0x594AC8: eax = (a4 ? 0 : 6), built as "neg; sbb; and eax, -6; add eax, 6") is
 * made 6 for both directions: from the primary key 1 now goes to the secondary and key 2 to the melee weapon, one press
 * each, and both keys walk the same ring in opposite directions. Without a melee weapon nothing changes. */
static int install_prev_melee_patch(void)
{
    /* 0x594ACB..0x594ADB: neg eax; sbb eax, eax; and eax, -6; mov dword ptr [ebp-28h], 0; add eax, 6 */
    static const unsigned char expect[] = {
        0xF7, 0xD8, 0x1B, 0xC0, 0x83, 0xE0, 0xFA,
        0xC7, 0x45, 0xD8, 0x00, 0x00, 0x00, 0x00,
        0x83, 0xC0, 0x06
    };
    unsigned char *p = (unsigned char *)A(0x594ACBu);
    DWORD old;
    if (memcmp(p, expect, sizeof expect) || !VirtualProtect(p + 6, 1, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    p[6] = 0x00; /* and eax, 0: the added 6 is then the type for both directions */
    VirtualProtect(p + 6, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof expect);
    return 1;
}

static unsigned weapon_table_fingerprint(void)
{
    const unsigned *table = (const unsigned *)A(VA_WEAPON_DEFS);
    unsigned h = 2166136261u, i;
    __try {
        for (i = 1; i < WEAPON_SLOTS; i++)
            h = (h ^ table[i]) * 16777619u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return h;
}

/* called by keep_thread_319 every 50 ms */
void legacy_anims_keep(void)
{
    static int was_connected, was_active, was_timings;
    static DWORD last_walk;
    static unsigned last_fp;
    int state;
    if (g_installed <= 0)
        return;
    __try {
        state = *(volatile int *)A(VA_CONNSTATE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    if (state > 0) {
        was_connected = 1;
        if (state >= CONNSTATE_ACTIVE && !was_active) {
            /* in a map (a join or a map change): the bundle clips' names may have lost their ids in the load
             * (weapon_anims_bundle_refresh), and the anim sets the swapped slots lived in were rebuilt */
            int checked = 0, changed = g_holster_clips > 0 ? weapon_anims_bundle_refresh(&checked) : 0;
            InterlockedExchange(&g_refresh_changed, changed);
            InterlockedIncrement(&g_refreshes);
            holster_restore(1);
            last_fp = 0; /* force a fresh weapon-table walk on map entry */
            if (changed)
                out(BRAND_LOG_PREFIX "legacy hip clips: %d of %d name id(s) had changed in the map load, claimed again\n",
                    changed, checked);
        }
        was_active = state >= CONNSTATE_ACTIVE;
        if (*(volatile int *)(g_timings + DVAR_VALUE) == 1) {
            DWORD now = GetTickCount();
            if (!was_timings || now - last_walk >= WALK_MS) {
                unsigned fp = weapon_table_fingerprint();
                last_walk = now;
                if (!was_timings || fp != last_fp) {
                    last_fp = fp;
                    walk_apply();
                }
            }
            was_timings = 1;
        } else {
            was_timings = 0;
            last_fp = 0;
            if (g_track_n)
                restore_all();
        }
        if (!holster_enabled() && g_holster_n)
            holster_restore(0);
    } else if (was_connected) {
        /* back in the lobby: the next server may not send it */
        was_connected = 0;
        was_active = 0;
        was_timings = 0;
        last_fp = 0;
        memset(g_skip, 0, sizeof g_skip); /* records are rebuilt per map */
        *(int *)(g_dvar + DVAR_VALUE) = *(int *)(g_dvar + DVAR_LATCHED) = 0;
        *(int *)(g_timings + DVAR_VALUE) = *(int *)(g_timings + DVAR_LATCHED) = 0;
        *(int *)(g_doubletap + DVAR_VALUE) = *(int *)(g_doubletap + DVAR_LATCHED) = 0;
        if (g_swapstyle)
            *(int *)(g_swapstyle + DVAR_VALUE) = *(int *)(g_swapstyle + DVAR_LATCHED) = 0;
        if (g_track_n)
            restore_all();
        holster_restore(1);
    }
}

/* cx_legacyanims                 the dvar, records written, and the held definitions' times for one gun
 * cx_legacyanims <weapon>        a weapon's overridden times now, with MW2's value beside each
 * cx_legacyanims install         register bg_legacyAnims (queued once at start, on the game thread: Dvar_Register*
 *                                keeps state in the caller's TLS) */
static void __cdecl cmd_cx_legacyanims(void)
{
    if (Cmd_Argc() >= 2 && !strcmp(Cmd_Argv(1), "install")) {
        typedef unsigned char *(__cdecl *reg_int_t)(const char *, int, int, int, int, const char *);
        if (g_installed)
            return;
        g_dvar = ((reg_int_t)A(VA_DVAR_REG_INT))("bg_legacyAnims", 0, 0, 1, 0,
                                                 "Legacy (MW2) weapon behaviour: rebolt by reload, hip quick drop / raise "
                                                 "clips (set by the server)");
        g_timings = ((reg_int_t)A(VA_DVAR_REG_INT))("bg_legacyTimings", 0, 0, 1, 0,
                                                    "Legacy (MW2) weapon times for MW2 guns (set by the server)");
        g_doubletap = ((reg_int_t)A(VA_DVAR_REG_INT))("bg_legacyDoubleTap", 0, 0, 1, 0,
                                                      "Legacy (MW2) double tap: the gun being put away is ready at once "
                                                      "when switched back to (set by the server)");
        g_swapstyle = ((reg_int_t)A(VA_DVAR_REG_INT))("bg_weaponSwapStyle", 0, 0, 1, 0,
                                                      "Legacy (MW2) weapon swap style: below-the-hip quick holster clips "
                                                      "(set by the server)");
        g_installed = g_dvar && g_timings && g_doubletap ? 1 : -1;
        if (g_installed < 0) {
            out(BRAND_LOG_PREFIX "bg_legacyAnims / bg_legacyTimings / bg_legacyDoubleTap could not be registered\n");
            return;
        }
        g_hand_count = (void *)A(VA_HAND_COUNT);
        g_get_weap_rec = (void *)A(VA_GET_WEAP_REC);
        g_clip_size = (void *)A(VA_CLIP_SIZE);
        g_change_back = patch_call(VA_CHANGE_BACK, VA_RAISE, change_back_stub, &g_raise);
        g_holster_clips = weapon_anims_load_bundle("iw4_quick_xanims.bin");
        g_holster_hooked = install_play_hook();
        g_rebolt_hooked = install_rebolt_hook();
        g_reload_end_hooked = patch_call(VA_RELOAD_END_CALL1, VA_UPDATE_RELOAD_DELAY, reload_end_delay_stub, &g_update_reload_delay) +
                              patch_call(VA_RELOAD_END_CALL2, VA_UPDATE_RELOAD_DELAY, reload_end_delay_stub, &g_update_reload_delay);
        g_split_clip_hooked = patch_call(VA_SPLIT_CLIP_CALL, VA_SPLIT_CLIP_DUAL, split_clip_dual_hook, &g_split_clip_dual);
        g_offhand_hooked = install_offhand_hook();
        g_quick_hooked = install_quick_class_hook();
        if (!install_prev_melee_patch())
            out(BRAND_LOG_PREFIX "weapprev melee slot NOT patched (0x594ACB not recognised)\n");
        if (!install_cycle_cap_patch())
            out(BRAND_LOG_PREFIX "weapon cycle cap (third weapon slot) NOT patched (0x594B55 not recognised)\n");
        if (!g_quick_hooked)
            out(BRAND_LOG_PREFIX "legacy quick drop by MW2 class NOT hooked (0x423DDD not recognised)\n");
        if (!g_offhand_hooked)
            out(BRAND_LOG_PREFIX "bg_legacyAnims: offhand out of a melee NOT hooked (0x429EB3 not recognised)\n");
        if (!g_rebolt_hooked)
            out(BRAND_LOG_PREFIX "bg_legacyAnims: rebolt-by-reload NOT hooked (0x4237E8 not recognised)\n");
        if (g_reload_end_hooked != 2)
            out(BRAND_LOG_PREFIX "bg_legacyAnims: reload-end delay sites hooked %d/2\n", g_reload_end_hooked);
        if (!g_split_clip_hooked)
            out(BRAND_LOG_PREFIX "akimbo clip split NOT hooked (0x424442 not recognised)\n");
        out(BRAND_LOG_PREFIX "bg_legacyAnims ready (%d MW2 guns, %d 3.19 names; switch-back cancel %s; %d hip holster clip(s), "
            "clip player %s)\n", IW4T_GUNS, IW4T_NAMES, g_change_back ? "hooked" : "NOT hooked: call site not recognised",
            g_holster_clips, g_holster_hooked ? "hooked" : "NOT hooked: prologue not recognised");
        return;
    }
    if (g_installed <= 0) {
        out("cx_legacyanims: not installed\n");
        return;
    }
    if (Cmd_Argc() >= 2 && !_stricmp(Cmd_Argv(1), "trace")) {
        if (Cmd_Argc() >= 3)
            InterlockedExchange(&g_log_play_on, atoi(Cmd_Argv(2)) != 0);
        out("cx_legacyanims trace: %s\n", g_log_play_on ? "on" : "off");
        return;
    }
    if (Cmd_Argc() >= 2) {
        const unsigned *table = (const unsigned *)A(VA_WEAPON_DEFS);
        unsigned i;
        for (i = 1; i < WEAPON_SLOTS; i++) {
            __try {
                const unsigned char *def = (const unsigned char *)table[i];
                const char *name;
                unsigned char *base_def;
                int gun, f;
                if (!def || IsBadReadPtr(def, WEAPON_DEF_SIZE))
                    continue;
                name = *(const char *const *)def;
                if (!name || IsBadStringPtrA(name, 96) || strcmp(name, Cmd_Argv(1)))
                    continue;
                gun = gun_of(table, name, &base_def);
                out("%s (weapon %u)%s%s\n", name, i, gun >= 0 ? ", MW2 gun " : ", not an MW2 gun",
                    gun >= 0 ? iw4t_gun[gun].iw4 : "");
                for (f = 0; f < IW4T_FIELDS; f++)
                    if (gun >= 0)
                        out("  %-20s %5d   MW2 %5d\n", iw4t_field[f], *(const int *)(def + iw4t_off319[f]),
                            iw4t_gun[gun].ms[f]);
                    else
                        out("  %-20s %5d\n", iw4t_field[f], *(const int *)(def + iw4t_off319[f]));
                return;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }
        out("cx_legacyanims: no weapon %s\n", Cmd_Argv(1));
        return;
    }
    out("bg_legacyTimings %d: %d definition(s) hold MW2 times; %ld written, %ld restored so far\n",
        *(int *)(g_timings + DVAR_VALUE), g_track_n, g_written, g_restored);
    out("bg_legacyDoubleTap %d: switch-back cancel %s, %ld cancelled changes\n", *(int *)(g_doubletap + DVAR_VALUE),
        g_change_back ? "hooked" : "not hooked", g_cancels);
    out("bg_legacyAnims %d, bg_weaponSwapStyle %d: rebolt by reload %s, offhand out of a melee %s\n",
        dvar_value(), swapstyle_value(),
        g_rebolt_hooked ? "hooked" : "not hooked", g_offhand_hooked ? "hooked" : "not hooked");
    out("quick drop by MW2 class: %s, %ld change(s) decided by MW2's class\n", g_quick_hooked ? "hooked" : "not hooked",
        g_quick_mw2);
    out("hip holster: %d clip(s) in the bundle, clip player %s, %ld played, %ld slot(s) swapped now\n", g_holster_clips,
        g_holster_hooked ? "hooked" : "not hooked", g_holster_played, g_holster_n);
    out("hip holster names: claimed again on %ld map entr%s, %ld id(s) had changed on the last\n", g_refreshes,
        g_refreshes == 1 ? "y" : "ies", g_refresh_changed);
}

void legacy_anims_register(void)
{
    command_add("cx_legacyanims", cmd_cx_legacyanims);
}

void legacy_anims_start(void)
{
    Cbuf_AddText("cx_legacyanims install\n");
}
