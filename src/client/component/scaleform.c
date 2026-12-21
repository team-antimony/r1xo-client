/* ---- loose Scaleform files & 3.19 UI bridge ----
 * Every file the UI opens (scaleform/default/codo.gfx = the whole frontend,
 * codoingame.gfx, fonts, IME, XML, animatedicons) goes through the game's
 * FileOpener: QA 3.3.3.3:   vtable 0xC7C4C8, slot 1 = 0x6B94A0, heap 0xCEE208,
 * MemoryFile ctor 0x5EB6A0 Retail 3.19:  vtable 0xDC9278, slot 1 = 0x5EB0B0,
 * heap 0xE778DC, MemoryFile ctor 0x4F6FB0
 *
 * FileOpener::OpenFile is __thiscall File *(this, const char *path, int flags,
 * int mode). It normally reads rawfile asset type 36 (0x24) from the fastfile
 * DB, inflates into a static buffer, and wraps it in a 28-byte Scaleform
 * MemoryFile (vtable +0x28 on the Scaleform global heap allocates 0x1C bytes).
 *
 * Hooked at slot 1 so <client_mod>\ui\<path> (fsmod.c) is checked first, then
 * <home>\ui_319\<path> (or ui_qa\<path> on QA), falling back to the fastfile DB
 * when no loose file exists. A file is cached for the session because
 * MemoryFile does not own its buffer.
 *
 * 3.19 extras:
 *   - ui_debug_tools=1 in r1xo.ini swaps IsDevelopmentBuild::Call (vtable
 * 0xDC80AC slot 1 = 0x5CB460) to IsShipBuild::Call (0x5CC9A0, returns true) and
 * registers ui_enable_debug_tools=1, unlocking codo.gfx's built-in F9
 * ScaleformDebugger and F10 43px design grid.
 *   - Server Browser bridge: syncs overlay_browser_snapshot() into
 * r1_browser_meta + r1_browser_p0..p7 on the main thread whenever the snapshot
 * sequence changes, and provides cx_sf_join <ip:port> [password]. */
#include "component/components.h"
#include "component/overlay.h"
#include "game/game.h"
#include "std_include.h"

#define VA_OPENER_SLOT (0xC7C4C8u + 4) /* FileOpener vtable, slot 1 */
#define VA_OPENER_OPEN 0x6B94A0u
#define VA_GFX_HEAP                                                            \
  0xCEE208u /* Scaleform global heap object; vtable +0x28 = Alloc(size, flags) \
             */
#define VA_MEMFILE_CTOR                                                        \
  0x5EB6A0u /* thiscall MemoryFile *(this, const char *name, const void *data, \
               int size) */

#define VA319_OPENER_SLOT (0xDC9278u + 4)
#define VA319_OPENER_OPEN 0x5EB0B0u
#define VA319_GFX_HEAP 0xE778DCu
#define VA319_MEMFILE_CTOR 0x4F6FB0u
#define VA319_DEV_BUILD_SLOT                                                   \
  (0xDC80ACu + 4) /* IsDevelopmentBuild FunctionHandler::Call */
#define VA319_DEV_BUILD_ORIG 0x5CB460u
#define VA319_DEV_BUILD_TRUE                                                   \
  0x5CC9A0u /* IsShipBuild::Call: identical ABI, sets BValue = 1 */

#define MEMFILE_SIZE 0x1C
#define MAX_FILES 64
#define BROWSER_CHUNKS 8
#define BROWSER_CHUNK_SZ 940

/* thiscall functions called and replaced through __fastcall with an unused edx
 */
typedef void *(__fastcall *open_fn)(void *self, void *edx, const char *path,
                                    int flags, int mode);
typedef void *(__fastcall *alloc_fn)(void *heap, void *edx, unsigned size,
                                     unsigned flags);
typedef void *(__fastcall *memfile_fn)(void *self, void *edx, const char *name,
                                       const void *data, int size);

struct loose_file {
  char path[128];
  char source[MAX_PATH];
  unsigned char *data; /* NULL: no loose or patched copy */
  int size;
  int checked_bps; /* 1 after .bps lookup/apply has been attempted */
};

