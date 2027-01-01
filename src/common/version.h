/* r1-mod version, shared by the client DLL and the launcher.
 *
 * SemVer 2.0.0: MAJOR.MINOR.PATCH. Bump MAJOR when saved data/config or the
 * mod API breaks, MINOR for a feature, PATCH for a fix. A build that is not a
 * release appends the channel and premake5.lua's per-build counter:
 * "0.1.0-dev.39" between releases, "0.1.0-ptb.39" on the public testing branch;
 * R1_VERSION_LONG adds the git commit as build metadata ("+f1fd4ea-dirty").
 * A release build defines R1_RELEASE and carries neither suffix. See
 * CHANGELOG.md.
 *
 * R1_VERSION (without build metadata) travels to servers in the connect
 * userinfo (r1_version, component/compat.c) and names releases; the version
 * line, console title, launcher, Discord and logs show R1_VERSION_LONG. */
#ifndef R1_VERSION_H
#define R1_VERSION_H

#if defined(__has_include)
#if __has_include("r1_stamp.h")
#include "r1_stamp.h"
#endif
#endif

/* The base version: the release these builds lead to. */
#define R1_VERSION_MAJOR 0
#define R1_VERSION_MINOR 10
#define R1_VERSION_PATCH 3

/* Plain text for resource files: rc.exe does not expand function-like macros, so FILEVERSION uses the
 * three numbers above and the string fields use this (keep in sync when bumping the version). */
#define R1_VERSION_TEXT "0.10.3"

#define R1_VERSION_STR_(x) #x
#define R1_VERSION_STR(x) R1_VERSION_STR_(x)
#define R1_VERSION_CORE R1_VERSION_STR(R1_VERSION_MAJOR) "." R1_VERSION_STR(R1_VERSION_MINOR) "." \
                       R1_VERSION_STR(R1_VERSION_PATCH)

/* premake5.lua: R1_BUILD_NUM, R1_STAMP and R1_GIT on every build; R1_RELEASE on
 * a clean vX.Y.Z tag or an R1_RELEASE=1 build, otherwise R1_CHANNEL ("dev", or
 * "ptb" on a branch whose name contains ptb). A build made outside premake
 * still gets a stamp. */
#ifndef R1_BUILD_NUM
#define R1_BUILD_NUM "0"
#endif
#ifndef R1_STAMP
#define R1_STAMP __DATE__ " " __TIME__
#endif
#ifndef R1_CHANNEL
#define R1_CHANNEL "dev"
#endif
/* Non-wire identity: "release", "beta" (the public testing branch) or "dev".
 * premake5.lua emits it; Steam presence/lobby data and the launcher log use it,
 * while R1_VERSION (and its connect userinfo r1_version) keeps "-ptb.N". */
#ifndef R1_BUILD_CHANNEL
#if defined(R1_RELEASE)
#define R1_BUILD_CHANNEL "release"
#else
#define R1_BUILD_CHANNEL "dev"
#endif
#endif

#if defined(R1_RELEASE)
#define R1_VERSION R1_VERSION_CORE
#else
#define R1_VERSION R1_VERSION_CORE "-" R1_CHANNEL "." R1_BUILD_NUM
#endif

#if defined(R1_RELEASE) || !defined(R1_GIT)
#define R1_VERSION_LONG R1_VERSION
#else
#define R1_VERSION_LONG R1_VERSION "+" R1_GIT
#endif

#endif
