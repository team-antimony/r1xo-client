#include maps\mp\gametypes\_r1dbg_util;
#include maps\mp\gametypes\_azza_util;
/*
	azza lobby: settings for the whole server (admins only in the menu), slow motion, the killcam, the timer,
	restarts, and things spawned into the map (crates to stand on, bounces).

	Lobby values are server dvars (the menu's "dvar" scope), so they survive a map change. azza_timescale is put back
	on every map load (slow motion does not survive one); the movement and killcam dvars keep themselves.

	Final killcam: the stock one slows to 0.25 (_killcam.gsc doFinalKillCamFX). With azza_fkcscale set to another
	value, azza marks level.doingFinalKillcamFx before it starts, which makes the stock effect skip, and runs the
	same timeline with its own scale (1 = no slow motion).
*/

init()
{
	level.azzaScale = 1.0;
	level.azzaCrates = [];
	level.azzaBounces = [];

	addVerb( "slowmo", "level", ::verbSlowmo, "slowmo <scale>: azza time scale (1 normal, 0.5 half speed)" );
	addVerb( "softland", "level", ::verbSoftland, "softland [0|1]: no fall damage" );

	level thread reapply();
	level thread watchGameEnd();
	level thread bounceLoop();
}


addVerb( name, kind, fn, usage )
{
	maps\mp\gametypes\_r1dbg::addVerb( name, kind, fn, "azza", usage );
}


onSpawned()
{
}


reapply()
{
	wait 1;
	scale = getDvarFloat( "azza_timescale" );
	if ( getDvar( "azza_timescale" ) != "" && scale != 1 )
		setTimescale( scale );
}


/*
	time scale (setSlowMotion: r1-server codol_script_slowmotion.c, sent to the clients). r1-mod's client resets the
	engine time scale outside 0.05..4, so the menu offers 0.1 and up.
*/
setTimescale( scale )
{
	if ( scale <= 0 )
		scale = 1;
	setSlowMotion( level.azzaScale, scale, 0.3 );
	level.azzaScale = scale;
}


/*
	movement and damage dvars
*/
setSoftland( on )
{
	if ( on )
	{
		setDvar( "bg_fallDamageMinHeight", 9998 );
		setDvar( "bg_fallDamageMaxHeight", 9999 );
	}
	else
	{
		setDvar( "bg_fallDamageMinHeight", 128 );
		setDvar( "bg_fallDamageMaxHeight", 300 );
	}
}


setThrowback( radius )
{
	setDvar( "player_throwbackInnerRadius", radius * 0.56 );
	setDvar( "player_throwbackOuterRadius", radius );
}


setKillcamTime( seconds )
{
	if ( seconds <= 0 )
		setDvar( "scr_killcam_time", "" );
	else
		setDvar( "scr_killcam_time", seconds );
}


setKillcamPost( seconds )
{
	if ( seconds <= 0 )
		setDvar( "scr_killcam_posttime", "" );
	else
		setDvar( "scr_killcam_posttime", seconds );
}


/*
	game end: final killcam slow motion, auto prone
*/
watchGameEnd()
{
	level waittill( "game_ended" );
	level thread autoProne();

	scale = 0.25;
	if ( getDvar( "azza_fkcscale" ) != "" )
		scale = getDvarFloat( "azza_fkcscale" );
	if ( scale == 0.25 )
		return;
	level.doingFinalKillcamFx = true;

	// the final killcam starts after the end-of-round scoreboard; give up after a minute (no kill, no killcam)
	for ( t = 0; t < 1200 && !level.showingFinalKillcam; t++ )
		wait 0.05;
	if ( !level.showingFinalKillcam )
		return;

	camTime = 4.0;
	if ( getDvar( "scr_killcam_time" ) != "" )
		camTime = getDvarFloat( "scr_killcam_time" );
	into = camTime;
	if ( into > 1.0 )
	{
		into = 1.0;
		wait( camTime - 1.0 );
	}
	if ( scale < 1 )
	{
		setSlowMotion( 1.0, scale, into );
		wait( into + 0.5 );
		setSlowMotion( scale, 1, 1.0 );
	}
	level.doingFinalKillcamFx = undefined;
}


autoProne()
{
	for ( i = 0; i < level.players.size; i++ )
	{
		p = level.players[i];
		if ( isAlive( p ) && p pGet( "autoprone" ) )
			p setStance( "prone" );
	}
}


