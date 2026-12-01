// codjumper: r1-server's start script with r1dbg and the codjumper mod added.
//
// r1-server runs maps/mp/gametypes/_r1_main::init() on every map load and restart, right after the gametype's own
// start-up. cx_mod loads one mod folder, so codjumper starts r1dbg too: the build copies r1dbg's scripts into the
// deployed mods\codjumper (premake5.lua) and this file wins over r1dbg's own _r1_main.

init()
{
	if ( isDefined( level.r1MainStarted ) )
		return;
	level.r1MainStarted = true;

	maps\mp\gametypes\_r1_trophy::init();	// r1-server: deploy and run the trophy system
	maps\mp\gametypes\_r1_admin::init();	// r1-server: the endgame host command
	maps\mp\gametypes\_r1dbg::init();	// r1dbg: command bus and test tools
	maps\mp\gametypes\_cj::init();		// this mod
}
