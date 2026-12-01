/* ---- the player's card in other players' killcams (CoD Online 3.19) ----
 * A killcam's playercard (HUD_PlayerCardView, sub_6F2720) shows the killer's rank, prestige, emblem, title,
 * background, name colour and frame. The 'L <client> <slot>' server command copies them into the card slot
 * (sub_7C31B0) from that client's clientinfo, and cgame fills the clientinfo from the client's snapshot entry
 * (0x54BD4A..0x54BE1E). Fields of the 87-field client table (0xDA8078): 43 rank (+68, 8 bits, the rankTable row),
 * 49 prestige (+72, 8), 51 icon (+128, 10, row of mp/callsignIcon.csv), 52 title (+132, 10, mp/callsignTitle.csv),
 * 53 background (+136, 11, mp/callsignBackground.csv), 54 nameplate (+140, 10, mp/callsignNameplate.csv: the name
 * colour, sub_7C3410) and 55 frame (+144, 10, mp/callsignFrame.csv).
 *
 * The server has none of these for a 3.19 player: its gametype scripts read a stand-in profile, and the 3.19
 * playerdata keeps the card as marketplace item ids (some of them obfuscated). So the client says its own: once it
 * is in a match it sends "r1card <rank> <prestige> <icon> <title> <background> <nameplate> <frame>" (table rows) to
 * the server, which puts them in its client entry (r1-server ClientCommand "r1card"), and again when any changes.
 * The values come from the game's own getters: rank sub_50C390 (secure "rank" - 1), prestige sub_512120("prestige",
 * 1), the card items sub_50C5F0 / 50C720 / 50C850 / 50C980 / 50CA70 (they undo the obfuscation); an item's name is
 * its marketplace record's string 2 (sub_660C90), and its row is the row whose column 0 is that name, as
 * sub_7C33D0 does for the nameplate. */
#include "std_include.h"
#include "game/game.h"
#include "component/components.h"

#define EA319_RANK        0x50C390u /* int (void): 0-based rank */
#define EA319_SECURE_INT  0x512120u /* int (const char *name, int secure) */
#define EA319_CARD_ICON   0x50C5F0u /* int (void): item ids */
#define EA319_CARD_TITLE  0x50C720u
#define EA319_CARD_BG     0x50C850u
#define EA319_CARD_PLATE  0x50C980u
#define EA319_CARD_FRAME  0x50CA70u
#define EA319_ITEM_SLOTS  0x779584Cu /* u16[]: per-thousand offsets */
#define EA319_ITEM_NSLOT  0x7795848u
#define EA319_ITEM_INDEX  0x7795844u /* u16 *: slot -> record */
#define EA319_ITEM_NREC   0x7795840u
#define EA319_ITEM_RECS   0x779583Cu /* 40-byte records: [1] byte 1 = type, [2] = name */
#define EA319_ASSET_FIND  0x49CA70u  /* cdecl entry (type, name), lookup only */
#define ASSET_STRINGTABLE 37
#define CONNSTATE_ACTIVE  10

enum { C_RANK, C_PRESTIGE, C_ICON, C_TITLE, C_BG, C_PLATE, C_FRAME, C_COUNT };
static const struct { unsigned getter, type, bits; const char *table; } g_parts[C_COUNT] = {
    {EA319_RANK, 0, 8, NULL},
    {0, 0, 8, NULL},
    {EA319_CARD_ICON, 9, 10, "mp/callsignIcon.csv"},
    {EA319_CARD_TITLE, 10, 10, "mp/callsignTitle.csv"},
    {EA319_CARD_BG, 11, 11, "mp/callsignBackground.csv"},
    {EA319_CARD_PLATE, 12, 10, "mp/callsignNameplate.csv"},
    {EA319_CARD_FRAME, 13, 10, "mp/callsignFrame.csv"},
};

static int g_enabled = 1;
static int g_sent[C_COUNT];
static int g_have_sent;     /* this connection already got a line */
static unsigned g_frames;
static long g_lines;

static const unsigned *item_record(unsigned id)
{
    unsigned short slot;
    unsigned index;
    if (!id || id > 0xFFFEu)
        return NULL;
    slot = (unsigned short)(id % 1000 + ((const unsigned short *)A(EA319_ITEM_SLOTS))[id / 1000]);
    if (slot >= *(const unsigned *)A(EA319_ITEM_NSLOT))
        return NULL;
    index = ((const unsigned short *)*(const unsigned *)A(EA319_ITEM_INDEX))[slot];
    if (!index || index >= *(const unsigned *)A(EA319_ITEM_NREC))
        return NULL;
    return (const unsigned *)(*(const unsigned *)A(EA319_ITEM_RECS) + 40 * index);
}

/* the row of `table` whose column 0 is `name`; 0 (the default row) when there is none */
static int table_row(const char *table, const char *name)
{
    typedef unsigned char *(__cdecl *find_t)(int, const char *);
    const unsigned char *entry = ((find_t)A(EA319_ASSET_FIND))(ASSET_STRINGTABLE, table), *t;
    int cols, rows, r;
    const char *const *cells;
    if (!entry || !entry[16] || !name || !name[0])
        return 0;
    t = *(const unsigned char *const *)(entry + 8);
    if (!t)
        return 0;
    cols = *(const int *)(t + 4);
    rows = *(const int *)(t + 8);
    cells = *(const char *const *const *)(t + 12);
    if (cols <= 0 || rows <= 0 || !cells)
        return 0;
    for (r = 0; r < rows; r++) {
        const char *cell = cells[2 * r * cols]; /* 8-byte cells: string, hash */
        if (cell && !_stricmp(cell, name))
            return r;
    }
    return 0;
}

