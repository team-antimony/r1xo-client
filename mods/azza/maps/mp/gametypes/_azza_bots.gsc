#include maps\mp\gametypes\_r1dbg_util;
#include maps\mp\gametypes\_azza_util;
/*
	azza bots: test clients for trickshot lobbies, and the per-player page.

	A bot is added with addTestClient and marked as a CoDOL combat bot (codolCombatBot, a class from the bot class
	table), because a test client without that mark gets a human's profile class and the loadout code raises. The
	native bot AI (r1-server codol_bot.c) is switched off on every spawn unless "Bots move" is on, so azza bots stand
	where they are put. That applies to every bot on the server, also the scr_codol_bots training bots.

	A player's saved spot (key botspot, set from the bots page or a player's page) is where they come back on every
	spawn: bots and humans alike.
*/

init()
{
	addVerb( "abot", "level", ::verbBot, "abot <enemy|friendly|axis|allies|auto> [n]: add azza bots (they stand still)" );
	addVerb( "abotkick", "level", ::verbKick, "abotkick: kick every bot" );
	addVerb( "abottp", "level", ::verbToCrosshair, "abottp: every bot to the first human's crosshair" );
	addVerb( "abotfreeze", "level", ::verbFreeze, "abotfreeze [0|1]: freeze every bot" );
}


addVerb( name, kind, fn, usage )
{
	maps\mp\gametypes\_r1dbg::addVerb( name, kind, fn, "azza", usage );
}


onSpawned()
{
	self endon( "disconnect" );
	self endon( "death" );
	// after _codol_bots' own spawn handler, which turns the AI on
	wait 0.1;
	spot = self pVal( "botspot", undefined );
	if ( isDefined( spot ) )
	{
		self setOrigin( spot );
		self setPlayerAngles( self pVal( "botang", ( 0, 0, 0 ) ) );
	}
	if ( !azIsBot( self ) )
		return;
	self applyAi();
	if ( lGet( "botfreeze" ) || self pGet( "frozen" ) )
		self freezeControls( true );
	self applyStance();
}


applyAi()
{
	self enableCombatBot( lGet( "botsmove" ) != 0 );
}


applyStance()
{
	stance = lVal( "botstance", 0 );
	if ( stance == 1 )
		self setStance( "crouch" );
	else if ( stance == 2 )
		self setStance( "prone" );
	else
		self setStance( "stand" );
}


bots()
{
	return dbgBots();
}


/*
	adding and removing
*/
// side: "enemy" or "friendly" (relative to self), or a team name, or "auto"
addBot( side )
{
	team = side;
	if ( side == "enemy" || side == "friendly" )
	{
		mine = "allies";
		if ( isDefined( self ) && isDefined( self.pers ) && isDefined( self.pers["team"] ) && self.pers["team"] != "spectator" )
			mine = self.pers["team"];
		team = mine;
		if ( side == "enemy" )
		{
			if ( mine == "allies" )
				team = "axis";
			else
				team = "allies";
		}
	}
	if ( !level.teamBased )
		team = "auto";

	if ( !isDefined( game["azzaBotSerial"] ) )
		game["azzaBotSerial"] = 0;
	game["azzaBotSerial"]++;
	bot = addTestClient( "azza bot " + game["azzaBotSerial"] );
	if ( !isDefined( bot ) )
	{
		self say( "no free player slot for a bot" );
		return;
	}
	bot.codolCombatBot = true;
	bot.codolBotClass = randomInt( 9 );
	bot.pers["codolCombatBot"] = true;
	bot.pers["codolBotClass"] = bot.codolBotClass;
	bot thread enterBot( team );
}


enterBot( team )
{
	self endon( "disconnect" );
	wait 1;
	if ( team == "axis" )
		self [[ level.axis ]]();
	else if ( team == "allies" )
		self [[ level.allies ]]();
	else
		self [[ level.autoassign ]]();
	wait 0.25;
	self.selectedClass = true;
	self [[ level.class ]]( "class0" );
}


spawnEnemy( arg )
{
	self addBot( "enemy" );
}


spawnFriendly( arg )
{
	self addBot( "friendly" );
}


spawnEnemies( count )
{
	for ( i = 0; i < count; i++ )
	{
		self addBot( "enemy" );
		wait 0.3;
	}
}


kickBots( arg )
{
	n = kickAll();
	self say( n + " bot(s) kicked" );
}


// One at a time: a kick can free another client (a round restart's leftovers), so check each before kicking it.
kickAll()
{
	list = bots();
	n = 0;
	for ( i = 0; i < list.size; i++ )
	{
		if ( !isDefined( list[i] ) || !isPlayer( list[i] ) )
			continue;
		kick( list[i] getEntityNumber() );
		n++;
		wait 0.05;
	}
	return n;
}


clearSpot()
{
	if ( isDefined( self.pers["azza"] ) )
	{
		self.pers["azza"]["botspot"] = undefined;
		self.pers["azza"]["botang"] = undefined;
	}
}


/*
	placing
*/
toCrosshair( arg )
{
	list = bots();
	spot = self maps\mp\gametypes\_azza_self::crosshairSpot();
	angles = self getPlayerAngles();
	yaw = angles[1];
	right = anglesToRight( ( 0, yaw, 0 ) );
	for ( i = 0; i < list.size; i++ )
	{
		if ( !isAlive( list[i] ) )
			continue;
		side = ( i - ( list.size - 1 ) / 2 ) * 40;
		list[i] setOrigin( spot + right * side );
		list[i] setPlayerAngles( ( 0, yaw + 180, 0 ) );
	}
}


