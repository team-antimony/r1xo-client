/* ---- standard English localization & user-supplied overrides, both builds ----
 * The client's text is LocalizeEntry assets (type 27: {value, name}) from its
 * Chinese localized_*.ff zones; menus ask for "@KEY", the Scaleform UI for
 * "@SF_UI_...". r1xo ships r1xo-english.txt as its standard official English
 * localization next to r1xo.dll (or in the client mod's folder, falling back to
 * legacy r1_english_319.txt / r1_english.txt when absent): one string per line,
 * KEY<TAB>text with \n, \t and \\ as escapes, '#' starting a comment line. Each
 * string found in memory gets the file's text (value pointer swapped to r1xo's
 * own copy; the game's own pointer is kept so it can be put back). New zones
 * bring new strings (a map's gametype zones), so the file is applied at start
 * and again on the game thread each time the connection state changes; a string
 * already showing the file's text is left alone.
 *
 * text_files=<file>;<file>;<folder> in r1xo.ini (the launcher's "Localization
 * files" field, default custom_localization.txt, read when present) names
 * user-supplied override files or third-party language packs (e.g. Spanish or
 * French) in the same form, read in that order after r1xo-english.txt; an
 * empty value reads none; a folder gives every *.txt in it by name. A path is
 * absolute or relative to the client mod's folder, then the DLL's. For a key in
 * more than one file the last file wins, so user-made changes or another
 * language pack sit cleanly over r1xo-english.txt (or can be used without it).
 *
 * english=0 in r1xo.ini (the launcher's "Custom text" box) leaves the game's
 * own text; cx_loc on / off switch at any time and save the choice. It covers
 * every file. cx_loc            whether it is on, how many strings the files
 * have and how many are in use cx_loc files [<list>|none]  the files read and
 * their line counts; with a list, set localization= and reload cx_loc on | off
 * apply the file / put the game's own text back cx_loc reload     read the file
 * again and apply it cx_loc apply      apply it now cx_loc dump <file> [all]
 * every loaded string the file has no line for (all: every loaded string), as
 * KEY<TAB>text in the file's own form, to translate; nothing of it is shipped
 *   cx_loc <KEY>      the text a string shows now
 *
 * The asset table: QA buckets 0x1BC9F20 (0x13880 of them, match.c
 * localize_slot); 3.19 (IDA 2026-11-19, DB_FindXAssetHeader 0x49D3B0 ->
 * 0x49CA70) buckets 0x1E2D338 (0x1D4C0), entries 0x239B120, 28 bytes each
 * {type,
 * ?, header, ?, ?, next index, ?}; the name hash is the same (seeded with the
 * type, lower case, '\' as '/'), and type 27's name getter (0x4833E0) reads
 * LocalizeEntry +4, so the layout is QA's. */
#include "component/components.h"
#include "game/game.h"
#include "std_include.h"
#include "utils/hook.h"
#include <ctype.h>

#define LOC_FILE_OFFICIAL BRAND_ENGLISH_FILE
#define LOC_FILE "r1_english.txt"
#define LOC_FILE_319 "r1_english_319.txt"
#define LOC_CUSTOM_DEFAULT                                                     \
  "custom_localization.txt" /* localization= when r1xo.ini has no such key   \
                             */
#define VA_CONNSTATE 0x1A2E7ECu
#define ASSET_LOCALIZE 27
#define A319_DB_BUCKETS 0x1E2D338u
#define A319_DB_ENTRIES 0x239B120u
#define A319_DB_HASH 0x1D4C0u
/* 3.19: SEH_StringEd_GetString (0x74FF70) has the binary's only call to
 * DB_FindXAsset (0x49CF30) with ASSET_LOCALIZE (27), at 0x74FFCA. Hooking it
 * patches LocalizeEntry->value synchronously on first lookup, eliminating the
 * zone-load / Scaleform caching race window. */
#define A319_LOC_FIND_CALL 0x74FFCAu
#define A319_DB_FIND_ASSET 0x49CF30u

/* ---- playlist publisher text: its own english lines under the game's
 * language ---- mp_playlists.info carries each field twice: catinfo ... ""
 * "English" "Chinese", and name/description/overridename/overridedescription
 * english "..." / <language> "...". The parser (0x75ED90, called from
 * sub_50EBC0 at 0x50EC46) picks by loc_language; changing that dvar would also
 * change localized zone and IIPS paths, and only client_shipRetail\chinese
 * exists. Hook only the parser call and give every non-english slot the
 * english text; the engine's language stays as it is. */
#define A319_PLAYLIST_PARSE 0x75ED90u
#define A319_PLAYLIST_CALL 0x50EC46u
#define A319_PLAYLIST_LEN 0xC7AEAE0u
#define PLAYLIST_OUT_MAX 0x40000

struct pl_span {
  const char *begin, *end;
};
struct pl_rep {
  int quote;
  const char *text;
  size_t len;
};