static open_fn g_orig_open;
static CRITICAL_SECTION g_lock;
static struct loose_file g_files[MAX_FILES];
static int g_file_count;
static int g_is_319;
static int g_installed;
static int g_debug_tools_ini;
static int g_debug_tools_patched;
static char g_ui_home[MAX_PATH];

/* ---- Clean-room BPS1 (Beat Patch System) runtime applier ----
 * Lets releases ship compact binary deltas (<home>\ui_319\<path>.bps) with
 * zero copyrighted retail .gfx bytes in git. Applied in memory against the
 * player's own fastfile rawfile returned by FileOpener::OpenFile. */
static unsigned bps_crc32(const unsigned char *buf, size_t len) {
  unsigned crc = 0xFFFFFFFFu;
  size_t i;
  int b;
  for (i = 0; i < len; i++) {
    crc ^= buf[i];
    for (b = 0; b < 8; b++)
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

static unsigned bps_u32(const unsigned char *p) {
  return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) |
         ((unsigned)p[3] << 24);
}

static int bps_varint(const unsigned char *p, size_t end, size_t *pos,
                      size_t *out_val) {
  size_t data = 0, shift = 1;
  while (*pos < end) {
    unsigned char x = p[(*pos)++];
    data += (size_t)(x & 0x7Fu) * shift;
    if (x & 0x80u) {
      *out_val = data;
      return 1;
    }
    if (shift > ((size_t)-1 >> 7))
      return 0;
    shift <<= 7;
    data += shift;
  }
  return 0;
}

static unsigned char *bps_apply(const unsigned char *src, size_t src_avail,
                                const unsigned char *patch, size_t patch_len,
                                size_t *out_size) {
  size_t pos = 4, end, src_len = 0, dst_len = 0, meta_len = 0;
  size_t out_off = 0, src_rel = 0, dst_rel = 0;
  unsigned src_crc, dst_crc, patch_crc;
  unsigned char *dst;
  if (patch_len < 16 || memcmp(patch, "BPS1", 4) != 0)
    return NULL;
  end = patch_len - 12;
  src_crc = bps_u32(patch + end);
  dst_crc = bps_u32(patch + end + 4);
  patch_crc = bps_u32(patch + end + 8);
  if (bps_crc32(patch, patch_len - 4) != patch_crc)
    return NULL;
  if (!bps_varint(patch, end, &pos, &src_len) ||
      !bps_varint(patch, end, &pos, &dst_len) ||
      !bps_varint(patch, end, &pos, &meta_len))
    return NULL;
  if (meta_len > end - pos)
    return NULL;
  pos += meta_len;
  if (src_avail < src_len || src_avail > src_len + 1 || dst_len == 0 ||
      dst_len > 64u * 1024u * 1024u)
    return NULL;
  if (bps_crc32(src, src_len) != src_crc)
    return NULL;
  dst = (unsigned char *)malloc(dst_len + 1);
  if (!dst)
    return NULL;
  while (pos < end) {
    size_t cmd = 0, len, raw = 0, i;
    unsigned act;
    if (!bps_varint(patch, end, &pos, &cmd))
      goto fail;
    act = (unsigned)(cmd & 3u);
    len = (cmd >> 2) + 1;
    if (len > dst_len - out_off)
      goto fail;
    if (act == 0) { /* SourceRead */
      if (out_off + len > src_len)
        goto fail;
      memcpy(dst + out_off, src + out_off, len);
      out_off += len;
    } else if (act == 1) { /* TargetRead */
      if (len > end - pos)
        goto fail;
      memcpy(dst + out_off, patch + pos, len);
      pos += len;
      out_off += len;
    } else if (act == 2) { /* SourceCopy */
      size_t mag;
      if (!bps_varint(patch, end, &pos, &raw))
        goto fail;
      mag = raw >> 1;
      if (raw & 1u) {
        if (mag > src_rel)
          goto fail;
        src_rel -= mag;
      } else {
        if (mag > src_len - src_rel)
          goto fail;
        src_rel += mag;
      }
      if (len > src_len - src_rel)
        goto fail;
      memcpy(dst + out_off, src + src_rel, len);
      src_rel += len;
      out_off += len;
    } else { /* TargetCopy */
      size_t mag;
      if (!bps_varint(patch, end, &pos, &raw))
        goto fail;
      mag = raw >> 1;
      if (raw & 1u) {
        if (mag > dst_rel)
          goto fail;
        dst_rel -= mag;
      } else {
        if (mag > out_off - dst_rel)
          goto fail;
        dst_rel += mag;
      }
      if (dst_rel >= out_off)
        goto fail;
      for (i = 0; i < len; i++)
        dst[out_off++] = dst[dst_rel++];
    }
  }
  if (out_off != dst_len || bps_crc32(dst, dst_len) != dst_crc)
    goto fail;
  dst[dst_len] = 0;
  *out_size = dst_len;
  return dst;
fail:
  free(dst);
  return NULL;
}

static unsigned char *read_disk_file(const char *path, size_t *out_len) {
  FILE *fp = fopen(path, "rb");
  long sz;
  unsigned char *buf;
  if (!fp)
    return NULL;
  fseek(fp, 0, SEEK_END);
  sz = ftell(fp);
  fseek(fp, 0, SEEK_SET);
  if (sz <= 0 || sz > 64 * 1024 * 1024) {
    fclose(fp);
    return NULL;
  }
  buf = (unsigned char *)malloc((size_t)sz);
  if (!buf || fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
    free(buf);
    fclose(fp);
    return NULL;
  }
  fclose(fp);
  *out_len = (size_t)sz;
  return buf;
}

static const char *ui_home(void);
static const char *ui_subdir(void);

static unsigned char *find_bps_patch(const char *rel_path, char *out_disk,
                                     size_t out_disk_sz, size_t *out_len) {
  char disk[MAX_PATH], *p;
  const char *home;
  unsigned char *buf = NULL;
  if (strstr(rel_path, ".."))
    return NULL;
  if (fsmod_dir() &&
      _snprintf(disk, sizeof disk, "%s\\ui\\%s.bps", fsmod_dir(), rel_path) >
          0) {
    disk[sizeof disk - 1] = 0;
    for (p = disk; *p; p++)
      if (*p == '/')
        *p = '\\';
    buf = read_disk_file(disk, out_len);
  }
  if (!buf) {
    home = ui_home();
    if (!home[0] || _snprintf(disk, sizeof disk, "%s%s\\%s.bps", home,
                              ui_subdir(), rel_path) < 0)
      return NULL;
    disk[sizeof disk - 1] = 0;
    for (p = disk; *p; p++)
      if (*p == '/')
        *p = '\\';
    buf = read_disk_file(disk, out_len);
  }
  if (buf && out_disk && out_disk_sz) {
    _snprintf(out_disk, out_disk_sz, "%s", disk);
    out_disk[out_disk_sz - 1] = 0;
  }
  return buf;
}

static const char *ui_home(void) {
  if (g_dir[0])
    return g_dir;
  if (!g_ui_home[0])
    r1_home_dir(g_ui_home, sizeof g_ui_home);
  return g_ui_home;
}

static const char *ui_subdir(void) { return g_is_319 ? "ui_319" : "ui_qa"; }

/* -> the cached entry for path, reading <mod>\ui\<path> then
 * <home>\ui_319\<path> on first use */
static struct loose_file *loose_lookup(const char *path) {
  struct loose_file *f;
  char disk[MAX_PATH], *p;
  const char *home;
  FILE *fp;
  long size;
  int i;
  for (i = 0; i < g_file_count; i++)
    if (_stricmp(g_files[i].path, path) == 0)
      return &g_files[i];
  if (g_file_count == MAX_FILES || strlen(path) >= sizeof f->path)
    return NULL;
  f = &g_files[g_file_count++];
  memset(f, 0, sizeof *f);
  strcpy(f->path, path);
  if (strstr(path, ".."))
    return f;
  fp = NULL;
  if (fsmod_dir() &&
      _snprintf(disk, sizeof disk, "%s\\ui\\%s", fsmod_dir(), path) > 0) {
    disk[sizeof disk - 1] = 0;
    for (p = disk; *p; p++)
      if (*p == '/')
        *p = '\\';
    fp = fopen(disk, "rb"); /* the client mod's ui\ first */
  }
  if (!fp) {
    home = ui_home();
    if (!home[0] ||
        _snprintf(disk, sizeof disk, "%s%s\\%s", home, ui_subdir(), path) < 0)
      return f;
    disk[sizeof disk - 1] = 0;
    for (p = disk; *p; p++)
      if (*p == '/')
        *p = '\\';
    fp = fopen(disk, "rb");
  }
  if (!fp)
    return f;
  fseek(fp, 0, SEEK_END);
  size = ftell(fp);
  fseek(fp, 0, SEEK_SET);
  if (size > 0 && (f->data = (unsigned char *)malloc(size)) != NULL) {
    if (fread(f->data, 1, size, fp) == (size_t)size) {
      f->size = (int)size;
      _snprintf(f->source, sizeof f->source, "%s", disk);
      f->source[sizeof f->source - 1] = 0;
      out(BRAND_LOG_PREFIX "UI file %s loaded from %s (%ld bytes)\n", path,
          disk, size);
    } else {
      free(f->data);
      f->data = NULL;
    }
  }
  fclose(fp);
  return f;
}

static void *__fastcall open_hook(void *self, void *edx, const char *path,
                                  int flags, int mode) {
  struct loose_file *f;
  void *heap, *file;
  unsigned heap_va = g_is_319 ? VA319_GFX_HEAP : VA_GFX_HEAP;
  unsigned ctor_va = g_is_319 ? VA319_MEMFILE_CTOR : VA_MEMFILE_CTOR;
  int need_bps = 0;
  if (!path)
    return g_orig_open(self, edx, path, flags, mode);
  EnterCriticalSection(&g_lock);
  f = loose_lookup(path);
  if (f && !f->data && !f->checked_bps && g_is_319) {
    f->checked_bps = 1;
    need_bps = 1;
  }
  LeaveCriticalSection(&g_lock);
  if (f && f->data) {
    heap = *(void **)A(heap_va);
    file = (*(alloc_fn *)(*(unsigned char **)heap + 0x28))(heap, NULL,
                                                           MEMFILE_SIZE, 0);
    if (!file)
      return NULL;
    return ((memfile_fn)A(ctor_va))(file, NULL, path, f->data, f->size);
  }
  file = g_orig_open(self, edx, path, flags, mode);
  if (need_bps && file) {
    char disk[MAX_PATH];
    size_t patch_len = 0, dst_len = 0;
    unsigned char *patch = find_bps_patch(path, disk, sizeof disk, &patch_len);
    if (patch) {
      /* Scaleform::MemoryFile (sub_4F6FB0, 0x1C bytes):
       *   +0x0C (dword[3]) = const unsigned char *data
       *   +0x10 (dword[4]) = int size */
      const unsigned char *src = ((const unsigned char **)file)[3];
      int src_size = ((int *)file)[4];
      unsigned char *patched =
          (src && src_size > 0)
              ? bps_apply(src, (size_t)src_size, patch, patch_len, &dst_len)
              : NULL;
      free(patch);
      if (patched) {
        EnterCriticalSection(&g_lock);
        f->data = patched;
        f->size = (int)dst_len;
        _snprintf(f->source, sizeof f->source, "%s", disk);
        f->source[sizeof f->source - 1] = 0;
        LeaveCriticalSection(&g_lock);
        ((unsigned char **)file)[3] = patched;
        ((int *)file)[4] = (int)dst_len;
        out(BRAND_LOG_PREFIX
            "UI file %s patched from %s (%d -> %u bytes)\n",
            path, disk, src_size, (unsigned)dst_len);
      } else {
        out(BRAND_LOG_PREFIX
            "UI patch %s did not match retail %s (%d bytes); using retail\n",
            disk, path, src_size);
      }
    }
  }
  return file;
}

static int install_opener(unsigned slot_va, unsigned orig_va) {
  open_fn *slot = (open_fn *)A(slot_va);
  DWORD old;
  if (g_installed)
    return 1;
  if (*slot != (open_fn)A(orig_va) ||
      !VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old))
    return 0;
  InitializeCriticalSection(&g_lock);
  g_orig_open = *slot;
  *slot = open_hook;
  VirtualProtect(slot, sizeof *slot, old, &old);
  g_installed = 1;
  return 1;
}