lookAtMe( arg )
{
	list = bots();
	eye = self getEye();
	for ( i = 0; i < list.size; i++ )
	{
		if ( isAlive( list[i] ) )
			list[i] setPlayerAngles( vectorToAngles( eye - list[i] getEye() ) );
	}
}


saveSpots( arg )
{
	list = bots();
	count = 0;
	for ( i = 0; i < list.size; i++ )
	{
		if ( !isAlive( list[i] ) )
			continue;
		list[i] pSet( "botspot", list[i].origin );
		list[i] pSet( "botang", list[i] getPlayerAngles() );
		count++;
	}
	self say( count + " bot spot(s) saved: they come back there on every spawn" );
}


loadSpots( arg )
{
	list = bots();
	for ( i = 0; i < list.size; i++ )
	{
		spot = list[i] pVal( "botspot", undefined );
		if ( isAlive( list[i] ) && isDefined( spot ) )
		{
			list[i] setOrigin( spot );
			list[i] setPlayerAngles( list[i] pVal( "botang", ( 0, 0, 0 ) ) );
		}
	}
}


clearSpots( arg )
{
	list = bots();
	for ( i = 0; i < list.size; i++ )
		list[i] clearSpot();
	self say( "bot spots cleared" );
}


setFreeze( on )
{
	list = bots();
	for ( i = 0; i < list.size; i++ )
		list[i] freezeControls( on || list[i] pGet( "frozen" ) );
}


setMove( on )
{
	list = bots();
	for ( i = 0; i < list.size; i++ )
	{
		if ( isAlive( list[i] ) )
			list[i] applyAi();
	}
}


setStanceAll( value )
{
	list = bots();
	for ( i = 0; i < list.size; i++ )
	{
		if ( isAlive( list[i] ) )
			list[i] applyStance();
	}
}


/*
	the players page: one row per player, each opening the "player" page for that player (self.azzaArg = entity number)
*/
buildPlayers()
{
	items = [];
	for ( i = 0; i < level.players.size; i++ )
	{
		p = level.players[i];
		item = maps\mp\gametypes\_azza::newItem( undefined, p.name + " >", "sub", true );
		item.fn = "player";
		item.arg = p getEntityNumber();
		items[items.size] = item;
	}
	return items;
}


chosen()
{
	if ( !isDefined( self.azzaArg ) )
		return undefined;
	for ( i = 0; i < level.players.size; i++ )
	{
		if ( level.players[i] getEntityNumber() == self.azzaArg )
			return level.players[i];
	}
	self say( "that player has left" );
	return undefined;
}


playerBring( arg )
{
	p = self chosen();
	if ( !isDefined( p ) || !isAlive( p ) )
		return;
	angles = self getPlayerAngles();
	p setOrigin( self maps\mp\gametypes\_azza_self::crosshairSpot() );
	p setPlayerAngles( ( 0, angles[1] + 180, 0 ) );
}


playerGoto( arg )
{
	p = self chosen();
	if ( !isDefined( p ) || !isAlive( p ) || !isAlive( self ) )
		return;
	self setOrigin( p.origin + anglesToForward( p getPlayerAngles() ) * -64 );
	self setPlayerAngles( p getPlayerAngles() );
}


playerFreeze( arg )
{
	p = self chosen();
	if ( !isDefined( p ) )
		return;
	on = !p pGet( "frozen" );
	p pSet( "frozen", on );
	p freezeControls( on || ( azIsBot( p ) && lGet( "botfreeze" ) ) );
	self say( p.name + " frozen " + onOff( on ) );
}


playerSaveSpot( arg )
{
	p = self chosen();
	if ( !isDefined( p ) || !isAlive( p ) )
		return;
	p pSet( "botspot", p.origin );
	p pSet( "botang", p getPlayerAngles() );
	self say( p.name + " spawns here from now on" );
}


playerClearSpot( arg )
{
	p = self chosen();
	if ( !isDefined( p ) )
		return;
	p clearSpot();
	self say( p.name + ": normal spawns" );
}


playerKill( arg )
{
	p = self chosen();
	if ( isDefined( p ) && isAlive( p ) )
		p suicide();
}


playerKick( arg )
{
	p = self chosen();
	if ( !isDefined( p ) )
		return;
	if ( p == self )
	{
		self say( "that is you" );
		return;
	}
	kick( p getEntityNumber() );
	self maps\mp\gametypes\_azza::azOpen( "players" );
}


/*
	r1dbg commands (level verbs: [[fn]]( args, spec ), acting for the first human)
*/
verbBot( args, spec )
{
	side = dbgArg( args, 0, "enemy" );
	count = int( dbgArg( args, 1, "1" ) );
	host = dbgHost();
	if ( !isDefined( host ) )
	{
		dbgOut( "abot: needs a player on the server to add bots for" );
		return;
	}
	for ( i = 0; i < count; i++ )
	{
		host addBot( side );
		wait 0.3;
	}
	dbgOut( "abot: " + count + " " + side );
}


verbKick( args, spec )
{
	dbgOut( "abotkick: " + kickAll() );
}


verbToCrosshair( args, spec )
{
	host = dbgHost();
	if ( isDefined( host ) && isAlive( host ) )
		host toCrosshair( undefined );
}


verbFreeze( args, spec )
{
	on = dbgSwitch( args, 0, lGet( "botfreeze" ) );
	lSet( "botfreeze", on );
	setFreeze( on );
	dbgOut( "abotfreeze " + on );
}