/* -> 1 with this player's values in v, 0 when the profile is not readable */
static int read_card(int v[C_COUNT])
{
    int i;
    __try {
        v[C_RANK] = ((int(__cdecl *)(void))A(EA319_RANK))();
        v[C_PRESTIGE] = ((int(__cdecl *)(const char *, int))A(EA319_SECURE_INT))("prestige", 1);
        for (i = C_ICON; i < C_COUNT; i++) {
            unsigned id = (unsigned)((int(__cdecl *)(void))A(g_parts[i].getter))() & 0xFFFFu;
            const unsigned *rec = item_record(id);
            const char *name = rec && ((rec[1] >> 8) & 0xFFu) == g_parts[i].type ? (const char *)(uintptr_t)rec[2]
                                                                                    : NULL;
            v[i] = name && !IsBadReadPtr(name, 4) ? table_row(g_parts[i].table, name) : 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    for (i = 0; i < C_COUNT; i++)
        if (v[i] < 0 || v[i] >= (1 << g_parts[i].bits))
            v[i] = 0;
    return 1;
}

static void send_card(const int v[C_COUNT])
{
    char line[128];
    _snprintf(line, sizeof line - 1, "cmd r1card %d %d %d %d %d %d %d\n", v[C_RANK], v[C_PRESTIGE], v[C_ICON],
              v[C_TITLE], v[C_BG], v[C_PLATE], v[C_FRAME]);
    line[sizeof line - 1] = 0;
    Cbuf_AddText(line);
    memcpy(g_sent, v, sizeof g_sent);
    g_have_sent = 1;
    g_lines++;
}

/* main thread, every frame (render.c): the first line a second into a match, then a check every ~5 s */
void card319_frame(int connstate)
{
    int v[C_COUNT];
    if (connstate != CONNSTATE_ACTIVE) {
        g_have_sent = 0; /* a new connection or map: the server's entry starts empty */
        g_frames = 0;
        return;
    }
    if (!g_enabled || ++g_frames < 60 || (g_have_sent && g_frames % 300))
        return;
    if (!read_card(v) || (g_have_sent && !memcmp(v, g_sent, sizeof g_sent)))
        return;
    send_card(v);
}

/* what this client received: every valid clientinfo's card fields (cg + 0x180C50 + 1104 * n; +0 valid, +8 client,
 * +0x9C rank, +0xA0 prestige, +0x3C0 icon, +0x3C4 title, +0x3C8 background, +0x3CC nameplate, +0x3D0 frame) */
#define CG319_TABLE 0x1C1D188u
#define CG319_KEY   0x82C3B58u
#define CG319_XOR   0xFBB2C97Au
#define CG319_CI    0x180C50u
#define CI_STRIDE   1104u
static void list_received(void)
{
    unsigned n, shown = 0;
    __try {
        unsigned key = *(volatile unsigned *)A(CG319_KEY);
        uintptr_t cg;
        if (key > 64)
            return;
        cg = ((volatile unsigned *)A(CG319_TABLE))[key] ^ CG319_XOR;
        if (cg < 0x10000)
            return;
        for (n = 0; n < 19; n++) { /* cgame walks 19 (sub_469660) */
            const unsigned char *ci = (const unsigned char *)(cg + CG319_CI + CI_STRIDE * n);
            if (!*(const int *)ci)
                continue;
            out("  client %d: rank %d prestige %d icon %d title %d background %d nameplate %d frame %d\n",
                *(const int *)(ci + 8), *(const int *)(ci + 0x9C), *(const int *)(ci + 0xA0),
                *(const int *)(ci + 0x3C0), *(const int *)(ci + 0x3C4), *(const int *)(ci + 0x3C8),
                *(const int *)(ci + 0x3CC), *(const int *)(ci + 0x3D0));
            shown++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out("  clientinfo read faulted\n");
    }
    if (!shown)
        out("  no client info (not in a match)\n");
}

/* cx_card [0|1|send|list]: show this player's card values, turn the sending off / on, send now, or list what every
 * player's client entry carried in the last snapshot */
static void __cdecl cmd_cx_card(void)
{
    int v[C_COUNT];
    if (Cmd_Argc() > 1) {
        const char *a = Cmd_Argv(1);
        if (!strcmp(a, "list")) {
            out("cx_card: the card fields every player's client entry carried:\n");
            list_received();
            return;
        }
        if (!strcmp(a, "send")) {
            if (read_card(v))
                send_card(v);
        } else
            g_enabled = atoi(a) != 0;
    }
    if (!read_card(v)) {
        out("cx_card: the profile is not readable yet\n");
        return;
    }
    out("cx_card %s: rank %d prestige %d icon %d title %d background %d nameplate %d frame %d (rows); %ld line(s) "
        "sent\n", g_enabled ? "on" : "off", v[C_RANK], v[C_PRESTIGE], v[C_ICON], v[C_TITLE], v[C_BG], v[C_PLATE],
        v[C_FRAME], g_lines);
}

void card319_register(void)
{
    command_add("cx_card", cmd_cx_card);
}