static void maybe_patch_debug_tools_319(void) {
  char ini[MAX_PATH];
  unsigned *slot;
  DWORD old;
  if (g_debug_tools_patched)
    return;
  r1cfg_ini_path(ini, sizeof ini);
  ini[sizeof ini - 1] = 0;
  g_debug_tools_ini =
      r1cfg_int(ini, "ui_debug_tools", 0) != 0;
  if (!g_debug_tools_ini)
    return;
  slot = (unsigned *)A(VA319_DEV_BUILD_SLOT);
  if (*slot == (unsigned)A(VA319_DEV_BUILD_ORIG) &&
      VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) {
    *slot = (unsigned)A(VA319_DEV_BUILD_TRUE);
    VirtualProtect(slot, sizeof *slot, old, &old);
    g_debug_tools_patched = 1;
  }
}

/* 1 when the FileOpener slot is hooked */
int scaleform_install(void) {
  g_is_319 = 0;
  return install_opener(VA_OPENER_SLOT, VA_OPENER_OPEN);
}

int scaleform_install_319(void) {
  int ok;
  g_is_319 = 1;
  ok = install_opener(VA319_OPENER_SLOT, VA319_OPENER_OPEN);
  maybe_patch_debug_tools_319();
  return ok;
}

/* installed_at_load: what DllMain got; after a late injection the hook only
 * affects files opened from now on */
