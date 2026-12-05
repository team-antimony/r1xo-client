// r1dbg: r1-server's start script with the debug tools added.
//
// r1-server runs maps/mp/gametypes/_r1_main::init() on every map load and restart, right after the gametype's own
// start-up (R1_StartupGameType), and reads its scripts/r1 copy last: this file, in the mod folder that cx_mod makes
// the native overlay, is the one it runs. It starts what r1-server's own copy starts (the trophy system, the endgame
// host command) and then the debug tools, so the mod works with every game type.

init()
{
	if ( isDefined( level.r1MainStarted ) )
		return;
	level.r1MainStarted = true;

	maps\mp\gametypes\_r1_trophy::init();	// r1-server: deploy and run the trophy system
	maps\mp\gametypes\_r1_admin::init();	// r1-server: the endgame host command
	maps\mp\gametypes\_r1dbg::init();	// this mod
}
