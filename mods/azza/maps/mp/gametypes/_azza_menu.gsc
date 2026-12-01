#include maps\mp\gametypes\_azza;
/*
	azza pages. Labels are fixed strings (each distinct one takes a configstring once per map), so keep them short and
	never build them from changing values; states show as a coloured square, values as numbers.

	Item helpers (_azza.gsc): addSub( page, label, target page, admin ), addAct( page, label, fn, arg, admin ),
	addTog( page, label, key, scope, fn, admin ), addVal( page, label, key, scope, values, fn, admin ).
	scope: "self" (the player's own, self.pers), "level" (game[], this map), "dvar" (key is a server dvar).
*/

build()
{
	main = addPage( "main", "azza", undefined );
	addSub( main, "Self", "self", false );
	addSub( main, "Teleport", "teleport", false );
	addSub( main, "Explosive bullets", "eb", false );
	addSub( main, "Binds", "binds", false );
	addSub( main, "Weapons", "weapons", false );
	addSub( main, "Bolt movement", "bolt", false );
	addSub( main, "Bots", "bots", true );
	addSub( main, "Players", "players", true );
	addSub( main, "Lobby", "lobby", true );
	addSub( main, "Killcam", "killcam", true );
	addSub( main, "Spawnables", "spawn", true );
	addSub( main, "Game", "game", true );

	buildSelf();
	buildTeleport();
	buildEb();
	buildBinds();
	buildWeapons();
	buildBolt();
	buildBots();
	buildPlayers();
	buildLobby();
	buildKillcam();
	buildSpawn();
	buildGame();
}


buildSelf()
{
	page = addPage( "self", "Self", "main" );
	addTog( page, "God mode", "god", "self", maps\mp\gametypes\_azza_self::setGod, false );
	addTog( page, "Infinite ammo", "infammo", "self", maps\mp\gametypes\_azza_self::setInfAmmo, false );
	addAct( page, "Refill ammo", maps\mp\gametypes\_azza_self::refillAct, undefined, false );
	addTog( page, "UFO", "ufo", "self", maps\mp\gametypes\_azza_self::setUfo, false );
	addTog( page, "Third person", "third", "self", maps\mp\gametypes\_azza_self::setThird, false );
	addVal( page, "Field of view", "fov", "self", nums( "1 1.1 1.2 1.3 1.4 1.5" ), maps\mp\gametypes\_azza_self::setFov, false );
	addTog( page, "Prone at game end", "autoprone", "self", undefined, false );
	addAct( page, "Print position", maps\mp\gametypes\_azza_self::printPos, undefined, false );
	addAct( page, "Suicide", maps\mp\gametypes\_azza_self::killSelf, undefined, false );
}


buildTeleport()
{
	page = addPage( "teleport", "Teleport", "main" );
	addAct( page, "Save position", maps\mp\gametypes\_azza_self::savePos, undefined, false );
	addAct( page, "Load position", maps\mp\gametypes\_azza_self::loadPos, undefined, false );
	addTog( page, "Crouch save/load binds", "slbinds", "self", undefined, false );
	addTog( page, "Spawn at saved position", "spawnsave", "self", undefined, false );
	addAct( page, "To crosshair", maps\mp\gametypes\_azza_self::toCrosshair, undefined, false );
	addAct( page, "Up 500", maps\mp\gametypes\_azza_self::goUp, 500, false );
	addAct( page, "Up 2000", maps\mp\gametypes\_azza_self::goUp, 2000, false );
}


buildEb()
{
	page = addPage( "eb", "Explosive bullets", "main" );
	addVal( page, "Range", "ebrange", "self", nums( "0 100 200 350 550 750 1000 100000" ), undefined, false );
	addVal( page, "Delay", "ebdelay", "self", nums( "0 0.1 0.2 0.3 0.5" ), undefined, false );
	addTog( page, "Any weapon", "eball", "self", undefined, false );
	addTog( page, "Mid-air only", "ebair", "self", undefined, false );
	addTog( page, "Hitmarker only", "ebhit", "self", undefined, false );
}


