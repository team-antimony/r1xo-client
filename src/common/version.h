/* r1-mod version, shared by the client DLL and the launcher.
 * Date of the release, YYYY.MM.DD (a second release on the same day adds .2,
 * .3, ...). Between releases the version is the last release's date with -dev
 * and R1_DEV is defined. See CHANGELOG.md.
 *
 * R1_VERSION (the date) travels to servers in the connect userinfo (r1_version,
 * component/compat.c) and names releases. What the banner, console title,
 * launcher and logs show is R1_VERSION_LONG: the release date for release
 * builds, or the git commit (premake5.lua's R1_GIT, with -dirty when dirty) on
 * -dev builds. */
#ifndef R1_VERSION_H
#define R1_VERSION_H

#if defined(__has_include)
#if __has_include("r1_stamp.h")
#include "r1_stamp.h"
#endif
#endif

#define R1_VERSION "2026.12.02"

#if defined(R1_DEV) && defined(R1_GIT)
#define R1_VERSION_LONG R1_GIT
#else
#define R1_VERSION_LONG R1_VERSION
#endif

/* The banner's "build <n> <label> <stamp>" fields: premake5.lua's per-build
 * counter, the kind of build
 * ("ptb" for public testing branch, "dev" between releases; old builds said
 * "nightly" / "latest"), and the build time like "Wed Nov 18 2026 11:45:12PM".
 * A build made outside premake still gets a stamp. */
#ifndef R1_BUILD_NUM
#define R1_BUILD_NUM "0"
#endif
#define R1_BRANCH "ptb"
#ifndef R1_STAMP
#define R1_STAMP __DATE__ " " __TIME__
#endif

#endif