static void(__cdecl *g_playlist_parse)(char *);
static char g_playlist_out[PLAYLIST_OUT_MAX];
static volatile LONG g_playlist_on = 1;
static int g_playlist_hooked;
static SRWLOCK g_playlist_lock = SRWLOCK_INIT;

typedef void *(__cdecl *db_find_asset_t)(int, const char *, int);
static db_find_asset_t g_orig_find_asset;
static int g_loc_find_hooked;
static int g_loc_config_loaded;

struct loc_entry {
  char *key, *text;
  const char *
      *slot; /* where the file's text was put, and what the game had there */
  const char *orig;
  const char *synth[2]; /* synthetic LocalizeEntry {value, name} when key is absent from loaded zones */
  int order; /* line order in the file, for keeping the last of duplicate keys
              */
  unsigned char skipped; /* 1 when slot's &&n placeholders differed from text */
};

static int cmp_entry(const void *a, const void *b) {
  const struct loc_entry *x = (const struct loc_entry *)a,
                         *y = (const struct loc_entry *)b;
  int c = _stricmp(x->key, y->key);
  return c ? c : x->order - y->order;
}

#define LOC_MAX_FILES 32

static struct loc_entry *g_loc;
static int g_loc_n, g_loc_cap, g_loc_applied, g_loc_skipped, g_on = 1;
static char g_loc_path[MAX_PATH]; /* scratch for open_file */
static char g_custom[2048]; /* localization= in r1xo.ini: more files over the
                               English one */
static struct {
  char path[MAX_PATH];
  int lines;
} g_files[LOC_MAX_FILES];
static int g_nfiles;
static SRWLOCK g_lock = SRWLOCK_INIT;
/* valid before *_register runs: frames start earlier */ /* the table:
                                                            cx_loc runs on
                                                            the game thread,
                                                            the keep thread
                                                            only queues */

static int is_319(void) {
  return g_engine && g_engine->build == BUILD_RETAIL_319;
}

static unsigned connstate_va(void) {
  return is_319() ? EA319_CONNSTATE : VA_CONNSTATE;
}

/* 3.19: the value field of a loaded LocalizeEntry, NULL when the key is not
 * loaded */
static const char **slot_319(const char *key) {
  const unsigned *buckets = (const unsigned *)A(A319_DB_BUCKETS),
                 *entries = (const unsigned *)A(A319_DB_ENTRIES);
  unsigned h = ASSET_LOCALIZE, i, guard;
  const char *c;
  if (!key || !*key)
    return NULL;
  for (c = key; *c; c++)
    h = (*c == '\\' ? '/' : (unsigned)tolower((unsigned char)*c)) + 31u * h;
  for (i = buckets[h % A319_DB_HASH], guard = 0; i && guard < 4096;
       i = entries[7 * i + 5], guard++) {
    const unsigned *e = &entries[7 * i];
    const char **loc = (const char **)e[2];
    if (e[0] == ASSET_LOCALIZE && loc && loc[1] && !_stricmp(loc[1], key))
      return loc;
  }
  return NULL;
}

static const char **slot_of(const char *key) {
  return is_319() ? slot_319(key) : localize_slot(key);
}

/* the value slot of a loaded LocalizeEntry for key, on either build */
const char **localize_entry_slot(const char *key) { return slot_of(key); }

static void unescape(char *s) {
  char *r = s, *w = s;
  for (; *r; r++) {
    if (r[0] == '\\' && r[1]) {
      r++;
      *w++ = *r == 'n' ? '\n' : *r == 't' ? '\t' : *r;
      continue;
    }
    *w++ = *r;
  }
  *w = 0;
}

