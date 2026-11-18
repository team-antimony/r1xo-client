/* r1-mod version, shared by the client DLL and the launcher.
 * Date of the release, YYYY.MM.DD (a second release on the same day adds .2, .3, ...). Between releases the
 * version is the last release's date with -dev. See CHANGELOG.md.
 *
 * R1_VERSION (the date) stays internal: it travels to servers in the connect userinfo (r1_version,
 * component/compat.c) and names releases. What the banner, console title, launcher and logs show is
 * R1_VERSION_LONG: the git commit the build came from (premake5.lua defines R1_GIT, with -dirty when the working
 * tree had uncommitted changes), and the date only for a build made outside git. */
#ifndef R1_VERSION_H
#define R1_VERSION_H

#define R1_VERSION "2026.11.11.3-dev"

#ifdef R1_GIT
#define R1_VERSION_LONG R1_GIT
#else
#define R1_VERSION_LONG R1_VERSION
#endif

#endif