void scaleform_report(int installed_at_load) {
  const char *home = ui_home();
  const char *sub = ui_subdir();
  if (installed_at_load)
    out(BRAND_LOG_PREFIX
        "UI files are read from %s%s\\ (and <mod>\\ui\\) when present\n",
        home, sub);
  else if (g_is_319 ? scaleform_install_319() : scaleform_install())
    out(BRAND_LOG_PREFIX "late injection, UI files are read from %s%s\\ for "
                         "files opened from now on\n",
        home, sub);
  else
    out(BRAND_LOG_PREFIX
        "FileOpener slot not recognised, loose UI files unavailable\n");
  if (g_is_319 && g_debug_tools_ini)
    out(BRAND_LOG_PREFIX "Scaleform debug tools (F9/F10) %s\n",
        g_debug_tools_patched
            ? "enabled"
            : "requested, but IsDevelopmentBuild slot mismatch");
}

/* ---- 3.19 Scaleform Server Browser & Dvar Sync (main thread) ---- */
static int g_dvars_inited;
static unsigned g_last_browser_seq;
static unsigned char *g_dv_meta;
static unsigned char *g_dv_chunks[BROWSER_CHUNKS];
static unsigned char *g_dv_opt_cheats;
static unsigned char *g_dv_opt_bots;
static unsigned char *g_dv_opt_botfill;
static unsigned char *g_dv_opt_botdiff;
static unsigned char *g_dv_opt_legacy;

