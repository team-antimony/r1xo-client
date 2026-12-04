/* Paths in r1-mod.ini may be relative; they are relative to the folder
 * r1-mod.ini is in, never to the current directory (the game, the launcher and
 * the backend each run from a different one). */
#pragma once
/* a translation unit may include this before std_include.h, which then pulls
 * winsock2.h; keep windows.h from pulling the old winsock.h first */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <shlwapi.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>
#pragma comment(lib, "shlwapi.lib")

static __inline int cfgpath_is_absolute(const char *p) {
  return p[0] == '\\' || p[0] == '/' || (p[0] && p[1] == ':');
}

/* A path read from the ini, made full in place against ini_dir (with or without
 * a trailing backslash). Empty and absolute paths stay as they are. */
static __inline void cfgpath_resolve(const char *ini_dir, char *path,
                                     size_t n) {
  char joined[MAX_PATH * 2], full[MAX_PATH];
  size_t dl = strlen(ini_dir);
  DWORD len;
  if (!path[0] || cfgpath_is_absolute(path))
    return;
  _snprintf(joined, sizeof joined - 1, "%s%s%s", ini_dir,
            dl && ini_dir[dl - 1] != '\\' ? "\\" : "", path);
  joined[sizeof joined - 1] = 0;
  len = GetFullPathNameA(joined, sizeof full, full, NULL);
  if (len && len < sizeof full && len < n)
    memcpy(path, full, len + 1);
}

/* The form to store in the ini for the full path `to`: relative to ini_dir;
 * `to` itself when there is no relative form (another drive or share). */
static __inline void cfgpath_relative(const char *ini_dir, const char *to,
                                      char *out, size_t n) {
  char from[MAX_PATH], rel[MAX_PATH];
  const char *r = to;
  size_t len;
  DWORD attr = GetFileAttributesA(to);
  _snprintf(from, sizeof from - 1, "%s", ini_dir);
  from[sizeof from - 1] = 0;
  len = strlen(from);
  if (len > 3 && from[len - 1] == '\\')
    from[len - 1] = 0;
  if (PathRelativePathToA(
          rel, from, FILE_ATTRIBUTE_DIRECTORY, to,
          attr == INVALID_FILE_ATTRIBUTES ? FILE_ATTRIBUTE_NORMAL : attr)) {
    r = rel;
    if (r[0] == '.' && r[1] == '\\')
      r += 2;
    if (!r[0])
      r = ".";
  }
  _snprintf(out, n - 1, "%s", r);
  out[n - 1] = 0;
}