/* game thread: every string the file put in shows the game's own text again */
static int loc_restore(void) {
  int i, put_back = 0;
  for (i = 0; i < g_loc_n; i++) {
    __try {
      if (g_loc[i].slot && !g_loc[i].skipped &&
          *g_loc[i].slot ==
              g_loc[i].text) { /* still ours: the zone did not go away */
        *g_loc[i].slot = g_loc[i].orig;
        put_back++;
      }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    g_loc[i].slot = NULL;
    g_loc[i].orig = NULL;
    g_loc[i].skipped = 0;
  }
  g_loc_applied = 0;
  return put_back;
}

static void loc_free(void) {
  /* the strings stay allocated: the game may hold pointers to them */
  loc_restore();
  free(g_loc);
  g_loc = NULL;
  g_loc_n = g_loc_cap = 0;
}

static FILE *open_file(const char *name) {
  FILE *f = NULL;
  if (fsmod_dir()) {
    _snprintf(g_loc_path, sizeof g_loc_path, "%s\\%s", fsmod_dir(), name);
    g_loc_path[sizeof g_loc_path - 1] = 0;
    f = fopen(g_loc_path, "rb");
  }
  if (!f) {
    _snprintf(g_loc_path, sizeof g_loc_path, "%s%s", g_dir, name);
    g_loc_path[sizeof g_loc_path - 1] = 0;
    f = fopen(g_loc_path, "rb");
  }
  return f;
}

/* one file's lines onto the table (later lines, and later files, win over
 * earlier ones for the same key) */
static void read_file(FILE *f, const char *path) {
  static char line[8192];
  int before = g_loc_n;
  while (fgets(line, sizeof line, f)) {
    char *tab, *end = line + strlen(line);
    while (end > line && (end[-1] == '\n' || end[-1] == '\r'))
      *--end = 0;
    if (!line[0] || line[0] == '#' || !(tab = strchr(line, '\t')) ||
        tab == line)
      continue;
    *tab = 0;
    unescape(tab + 1);
    if (g_loc_n == g_loc_cap) {
      int cap = g_loc_cap ? g_loc_cap * 2 : 4096;
      struct loc_entry *grown =
          (struct loc_entry *)realloc(g_loc, cap * sizeof *grown);
      if (!grown)
        break;
      g_loc = grown;
      g_loc_cap = cap;
    }
    memset(&g_loc[g_loc_n], 0, sizeof g_loc[g_loc_n]);
    g_loc[g_loc_n].key = _strdup(line);
    g_loc[g_loc_n].text = _strdup(tab + 1);
    g_loc[g_loc_n].order = g_loc_n;
    if (g_loc[g_loc_n].key && g_loc[g_loc_n].text)
      g_loc_n++;
  }
  fclose(f);
  if (g_nfiles < LOC_MAX_FILES) {
    strncpy(g_files[g_nfiles].path, path, MAX_PATH - 1);
    g_files[g_nfiles].path[MAX_PATH - 1] = 0;
    g_files[g_nfiles++].lines = g_loc_n - before;
  }
}

static int cmp_name(const void *a, const void *b) {
  return _stricmp((const char *)a, (const char *)b);
}

/* one entry of localization=: a file or a folder (every *.txt in it, by name),
 * absolute or relative to the client mod's folder, then to the DLL's */
static void read_custom(const char *name) {
  char path[MAX_PATH];
  DWORD attr = INVALID_FILE_ATTRIBUTES;
  int absolute =
      name[0] == '\\' || name[0] == '/' || (name[0] && name[1] == ':');
  if (absolute) {
    strncpy(path, name, sizeof path - 1);
    path[sizeof path - 1] = 0;
    attr = GetFileAttributesA(path);
  } else {
    if (fsmod_dir()) {
      _snprintf(path, sizeof path, "%s\\%s", fsmod_dir(), name);
      path[sizeof path - 1] = 0;
      attr = GetFileAttributesA(path);
    }
    if (attr == INVALID_FILE_ATTRIBUTES) {
      _snprintf(path, sizeof path, "%s%s", g_dir, name);
      path[sizeof path - 1] = 0;
      attr = GetFileAttributesA(path);
    }
  }
  if (attr == INVALID_FILE_ATTRIBUTES) {
    if (_stricmp(name, LOC_CUSTOM_DEFAULT)) /* the default file is optional: no
                                               noise when it is not there */
      out(BRAND_LOG_PREFIX "localization: %s not found\n", name);
    return;
  }
  if (attr & FILE_ATTRIBUTE_DIRECTORY) {
    static char names[LOC_MAX_FILES][MAX_PATH];
    char pattern[MAX_PATH], full[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    int n = 0, i;
    _snprintf(pattern, sizeof pattern, "%s\\*.txt", path);
    pattern[sizeof pattern - 1] = 0;
    h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
      return;
    do {
      if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
          n < LOC_MAX_FILES) {
        strncpy(names[n], fd.cFileName, MAX_PATH - 1);
        names[n++][MAX_PATH - 1] = 0;
      }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    qsort(names, n, sizeof names[0], cmp_name);
    for (i = 0; i < n; i++) {
      FILE *f;
      _snprintf(full, sizeof full, "%s\\%s", path, names[i]);
      full[sizeof full - 1] = 0;
      if ((f = fopen(full, "rb")) != NULL)
        read_file(f, full);
    }
    return;
  }
  {
    FILE *f = fopen(path, "rb");
    if (f)
      read_file(f, path);
    else
      out(BRAND_LOG_PREFIX "localization: cannot read %s\n", path);
  }
}

static int loc_load(void) {
  FILE *f = NULL;
  char list[sizeof g_custom], *tok, *next;
  loc_free();
  g_nfiles = 0;
  f = open_file(LOC_FILE_OFFICIAL);
  if (!f && is_319())
    f = open_file(LOC_FILE_319);
  if (!f)
    f = open_file(LOC_FILE);
  if (f)
    read_file(f, g_loc_path);
  /* localization=a.txt;b.txt;folder in r1xo.ini, read in that order over the
   * English file */
  strcpy(list, g_custom);
  for (tok = list; tok && *tok; tok = next) {
    char *end;
    next = strchr(tok, ';');
    if (next)
      *next++ = 0;
    while (*tok == ' ' || *tok == '\t' || *tok == '"')
      tok++;
    end = tok + strlen(tok);
    while (end > tok && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '"'))
      *--end = 0;
    if (*tok)
      read_custom(tok);
  }
  /* Sorted by key (the game's lookup ignores case), one line per key: the last
   * one in the file. Two lines for one string would each keep the other's text
   * as "the game's own", and off would leave English behind. */
  if (g_loc_n > 1) {
    int i, kept = 0;
    qsort(g_loc, g_loc_n, sizeof *g_loc, cmp_entry);
    for (i = 0; i < g_loc_n; i++) {
      if (i + 1 < g_loc_n && !_stricmp(g_loc[i].key, g_loc[i + 1].key))
        continue; /* a later line for the same key follows (order sorts last) */
      g_loc[kept++] = g_loc[i];
    }
    g_loc_n = kept;
  }
  {
    int i;
    for (i = 0; i < g_loc_n; i++) {
      g_loc[i].synth[0] = g_loc[i].text;
      g_loc[i].synth[1] = g_loc[i].key;
    }
  }
  return g_loc_n;
}

/* the game fills "&&1".."&&9" with its arguments: a text whose placeholders
 * differ from the game's own (a string the build changed) could show the wrong
 * values or make the engine complain, so it is not used */
static unsigned placeholders(const char *s) {
  unsigned set = 0;
  for (; s && *s; s++)
    if (s[0] == '&' && s[1] == '&' && s[2] >= '1' && s[2] <= '9')
      set |= 1u << (s[2] - '0');
  return set;
}

/* game thread: every string of the file that is loaded gets its text; returns
 * how many show it */
static int loc_apply(void) {
  int i, shown = 0, skipped = 0;
  if (!g_on)
    return 0;
  for (i = 0; i < g_loc_n; i++) {
    __try {
      const char **slot = slot_of(g_loc[i].key);
      if (!slot)
        continue;
      if (*slot != g_loc[i].text) {
        if (placeholders(*slot) != placeholders(g_loc[i].text)) {
          g_loc[i].slot = slot;
          g_loc[i].orig = *slot;
          g_loc[i].skipped = 1;
          skipped++;
          continue;
        }
        g_loc[i].slot = slot; /* a reloaded zone gives a new slot: keep its own
                                 text to put back */
        g_loc[i].orig = *slot;
        g_loc[i].skipped = 0;
        *slot = g_loc[i].text;
      } else {
        g_loc[i].skipped = 0;
      }
      shown++;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
  }
  g_loc_applied = shown;
  g_loc_skipped = skipped;
  return shown;
}

static void save_on(int on) {
  char ini[MAX_PATH];
  r1cfg_ini_path(ini, sizeof ini);
  ini[sizeof ini - 1] = 0;
  r1cfg_set(ini, "english", on ? "1" : "0");
}

static void save_playlist_on(int on) {
  char ini[MAX_PATH];
  r1cfg_ini_path(ini, sizeof ini);
  ini[sizeof ini - 1] = 0;
  r1cfg_set(ini, "playlist_english", on ? "1" : "0");
}

/* one whitespace-separated word of a line, without its CR/LF */
static int pl_word(const char *line, size_t len, size_t *at, const char **word,
                   size_t *word_len) {
  size_t i = *at;
  while (i < len && (line[i] == ' ' || line[i] == '\t'))
    i++;
  if (i >= len || line[i] == '\r' || line[i] == '\n')
    return 0;
  *word = line + i;
  while (i < len && line[i] != ' ' && line[i] != '\t' && line[i] != '\r' &&
         line[i] != '\n')
    i++;
  *word_len = (size_t)((line + i) - *word);
  *at = i;
  return 1;
}

static int pl_eq(const char *word, size_t len, const char *text) {
  size_t i;
  if (strlen(text) != len)
    return 0;
  for (i = 0; i < len; i++)
    if (tolower((unsigned char)word[i]) != tolower((unsigned char)text[i]))
      return 0;
  return 1;
}

static int pl_field(const char *word, size_t len) {
  if (pl_eq(word, len, "name"))
    return 0;
  if (pl_eq(word, len, "description"))
    return 1;
  if (pl_eq(word, len, "overridename"))
    return 2;
  if (pl_eq(word, len, "overridedescription"))
    return 3;
  return -1;
}

/* the contents of every "..." on one line; a backslash escapes the next byte */
static int pl_quotes(const char *line, size_t len, struct pl_span *span,
                     int max) {
  size_t i = 0;
  int n = 0;
  while (i < len && n < max) {
    if (line[i] != '"') {
      i++;
      continue;
    }
    i++;
    span[n].begin = line + i;
    while (i < len && line[i] != '"') {
      if (line[i] == '\\' && i + 1 < len)
        i++;
      i++;
    }
    span[n].end = line + i;
    if (i < len)
      i++;
    n++;
  }
  return n;
}

/* Rewrites the publisher file so every non-english language slot carries the
 * english text. catinfo's first quoted string is a script/unlock name, the
 * second the english display name and the rest localized names; name,
 * description, overridename and overridedescription carry "english" first.
 * The english line is remembered per block (a playlist or gametype starts a
 * new one). 0 means unchanged or too long; the caller then parses the
 * original buffer. */
#define PL_APPEND(p, n)                                                        \
  do {                                                                         \
    size_t pl_n = (n);                                                         \
    if (pl_n > cap - out)                                                      \
      return 0;                                                                \
    memcpy(dst + out, (p), pl_n);                                              \
    out += pl_n;                                                               \
  } while (0)

static size_t pl_rewrite(char *dst, size_t cap, const char *src, size_t len) {
  const char *en_text[4];
  size_t en_len[4] = {0, 0, 0, 0};
  int en_set[4] = {0, 0, 0, 0};
  size_t in = 0, out = 0;
  int changed = 0;
  while (in < len) {
    const char *line = src + in;
    size_t end = in, line_len, at = 0, cursor;
    const char *w0 = NULL, *w1 = NULL;
    size_t w0n = 0, w1n = 0;
    struct pl_span q[16];
    struct pl_rep rep[16];
    int qn = 0, rn = 0, i, ri = 0;
    while (end < len && src[end] != '\n')
      end++;
    if (end < len)
      end++;
    line_len = end - in;
    if (pl_word(line, line_len, &at, &w0, &w0n)) {
      if (pl_eq(w0, w0n, "playlist") || pl_eq(w0, w0n, "gametype")) {
        memset(en_set, 0, sizeof en_set);
      } else if (pl_eq(w0, w0n, "catinfo")) {
        qn = pl_quotes(line, line_len, q, 16);
        if (qn >= 3) {
          for (i = 2; i < qn; i++) {
            rep[rn].quote = i;
            rep[rn].text = q[1].begin;
            rep[rn].len = (size_t)(q[1].end - q[1].begin);
            rn++;
          }
        }
      } else {
        int f = pl_field(w0, w0n);
        if (f >= 0 && pl_word(line, line_len, &at, &w1, &w1n)) {
          qn = pl_quotes(line, line_len, q, 16);
          if (qn > 0) {
            if (pl_eq(w1, w1n, "english")) {
              en_text[f] = q[0].begin;
              en_len[f] = (size_t)(q[0].end - q[0].begin);
              en_set[f] = 1;
            } else if (en_set[f]) {
              rep[rn].quote = 0;
              rep[rn].text = en_text[f];
              rep[rn].len = en_len[f];
              rn++;
            }
          }
        }
      }
    }
    cursor = 0;
    for (i = 0; i < qn && ri < rn; i++) {
      size_t begin, close;
      if (rep[ri].quote != i)
        continue;
      begin = (size_t)(q[i].begin - line);
      close = (size_t)(q[i].end - line);
      PL_APPEND(line + cursor, begin - cursor);
      PL_APPEND(rep[ri].text, rep[ri].len);
      cursor = close;
      ri++;
      changed = 1;
    }
    PL_APPEND(line + cursor, line_len - cursor);
    in = end;
  }
  if (out >= cap)
    return 0;
  dst[out] = 0;
  return changed ? out : 0;
}

static void __cdecl playlist_parse_hook(char *source) {
  size_t len = 0, out;
  if (!g_playlist_on || !source) {
    g_playlist_parse(source);
    return;
  }
  __try {
    len = *(const unsigned *)A(A319_PLAYLIST_LEN);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    len = 0;
  }
  if (!len || len >= PLAYLIST_OUT_MAX) {
    g_playlist_parse(source);
    return;
  }
  AcquireSRWLockExclusive(&g_playlist_lock);
  out = pl_rewrite(g_playlist_out, sizeof g_playlist_out - 1, source, len);
  if (out)
    g_playlist_parse(g_playlist_out);
  else
    g_playlist_parse(source);
  ReleaseSRWLockExclusive(&g_playlist_lock);
}

/* 3.19 only: the publisher parser call. 1 = hooked, 0 = call site not found. */
int localize_playlist_install_319(void) {
  if (g_playlist_hooked || !is_319())
    return g_playlist_hooked;
  if (!patch_call(A319_PLAYLIST_CALL, A319_PLAYLIST_PARSE,
                  (void *)playlist_parse_hook, (void **)&g_playlist_parse))
    return 0;
  g_playlist_hooked = 1;
  return 1;
}

/* the file's form of a string: \ n and tab escaped */
static void write_escaped(FILE *f, const char *s) {
  for (; *s; s++) {
    if (*s == '\n')
      fputs("\\n", f);
    else if (*s == '\t')
      fputs("\\t", f);
    else if (*s == '\\')
      fputs("\\\\", f);
    else if (*s != '\r')
      fputc(*s, f);
  }
}

/* the file's line for a key (binary search: the table is sorted by key at
 * load), NULL when there is none */
static struct loc_entry *find_key(const char *key) {
  int lo = 0, hi = g_loc_n - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2, c = _stricmp(key, g_loc[mid].key);
    if (!c)
      return &g_loc[mid];
    if (c < 0)
      hi = mid - 1;
    else
      lo = mid + 1;
  }
  return NULL;
}

/* every loaded LocalizeEntry: the game's own text (the one before ours when
 * ours is in) */
static void loc_dump(const char *path, int all) {
  const unsigned *entries, *buckets;
  unsigned b, i, guard, written = 0, total = 0;
  FILE *f;
  if (!is_319()) {
    out("cx_loc dump: 3.19 only (QA's strings were taken from its zones)\n");
    return;
  }
  f = fopen(path, "wb");
  if (!f) {
    out("cx_loc dump: cannot write %s\n", path);
    return;
  }
  entries = (const unsigned *)A(A319_DB_ENTRIES);
  buckets = (const unsigned *)A(A319_DB_BUCKETS);
  fputs("# loaded strings of the running 3.19 client (cx_loc dump); "
        "KEY<TAB>text, game text: never commit\n",
        f);
  for (b = 0; b < A319_DB_HASH; b++) {
    __try {
      i = buckets[b];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      break;
    }
    for (guard = 0; i && guard < 4096; guard++) {
      unsigned next = 0;
      __try {
        const unsigned *e = &entries[7 * i];
        const char **loc;
        const char *key, *text;
        struct loc_entry *mine;
        next = e[5]; /* the chain step, inside the guard too */
        if (e[0] == ASSET_LOCALIZE && (loc = (const char **)e[2]) != NULL &&
            (key = loc[1]) != NULL && (text = loc[0]) != NULL &&
            !IsBadStringPtrA(key, 256) && !IsBadStringPtrA(text, 65536)) {
          mine = find_key(key);
          if (mine &&
              text == mine->text) /* our text is in: write the game's own */
            text = mine->orig ? mine->orig : "";
          total++;
          if (all || !mine) {
            fputs(key, f);
            fputc('\t', f);
            write_escaped(f, text);
            fputc('\n', f);
            written++;
          }
        }
      } __except (EXCEPTION_EXECUTE_HANDLER) {
        next = 0; /* a broken chain: on to the next bucket */
      }
      i = next;
    }
  }
  fclose(f);
  out("cx_loc dump: %u of %u loaded strings written to %s%s\n", written, total,
      path, all ? "" : " (those your files have no line for)");
}

/* the files read at the last load: "r1xo-english.txt" or "2 files" */
static const char *files_summary(void) {
  static char s[MAX_PATH + 32];
  if (!g_nfiles)
    return "(no " LOC_FILE_OFFICIAL " and no localization= files)";
  if (g_nfiles == 1)
    return g_files[0].path;
  _snprintf(s, sizeof s, "%d files (cx_loc files)", g_nfiles);
  s[sizeof s - 1] = 0;
  return s;
}

static void list_files(void) {
  int i;
  out("cx_loc files: localization=%s\n", g_custom[0] ? g_custom : "(none)");
  for (i = 0; i < g_nfiles; i++)
    out("  %5d  %s\n", g_files[i].lines, g_files[i].path);
  out("  %5d  strings after merging (a later file wins for the same key)\n",
      g_loc_n);
}

static void __cdecl cmd_cx_loc(void) {
  const char *arg = Cmd_Argc() >= 2 ? Cmd_Argv(1) : "";
  if (!strcmp(arg, "files")) {
    if (Cmd_Argc() >= 3) {
      char ini[MAX_PATH];
      int i;
      g_custom[0] = 0;
      for (i = 2; i < Cmd_Argc();
           i++) { /* a list with spaces arrives as several arguments */
        if (i > 2)
          strncat(g_custom, " ", sizeof g_custom - strlen(g_custom) - 1);
        strncat(g_custom, Cmd_Argv(i), sizeof g_custom - strlen(g_custom) - 1);
      }
      if (!strcmp(g_custom, "none") || !strcmp(g_custom, "\"\""))
        g_custom[0] = 0;
      else if (!strcmp(g_custom, "default"))
        strcpy(g_custom, LOC_CUSTOM_DEFAULT);
      r1cfg_ini_path(ini, sizeof ini);
      ini[sizeof ini - 1] = 0;
      r1cfg_set(ini, "localization", g_custom);
      AcquireSRWLockExclusive(&g_lock);
      loc_load();
      loc_apply();
      ReleaseSRWLockExclusive(&g_lock);
    }
    list_files();
    return;
  }
  if (!strcmp(arg, "on") || !strcmp(arg, "off")) {
    int on = !strcmp(arg, "on");
    AcquireSRWLockExclusive(&g_lock);
    g_on = on;
    save_on(on);
    if (on)
      out("cx_loc: English on, %d strings in use\n", loc_apply());
    else
      out("cx_loc: English off, %d strings show the game's own text again\n",
          loc_restore());
    ReleaseSRWLockExclusive(&g_lock);
    return;
  }
  if (!strcmp(arg, "reload")) {
    AcquireSRWLockExclusive(&g_lock);
    loc_load();
    out("cx_loc: %d strings from %s, %d in use%s\n", g_loc_n, files_summary(),
        loc_apply(), g_on ? "" : " (custom text is off: cx_loc on)");
    ReleaseSRWLockExclusive(&g_lock);
    return;
  }
  if (!strcmp(arg, "apply")) {
    AcquireSRWLockExclusive(&g_lock);
    loc_apply();
    ReleaseSRWLockExclusive(&g_lock);
    return;
  }
  if (!strcmp(arg, "playlists")) {
    int on = Cmd_Argc() >= 3 ? !strcmp(Cmd_Argv(2), "on") : g_playlist_on;
    if (Cmd_Argc() >= 3 && strcmp(Cmd_Argv(2), "on") &&
        strcmp(Cmd_Argv(2), "off")) {
      out("usage: cx_loc playlists [on|off]\n");
      return;
    }
    if (Cmd_Argc() >= 3) {
      g_playlist_on = on;
      save_playlist_on(on);
    }
    out("cx_loc: playlist text %s%s; the change applies the next time the "
        "playlist publisher is parsed\n",
        g_playlist_on ? "English" : "as shipped",
        g_playlist_hooked ? "" : " (playlist hook not installed)");
    return;
  }
  if (!strcmp(arg, "dump")) {
    if (Cmd_Argc() < 3) {
      out("usage: cx_loc dump <file> [all]\n");
      return;
    }
    AcquireSRWLockExclusive(&g_lock);
    loc_dump(Cmd_Argv(2), Cmd_Argc() >= 4 && !strcmp(Cmd_Argv(3), "all"));
    ReleaseSRWLockExclusive(&g_lock);
    return;
  }
  if (!strcmp(arg, "skipped")) {
    int i, count = 0;
    AcquireSRWLockShared(&g_lock);
    for (i = 0; i < g_loc_n; i++) {
      if (g_loc[i].skipped) {
        out("  skipped: %s\n", g_loc[i].key);
        count++;
      }
    }
    ReleaseSRWLockShared(&g_lock);
    out("cx_loc skipped: %d key(s) omitted due to &&n placeholder mismatch\n",
        count);
    return;
  }
  if (arg[0]) {
    __try {
      const char **slot = slot_of(arg);
      out("%s = \"%s\"\n", arg, slot && *slot ? *slot : "(not loaded)");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return;
  }
  out("cx_loc: custom text %s; lookup hook %s; playlist text %s; %d strings "
      "from %s, %d in use, %d left out (cx_loc skipped)\n",
      g_on ? "on" : "off (english=0)", g_loc_find_hooked ? "active" : "off",
      g_playlist_on ? "English" : "as shipped", g_loc_n, files_summary(),
      g_loc_applied, g_loc_skipped);
}

/* Built-in synthetic LocalizeEntry {value, name} fallbacks for retail 3.19
 * error keys missing from both fastfile zones and r1xo-english.txt (used only
 * when neither loaded zones nor user/official localization files define key). */
static const char *const g_builtin_fallbacks[][2] = {
    {"Supply drop not found.", "SF_UI_ERROR_REWARD_SUPPLY_DROP_NOT_FOUND"},
    {"Invalid reward response from server.", "SF_UI_ERROR_REWARD_INVALID_RESPONSE"},
    {"No daily challenge rerolls remaining.", "SF_UI_ERROR_REWARD_CHALLENGE_TOO_MANY_REROLLS"},
    {"Insufficient funds to reroll challenge.", "SF_UI_ERROR_REWARD_CHALLENGE_REROLL_INSUFFICIENT_FUNDS"},
};

static void *builtin_fallback_entry(const char *key) {
  size_t i;
  for (i = 0; i < sizeof(g_builtin_fallbacks) / sizeof(g_builtin_fallbacks[0]); i++) {
    if (!_stricmp(g_builtin_fallbacks[i][1], key))
      return (void *)g_builtin_fallbacks[i];
  }
  return NULL;
}

/* 3.19 SEH_StringEd_GetString -> DB_FindXAsset(27, key, 0) hook.
 * Fast path uses a shared lock and returns immediately when already patched;
 * only the first lookup of an unpatched key after a zone load takes the
 * exclusive lock. */
static void *__cdecl loc_find_asset_hook(int type, const char *key,
                                         int allow_default) {
  void *entry = g_orig_find_asset(type, key, allow_default);
  const char **loc = (const char **)entry;
  int need_patch = 0;
  if (!key || !key[0] || !g_on)
    return entry;
  if (!loc) {
    /* Key is absent from loaded fastfile zones (e.g. SF_UI_CYBORGS_REVIVE_TOKEN_*
     * in Survival / Zombies Arena). Return a synthetic LocalizeEntry {value, name}
     * from r1xo-english.txt so SEH_StringEd_GetString (0x74FF70) resolves it. */
    void *synth_entry = NULL;
    AcquireSRWLockShared(&g_lock);
    if (g_on && g_loc_n) {
      struct loc_entry *mine = find_key(key);
      if (mine && mine->synth[0])
        synth_entry = (void *)mine->synth;
    }
    ReleaseSRWLockShared(&g_lock);
    if (!synth_entry)
      synth_entry = builtin_fallback_entry(key);
    return synth_entry;
  }
  AcquireSRWLockShared(&g_lock);
  if (g_on && g_loc_n) {
    struct loc_entry *mine = find_key(key);
    if (mine) {
      __try {
        if (*loc && *loc != mine->text &&
            !(mine->skipped && mine->slot == loc))
          need_patch = 1;
      } __except (EXCEPTION_EXECUTE_HANDLER) {
        need_patch = 0;
      }
    }
  }
  ReleaseSRWLockShared(&g_lock);
  if (!need_patch)
    return entry;
  AcquireSRWLockExclusive(&g_lock);
  if (g_on && g_loc_n) {
    struct loc_entry *mine = find_key(key);
    if (mine) {
      __try {
        if (*loc && *loc != mine->text &&
            !(mine->skipped && mine->slot == loc)) {
          if (placeholders(*loc) != placeholders(mine->text)) {
            if (!mine->skipped || mine->slot != loc)
              g_loc_skipped++;
            mine->slot = loc;
            mine->orig = *loc;
            mine->skipped = 1;
          } else {
            if (mine->slot != loc || mine->skipped)
              g_loc_applied++;
            mine->slot = loc;
            mine->orig = *loc;
            mine->skipped = 0;
            *loc = mine->text;
          }
        }
      } __except (EXCEPTION_EXECUTE_HANDLER) {
      }
    }
  }
  ReleaseSRWLockExclusive(&g_lock);
  return entry;
}

static void loc_read_config(void) {
  char ini[MAX_PATH];
  r1cfg_ini_path(ini, sizeof ini);
  ini[sizeof ini - 1] = 0;
  g_on = r1cfg_int(ini, "english", 1) != 0;
  g_playlist_on = r1cfg_int(ini, "playlist_english", g_on) != 0;
  r1cfg_get(ini, "localization", LOC_CUSTOM_DEFAULT, g_custom, sizeof g_custom);
  g_loc_config_loaded = 1;
}

/* 3.19 early startup (before Com_Init): load the localization table and hook
 * SEH_StringEd_GetString's DB_FindXAsset call so even the earliest Scaleform /
 * menu lookups get translated synchronously. 1 = hooked, 0 = site not found. */
int localize_install_319(void) {
  if (!is_319())
    return 0;
  AcquireSRWLockExclusive(&g_lock);
  if (!g_loc_config_loaded) {
    loc_read_config();
    loc_load();
  }
  ReleaseSRWLockExclusive(&g_lock);
  if (g_loc_find_hooked)
    return 1;
  if (!patch_call(A319_LOC_FIND_CALL, A319_DB_FIND_ASSET,
                  (void *)loc_find_asset_hook, (void **)&g_orig_find_asset))
    return 0;
  g_loc_find_hooked = 1;
  return 1;
}

/* keep thread (50 ms): a changed connection state (a map loading, the lobby
 * again) may have brought new zones; still useful for QA and for background
 * readers (such as discord.c) that read LocalizeEntry slots directly. */
void localize_keep(void) {
  static int last = -1;
  static DWORD again;
  int state;
  if (!g_loc_n || !g_on)
    return;
  __try {
    state = *(volatile int *)A(connstate_va());
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return;
  }
  if (state != last) {
    last = state;
    again = GetTickCount() + 1500; /* once the zones of the new state are in */
    Cbuf_AddText("cx_loc apply\n");
  } else if (again && (LONG)(GetTickCount() - again) >= 0) {
    again = 0;
    Cbuf_AddText("cx_loc apply\n");
  }
}

void localize_register(void) {
  command_add("cx_loc", cmd_cx_loc);
  AcquireSRWLockExclusive(&g_lock);
  if (!g_loc_config_loaded) {
    loc_read_config();
    loc_load();
  } else if (fsmod_dir()) {
    /* A client mod may supply its own r1xo-english.txt / custom files. */
    loc_load();
  }
  if (g_on && g_loc_n)
    loc_apply();
  ReleaseSRWLockExclusive(&g_lock);
  if (g_loc_n)
    out(BRAND_LOG_PREFIX "%d custom strings from %s%s\n", g_loc_n,
        files_summary(), g_on ? "" : " (english=0: not applied)");
}