/* The room options the last cx_room_opts set, published to the r1_opt_* dvars
 * from the render thread (the thread that reads them for the UI), not from the
 * console command's own thread: a dvar written from the game thread kept
 * reading back its default, so the Advanced Options view reset every row on
 * the next open and sent the reset values (legacy weapon feel was lost; live
 * 2026-12-04). */
static char g_opt_cheats[8] = "0", g_opt_bots[8] = "0", g_opt_botfill[8] = "0",
            g_opt_botdiff[16] = "regular", g_opt_legacy[8] = "0";
static CRITICAL_SECTION g_opt_lock;
static int g_opt_lock_inited;
static volatile LONG g_opt_seq; /* bumped by cx_room_opts or initial backend sync */
static LONG g_opt_synced;       /* the seq the render thread last wrote */

typedef unsigned char *(__cdecl *reg_bool_fn)(const char *name, char val,
                                              unsigned flags, const char *desc);
typedef unsigned char *(__cdecl *reg_str_fn)(const char *name, const char *val,
                                             unsigned flags, const char *desc);

static void set_str_dvar_319(unsigned char *dvar, const char *val) {
  uintptr_t fn = A(EA319_DVAR_SET_STRING);
  if (!dvar || !val)
    return;
  __asm {
        mov esi, dvar
        push val
        mov eax, fn
        call eax
        add esp, 4
  }
}