/*
	timer and restarts
*/
setTimerPaused( on )
{
	if ( on )
		maps\mp\gametypes\_gamelogic::pauseTimer();
	else
		maps\mp\gametypes\_gamelogic::resumeTimer();
}


addMinutes( minutes )
{
	name = "scr_" + level.gameType + "_timelimit";
	limit = getDvarFloat( name ) + minutes;
	if ( limit < 1 )
		limit = 1;
	setDvar( name, limit );
	self say( "time limit " + limit + " min" );
}


fastRestart( arg )
{
	map_restart( true );
}


fullRestart( arg )
{
	map_restart( false );
}


/*
	spawnables: crates with the care package's collision (QA's _airdrop keeps it in level.airDropCrateCollision)
*/
crateAt( origin, yaw )
{
	if ( !isDefined( level.airDropCrateCollision ) || !isDefined( level.airDropCrates ) || !level.airDropCrates.size )
		return undefined;
	crate = spawn( "script_model", origin );
	crate setModel( level.airDropCrates[0].model );
	crate.angles = ( 0, yaw, 0 );
	crate cloneBrushmodelToScriptmodel( level.airDropCrateCollision );
	level.azzaCrates[level.azzaCrates.size] = crate;
	return crate;
}


noCrates()
{
	if ( isDefined( level.airDropCrateCollision ) && isDefined( level.airDropCrates ) && level.airDropCrates.size )
		return false;
	self say( "this map has no care package to copy" );
	return true;
}


platform( arg )
{
	if ( self noCrates() || !isAlive( self ) )
		return;
	angles = self getPlayerAngles();
	yaw = angles[1];
	forward = anglesToForward( ( 0, yaw, 0 ) );
	right = anglesToRight( ( 0, yaw, 0 ) );
	base = self.origin - ( 0, 0, 20 );
	for ( x = -1; x <= 1; x++ )
	{
		for ( y = -1; y <= 1; y++ )
			crateAt( base + forward * ( x * 56 ) + right * ( y * 30 ), yaw );
	}
}


crateAtCrosshair( arg )
{
	if ( self noCrates() )
		return;
	angles = self getPlayerAngles();
	crateAt( self maps\mp\gametypes\_azza_self::crosshairSpot(), angles[1] );
}


clearCrates( arg )
{
	for ( i = 0; i < level.azzaCrates.size; i++ )
	{
		if ( isDefined( level.azzaCrates[i] ) )
			level.azzaCrates[i] delete();
	}
	level.azzaCrates = [];
}


/*
	bounces: a spot where a falling player is thrown back up (the z velocity turned around and a little stronger)
*/
bounceHere( arg )
{
	if ( !isAlive( self ) )
		return;
	level.azzaBounces[level.azzaBounces.size] = self.origin;
	self say( "bounce " + level.azzaBounces.size + " placed" );
}


clearBounces( arg )
{
	level.azzaBounces = [];
	self say( "bounces cleared" );
}


bounceLoop()
{
	level endon( "game_ended" );
	for ( ;; )
	{
		wait 0.05;
		if ( !level.azzaBounces.size )
			continue;
		for ( i = 0; i < level.players.size; i++ )
		{
			p = level.players[i];
			if ( !isAlive( p ) || ( isDefined( p.azzaBounceUntil ) && p.azzaBounceUntil > getTime() ) )
				continue;
			velocity = p getVelocity();
			if ( velocity[2] > -150 )
				continue;
			for ( b = 0; b < level.azzaBounces.size; b++ )
			{
				spot = level.azzaBounces[b];
				dz = p.origin[2] - spot[2];
				if ( dz < -10 || dz > 60 )
					continue;
				if ( distance2D( p.origin, spot ) > 50 )
					continue;
				p setVelocity( ( velocity[0], velocity[1], 0 - velocity[2] * 1.15 ) );
				p.azzaBounceUntil = getTime() + 500;
				break;
			}
		}
	}
}


/*
	r1dbg commands
*/
verbSlowmo( args, spec )
{
	scale = float( dbgArg( args, 0, "1" ) );
	setDvar( "azza_timescale", scale );
	setTimescale( scale );
	dbgOut( "slowmo " + scale );
}


verbSoftland( args, spec )
{
	on = dbgSwitch( args, 0, getDvarInt( "azza_softland" ) != 0 );
	setDvar( "azza_softland", int( on ) );
	setSoftland( on );
	dbgOut( "softland " + on );
}