// Each bind's value is the actionslot it sits on (0 = off); crouch + 3/2 stay for save/load when those binds are on.
buildBinds()
{
	page = addPage( "binds", "Binds (actionslot)", "main" );
	labels = [];
	labels["canswap"] = "Canswap";
	labels["instaswap"] = "Instaswap";
	labels["nac"] = "Nac";
	labels["emptyclip"] = "Empty clip";
	labels["onebullet"] = "One bullet";
	labels["removebullet"] = "Remove a bullet";
	labels["refill"] = "Refill ammo";
	labels["bolt"] = "Bolt movement";
	slots = nums( "0 1 2 3 4" );
	for ( i = 0; i < level.azzaBindNames.size; i++ )
	{
		name = level.azzaBindNames[i];
		addVal( page, labels[name], "bind_" + name, "self", slots, undefined, false );
	}
}


buildWeapons()
{
	page = addPage( "weapons", "Weapons", "main" );
	addAct( page, "Random sniper", maps\mp\gametypes\_azza_self::randomSniper, undefined, false );
	addAct( page, "Intervention", maps\mp\gametypes\_azza_self::giveGun, "cheytac_mp", false );
	addAct( page, "MSR", maps\mp\gametypes\_azza_self::giveGun, "msr_mp", false );
	addAct( page, "AS50", maps\mp\gametypes\_azza_self::giveGun, "as50_mp", false );
	addAct( page, "WA2000", maps\mp\gametypes\_azza_self::giveGun, "wa2000_mp", false );
	addAct( page, "M21 EBR", maps\mp\gametypes\_azza_self::giveGun, "m21ebr_mp", false );
	addAct( page, "RSASS", maps\mp\gametypes\_azza_self::giveGun, "rsrt3_mp", false );
	addAct( page, "Throwing knife", maps\mp\gametypes\_azza_self::giveGun, "throwingknife_mp", false );
	addAct( page, "Take held weapon", maps\mp\gametypes\_azza_self::takeHeld, undefined, false );
	addAct( page, "Drop held weapon", maps\mp\gametypes\_azza_self::dropHeld, undefined, false );
}


buildBolt()
{
	page = addPage( "bolt", "Bolt movement", "main" );
	addAct( page, "Add point here", maps\mp\gametypes\_azza_self::boltAdd, undefined, false );
	addAct( page, "Clear points", maps\mp\gametypes\_azza_self::boltClear, undefined, false );
	addAct( page, "Run", maps\mp\gametypes\_azza_self::boltRun, undefined, false );
	addVal( page, "Seconds", "bolttime", "self", nums( "2 1 3 4 5" ), undefined, false );
}


buildBots()
{
	page = addPage( "bots", "Bots", "main" );
	addAct( page, "Add enemy", maps\mp\gametypes\_azza_bots::spawnEnemy, undefined, true );
	addAct( page, "Add friendly", maps\mp\gametypes\_azza_bots::spawnFriendly, undefined, true );
	addAct( page, "Add 5 enemies", maps\mp\gametypes\_azza_bots::spawnEnemies, 5, true );
	addAct( page, "All to crosshair", maps\mp\gametypes\_azza_bots::toCrosshair, undefined, true );
	addAct( page, "Look at me", maps\mp\gametypes\_azza_bots::lookAtMe, undefined, true );
	addAct( page, "Save their spots", maps\mp\gametypes\_azza_bots::saveSpots, undefined, true );
	addAct( page, "Back to spots", maps\mp\gametypes\_azza_bots::loadSpots, undefined, true );
	addAct( page, "Clear spots", maps\mp\gametypes\_azza_bots::clearSpots, undefined, true );
	addTog( page, "Freeze", "botfreeze", "level", maps\mp\gametypes\_azza_bots::setFreeze, true );
	addTog( page, "Move (bot AI)", "botsmove", "level", maps\mp\gametypes\_azza_bots::setMove, true );
	addVal( page, "Stance (0 1 2)", "botstance", "level", nums( "0 1 2" ), maps\mp\gametypes\_azza_bots::setStanceAll, true );
	addAct( page, "Kick all bots", maps\mp\gametypes\_azza_bots::kickBots, undefined, true );
}