static void sanitize_field(char *dst, size_t n, const char *src) {
  size_t i = 0;
  if (!src) {
    dst[0] = 0;
    return;
  }
  for (; *src && i + 1 < n; src++) {
    char c = *src;
    if (c == '\t' || c == '\n' || c == '\r' || c == '|')
      c = ' ';
    dst[i++] = c;
  }
  dst[i] = 0;
}

static void init_dvars_319(void) {
  reg_str_fn reg_str = (reg_str_fn)A(EA319_DVAR_REGISTER_STRING);
  reg_bool_fn reg_bool = (reg_bool_fn)A(EA319_DVAR_REGISTER_BOOL);
  char name[32];
  int i;
  g_dvars_inited = 1;
  if (g_debug_tools_patched)
    reg_bool("ui_enable_debug_tools", 1, 0,
             "Enable Scaleform F9/F10 debug tools");
  g_dv_meta = reg_str("r1_browser_meta", "0|0|0|Not refreshed yet", 0,
                      "Scaleform browser metadata");
  for (i = 0; i < BROWSER_CHUNKS; i++) {
    _snprintf(name, sizeof name, "r1_browser_p%d", i);
    g_dv_chunks[i] = reg_str(name, "", 0, "Scaleform browser server chunk");
  }
  g_dv_opt_cheats =
      reg_str("r1_opt_cheats", "0", 0, "Custom room sv_cheats (0|1)");
  g_dv_opt_bots =
      reg_str("r1_opt_bots", "0", 0, "Custom room scr_codol_bots count");
  g_dv_opt_botfill =
      reg_str("r1_opt_botfill", "0", 0, "Custom room scr_codol_botfill target");
  g_dv_opt_botdiff =
      reg_str("r1_opt_botdiff", "regular", 0, "Custom room sv_botDifficulty");
  g_dv_opt_legacy = reg_str("r1_opt_legacy", "0", 0,
                            "Custom room legacy MW2 weapon feel (0|1)");
}

/* the r1_opt_* dvars the Advanced Options view reads back; runs on the render thread */
static void sync_room_options_319(void) {
  LONG seq;
  char cheats[8], bots[8], botfill[8], botdiff[16], legacy[8];
  if (!g_dv_opt_legacy)
    return;
  seq = g_opt_seq;
  if (seq == g_opt_synced)
    return;
  if (g_opt_lock_inited)
    EnterCriticalSection(&g_opt_lock);
  g_opt_synced = g_opt_seq;
  memcpy(cheats, g_opt_cheats, sizeof cheats);
  memcpy(bots, g_opt_bots, sizeof bots);
  memcpy(botfill, g_opt_botfill, sizeof botfill);
  memcpy(botdiff, g_opt_botdiff, sizeof botdiff);
  memcpy(legacy, g_opt_legacy, sizeof legacy);
  if (g_opt_lock_inited)
    LeaveCriticalSection(&g_opt_lock);
  set_str_dvar_319(g_dv_opt_cheats, cheats);
  set_str_dvar_319(g_dv_opt_bots, bots);
  set_str_dvar_319(g_dv_opt_botfill, botfill);
  set_str_dvar_319(g_dv_opt_botdiff, botdiff);
  set_str_dvar_319(g_dv_opt_legacy, legacy);
}

static void sync_browser_319(void) {
  static struct r1_browser_server rows[128];
  char status[160], b_status[160], meta[256];
  char chunk[BROWSER_CHUNK_SZ + 1];
  char line[512], b_host[128], b_map[64], b_mode[32], b_blk[200];
  int refreshing = 0, count, i, chunk_idx = 0;
  size_t chunk_len = 0;
  unsigned seq = 0;

  count = overlay_browser_snapshot(rows, 128, status, sizeof status,
                                   &refreshing, &seq);
  if (seq == g_last_browser_seq)
    return;
  g_last_browser_seq = seq;

  sanitize_field(b_status, sizeof b_status, status);
  _snprintf(meta, sizeof meta, "%u|%d|%d|%s", seq, refreshing, count, b_status);
  meta[sizeof meta - 1] = 0;
  set_str_dvar_319(g_dv_meta, meta);

  chunk[0] = 0;
  for (i = 0; i < count && chunk_idx < BROWSER_CHUNKS; i++) {
    int n;
    sanitize_field(b_host, sizeof b_host, rows[i].host);
    sanitize_field(b_map, sizeof b_map, rows[i].map);
    sanitize_field(b_mode, sizeof b_mode, rows[i].gametype);
    sanitize_field(b_blk, sizeof b_blk, rows[i].blocked);
    n = _snprintf(line, sizeof line, "%s\t%s\t%s\t%s\t%d\t%d\t%d\t%d\t%d\t%s\n",
                  rows[i].address, b_host, b_map, b_mode, rows[i].clients,
                  rows[i].maxclients, rows[i].ping, rows[i].password,
                  rows[i].answered, b_blk);
    if (n <= 0 || n >= (int)sizeof line)
      continue;
    if (chunk_len + (size_t)n > BROWSER_CHUNK_SZ) {
      chunk[chunk_len] = 0;
      set_str_dvar_319(g_dv_chunks[chunk_idx++], chunk);
      chunk_len = 0;
      if (chunk_idx >= BROWSER_CHUNKS)
        break;
    }
    memcpy(chunk + chunk_len, line, (size_t)n);
    chunk_len += (size_t)n;
  }
  if (chunk_idx < BROWSER_CHUNKS) {
    chunk[chunk_len] = 0;
    set_str_dvar_319(g_dv_chunks[chunk_idx++], chunk);
  }
  while (chunk_idx < BROWSER_CHUNKS)
    set_str_dvar_319(g_dv_chunks[chunk_idx++], "");
}

void scaleform_frame_319(void) {
  if (!g_is_319)
    return;
  if (!g_dvars_inited)
    init_dvars_319();
  sync_room_options_319();
  sync_browser_319();
}

static void __cdecl cmd_cx_scaleform(void) {
  int i, loaded = 0;
  out("scaleform: %s, hook %s, debug_tools=%s\n", g_is_319 ? "3.19" : "QA",
      g_installed ? "installed" : "not installed",
      g_debug_tools_patched ? "on" : "off");
  if (fsmod_dir())
    out("  mod ui path: %s\\ui\\\n", fsmod_dir());
  out("  base ui path: %s%s\\\n", ui_home(), ui_subdir());
  if (g_is_319 && g_dv_meta)
    out("  browser_meta: %s\n", *(const char **)(g_dv_meta + 0x0C));
  if (!g_installed)
    return;
  EnterCriticalSection(&g_lock);
  for (i = 0; i < g_file_count; i++) {
    if (g_files[i].data) {
      out("  [%d bytes] %s <- %s\n", g_files[i].size, g_files[i].path,
          g_files[i].source);
      loaded++;
    }
  }
  LeaveCriticalSection(&g_lock);
  if (!loaded)
    out("  (no loose UI files loaded this session)\n");
}

static void __cdecl cmd_cx_sf_join(void) {
  const char *addr, *pw;
  if (Cmd_Argc() < 2) {
    out("usage: cx_sf_join <ip:port> [password]\n");
    return;
  }
  addr = Cmd_Argv(1);
  pw = Cmd_Argc() >= 3 ? Cmd_Argv(2) : "";
  overlay_browser_join_pw(addr, pw);
}