buildPlayers()
{
	page = addPage( "players", "Players", "main" );
	page.build = maps\mp\gametypes\_azza_bots::buildPlayers;

	one = addPage( "player", "Player", "players" );
	addAct( one, "Bring to crosshair", maps\mp\gametypes\_azza_bots::playerBring, undefined, true );
	addAct( one, "Go to them", maps\mp\gametypes\_azza_bots::playerGoto, undefined, true );
	addAct( one, "Freeze / unfreeze", maps\mp\gametypes\_azza_bots::playerFreeze, undefined, true );
	addAct( one, "Spawn them here", maps\mp\gametypes\_azza_bots::playerSaveSpot, undefined, true );
	addAct( one, "Normal spawns", maps\mp\gametypes\_azza_bots::playerClearSpot, undefined, true );
	addAct( one, "Kill", maps\mp\gametypes\_azza_bots::playerKill, undefined, true );
	addAct( one, "Kick", maps\mp\gametypes\_azza_bots::playerKick, undefined, true );
}


buildLobby()
{
	page = addPage( "lobby", "Lobby", "main" );
	addVal( page, "Time scale", "azza_timescale", "dvar", nums( "1 0.75 0.5 0.25 0.1" ), maps\mp\gametypes\_azza_lobby::setTimescale, true );
	addTog( page, "Soft land", "azza_softland", "dvar", maps\mp\gametypes\_azza_lobby::setSoftland, true );
	addVal( page, "Gravity", "g_gravity", "dvar", nums( "800 600 400 200 1000" ), undefined, true );
	addVal( page, "Speed", "g_speed", "dvar", nums( "190 220 250 300 400" ), undefined, true );
	addVal( page, "Jump height", "jump_height", "dvar", nums( "39 64 100 200 400" ), undefined, true );
	addVal( page, "Knockback", "g_knockback", "dvar", nums( "1000 2000 5000 10000 0" ), undefined, true );
	addVal( page, "Pickup radius", "player_useRadius", "dvar", nums( "128 250 500 1000" ), undefined, true );
	addVal( page, "Throwback radius", "player_throwbackOuterRadius", "dvar", nums( "160 250 500 1000" ), maps\mp\gametypes\_azza_lobby::setThrowback, true );
}


buildKillcam()
{
	page = addPage( "killcam", "Killcam", "main" );
	addVal( page, "Length (0 default)", "azza_kctime", "dvar", nums( "0 3 5 7 10" ), maps\mp\gametypes\_azza_lobby::setKillcamTime, true );
	addVal( page, "After death", "azza_kcpost", "dvar", nums( "0 1 2 4" ), maps\mp\gametypes\_azza_lobby::setKillcamPost, true );
	addVal( page, "Final kill slow-mo", "azza_fkcscale", "dvar", nums( "0.25 0.5 0.1 1" ), undefined, true );
}


buildSpawn()
{
	page = addPage( "spawn", "Spawnables", "main" );
	addAct( page, "Platform under me", maps\mp\gametypes\_azza_lobby::platform, undefined, true );
	addAct( page, "Crate at crosshair", maps\mp\gametypes\_azza_lobby::crateAtCrosshair, undefined, true );
	addAct( page, "Clear crates", maps\mp\gametypes\_azza_lobby::clearCrates, undefined, true );
	addAct( page, "Bounce here", maps\mp\gametypes\_azza_lobby::bounceHere, undefined, true );
	addAct( page, "Clear bounces", maps\mp\gametypes\_azza_lobby::clearBounces, undefined, true );
}


buildGame()
{
	page = addPage( "game", "Game", "main" );
	addTog( page, "Pause timer", "pausetimer", "level", maps\mp\gametypes\_azza_lobby::setTimerPaused, true );
	addAct( page, "+1 minute", maps\mp\gametypes\_azza_lobby::addMinutes, 1, true );
	addAct( page, "-1 minute", maps\mp\gametypes\_azza_lobby::addMinutes, -1, true );
	addAct( page, "Fast restart", maps\mp\gametypes\_azza_lobby::fastRestart, undefined, true );
	addAct( page, "Restart map", maps\mp\gametypes\_azza_lobby::fullRestart, undefined, true );
}