static void __cdecl cmd_cx_room_opts(void) {
  int cheats, bots, botfill, legacy;
  const char *diff;
  char json[256];
  struct ctl_req *req;
  if (Cmd_Argc() < 5) {
    out("usage: cx_room_opts <cheats 0|1> <bots 0..17> <botfill 0..18> "
        "<recruit|regular|hardened|veteran> [legacy 0|1]\n");
    return;
  }
  cheats = atoi(Cmd_Argv(1)) ? 1 : 0;
  bots = atoi(Cmd_Argv(2));
  if (bots < 0)
    bots = 0;
  if (bots > 17)
    bots = 17;
  botfill = atoi(Cmd_Argv(3));
  if (botfill < 0)
    botfill = 0;
  if (botfill > 18)
    botfill = 18;
  diff = Cmd_Argv(4);
  if (strcmp(diff, "recruit") && strcmp(diff, "regular") &&
      strcmp(diff, "hardened") && strcmp(diff, "veteran"))
    diff = "regular";
  legacy = Cmd_Argc() >= 6 && atoi(Cmd_Argv(5)) ? 1 : 0;
  /* the UI reads the dvars back when it rebuilds the view, so keep every row it
   * last sent; sync_room_options_319 publishes them from the render thread */
  if (g_opt_lock_inited)
    EnterCriticalSection(&g_opt_lock);
  _snprintf(g_opt_cheats, sizeof g_opt_cheats, "%d", cheats);
  _snprintf(g_opt_bots, sizeof g_opt_bots, "%d", bots);
  _snprintf(g_opt_botfill, sizeof g_opt_botfill, "%d", botfill);
  _snprintf(g_opt_botdiff, sizeof g_opt_botdiff, "%s", diff);
  _snprintf(g_opt_legacy, sizeof g_opt_legacy, "%d", legacy);
  InterlockedIncrement(&g_opt_seq);
  if (g_opt_lock_inited)
    LeaveCriticalSection(&g_opt_lock);
  _snprintf(json, sizeof json,
            "{\"op\":\"room_options\",\"cheats\":%d,\"bots\":%d,\"botfill\":%d,"
            "\"bot_difficulty\":\"%s\",\"legacy\":%d}\n",
            cheats, bots, botfill, diff, legacy);
  json[sizeof json - 1] = 0;
  req = ctl_open("room_opts", json);
  if (req)
    ctl_close(req);
  out("cx_room_opts: cheats=%d bots=%d botfill=%d difficulty=%s legacy=%d\n",
      cheats, bots, botfill, diff, legacy);
}

static DWORD WINAPI room_opts_sync_thread(LPVOID unused) {
  int attempt;
  (void)unused;
  for (attempt = 0; attempt < 20; attempt++) {
    int cheats = 0, bots = 0, botfill = 0, legacy = 0;
    char diff[16] = "regular";
    if (g_opt_seq != 0)
      return 0;
    if (ctl_get_room_options(&cheats, &bots, &botfill, diff, sizeof diff,
                             &legacy)) {
      cheats = cheats ? 1 : 0;
      if (bots < 0)
        bots = 0;
      if (bots > 17)
        bots = 17;
      if (botfill < 0)
        botfill = 0;
      if (botfill > 18)
        botfill = 18;
      if (strcmp(diff, "recruit") && strcmp(diff, "regular") &&
          strcmp(diff, "hardened") && strcmp(diff, "veteran"))
        strcpy(diff, "regular");
      legacy = legacy ? 1 : 0;
      if (g_opt_lock_inited)
        EnterCriticalSection(&g_opt_lock);
      if (g_opt_seq == 0) {
        _snprintf(g_opt_cheats, sizeof g_opt_cheats, "%d", cheats);
        _snprintf(g_opt_bots, sizeof g_opt_bots, "%d", bots);
        _snprintf(g_opt_botfill, sizeof g_opt_botfill, "%d", botfill);
        _snprintf(g_opt_botdiff, sizeof g_opt_botdiff, "%s", diff);
        _snprintf(g_opt_legacy, sizeof g_opt_legacy, "%d", legacy);
        InterlockedIncrement(&g_opt_seq);
      }
      if (g_opt_lock_inited)
        LeaveCriticalSection(&g_opt_lock);
      out(BRAND_LOG_PREFIX
          "room options synced from backend: cheats=%d bots=%d botfill=%d "
          "difficulty=%s legacy=%d\n",
          cheats, bots, botfill, diff, legacy);
      return 0;
    }
    Sleep(500);
  }
  return 0;
}

void scaleform_start_319(void) {
  HANDLE h;
  if (!g_is_319)
    return;
  h = CreateThread(NULL, 0, room_opts_sync_thread, NULL, 0, NULL);
  if (h)
    CloseHandle(h);
}

void scaleform_register(void) {
  if (!g_opt_lock_inited) {
    InitializeCriticalSection(&g_opt_lock);
    g_opt_lock_inited = 1;
  }
  command_add("cx_scaleform", cmd_cx_scaleform);
  command_add("cx_sf_join", cmd_cx_sf_join);
  command_add("cx_room_opts", cmd_cx_room_opts);
}
