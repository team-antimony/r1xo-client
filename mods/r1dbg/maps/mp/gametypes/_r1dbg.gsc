#include maps\mp\gametypes\_r1dbg_util;
/*
	r1dbg: test tools for r1-mod development (weapon ports, skins, view models, character models, emotes).

	Commands arrive through the server dvar r1dbg, polled 20 times a second, the same bus r1-server's endgame and the
	1.1.1.13 trainer use. From the r1-mod console:

		cx_rcon set r1dbg give ak47_mp
		cx_rcon set r1dbg @bots give m4a1_mp
		cx_rcon set r1dbg spawn me | wait 1 | spin 45

	A line is "[@target] <command> [arguments]"; "|" separates commands that run one after another, and "wait <s>"
	pauses between them. The target is me (the first human, default), all, bots, humans, an entity number or part
	of a player name; "target <spec>" changes the default (dvar r1dbg_target). Output goes to every human player's
	message window, the server log and the dvar r1dbg_out. "help" lists the commands.

	Files: _r1dbg_util (helpers), _r1dbg_weapons (weapons and the weapon list), _r1dbg_models (player models, view
	models, dummies, animations and emotes), _r1dbg_hud (the on-screen readout). Started by _r1_main.gsc.
*/

init()
{
	level.r1dbg_verbs = [];
	level.r1dbg_verbNames = [];
	level.r1dbg_groups = [];
	level.r1dbg_lists = [];
	level.r1dbg_listPos = [];
	level.r1dbg_listKind = "w";
	level.r1dbg_saved = [];
	level.r1dbg_auto = 0;

	setDvar( "r1dbg", "" );
	setDvar( "r1dbg_out", "" );
	if ( getDvar( "r1dbg_target" ) == "" )
		setDvar( "r1dbg_target", "me" );

	registerCore();
	maps\mp\gametypes\_r1dbg_weapons::init();
	maps\mp\gametypes\_r1dbg_models::init();
	maps\mp\gametypes\_r1dbg_hud::init();
	maps\mp\gametypes\_r1dbg_measure::init();

	level thread watchBus();
	level thread onPlayerConnect();
	codolPrintLn( "r1dbg: ready on " + getDvar( "mapname" ) + " (" + getDvar( "g_gametype" ) + "), " + level.r1dbg_verbNames.size + " commands; cx_rcon set r1dbg help" );
}


/*
	Commands. kind "level" runs once as [[fn]]( args, spec ); kind "player" runs on each target as
	target [[fn]]( args ), each in its own thread, so a script error in one stops only that command.
*/
addVerb( name, kind, fn, group, usage )
{
	verb = spawnStruct();
	verb.name = name;
	verb.kind = kind;
	verb.fn = fn;
	verb.group = group;
	verb.usage = usage;
	level.r1dbg_verbs[name] = verb;
	level.r1dbg_verbNames[level.r1dbg_verbNames.size] = name;

	known = false;
	for ( i = 0; i < level.r1dbg_groups.size; i++ )
	{
		if ( level.r1dbg_groups[i] == group )
			known = true;
	}
	if ( !known )
		level.r1dbg_groups[level.r1dbg_groups.size] = group;
}


registerCore()
{
	addVerb( "help", "level", ::verbHelp, "core", "help [group|command]: the groups, a group's commands, or one command" );
	addVerb( "target", "level", ::verbTarget, "core", "target [spec]: default target (me, all, bots, humans, <entity number>, <part of a name>)" );
	addVerb( "players", "level", ::verbPlayers, "core", "players: entity number, name, team, bot or human, alive" );
	addVerb( "info", "player", ::verbInfo, "core", "info: weapon, ammo, models, view model, position" );
	addVerb( "pos", "player", ::verbPos, "core", "pos: origin and view angles" );
	addVerb( "tp", "player", ::verbTp, "core", "tp <x> <y> <z> [yaw] | tp <player>: move there" );
	addVerb( "save", "player", ::verbSave, "core", "save [name]: remember where the target stands and looks" );
	addVerb( "load", "player", ::verbLoad, "core", "load [name]: go back to a saved spot" );
	addVerb( "bring", "level", ::verbBring, "core", "bring [distance]: line the targets up in front of you, facing you (with @bots)" );
	addVerb( "freeze", "player", ::verbFreeze, "core", "freeze [0|1]: freeze controls" );
	addVerb( "god", "player", ::verbGod, "core", "god [0|1]: full health all the time" );
	addVerb( "hide", "player", ::verbHide, "core", "hide: hide the player model" );
	addVerb( "show", "player", ::verbShow, "core", "show: show the player model" );
	addVerb( "third", "player", ::verbThird, "core", "third [0|1]: third person camera (client dvar camera_thirdPerson)" );
	addVerb( "fov", "player", ::verbFov, "core", "fov <scale>: field of view scale (client dvar 582, cg_fovScale; 1 = normal)" );
	addVerb( "cdvar", "player", ::verbClientDvar, "core", "cdvar <name> <value>: set a client dvar on the target" );
	addVerb( "dvar", "level", ::verbDvar, "core", "dvar <name> [value]: show or set a server dvar" );
	addVerb( "bots", "level", ::verbBots, "core", "bots <n>: keep n training bots (scr_codol_bots; the map needs bot waypoints)" );

	addVerb( "wlist", "level", ::verbWeaponList, "lists", "wlist <names...> | file <name> | add <names...> | show | clear: the weapon list" );
	addVerb( "mlist", "level", ::verbModelList, "lists", "mlist ...: the model list (for the selected dummy), same forms as wlist" );
	addVerb( "alist", "level", ::verbAnimList, "lists", "alist ...: the animation list (for the selected dummy), same forms as wlist" );
	addVerb( "use", "level", ::verbUse, "lists", "use <w|m|a>: the list next/prev/goto/auto step through" );
	addVerb( "next", "level", ::verbNext, "lists", "next [n]: the next item of the list in use (weapons go to the target)" );
	addVerb( "prev", "level", ::verbPrev, "lists", "prev [n]: the previous item" );
	addVerb( "goto", "level", ::verbGoto, "lists", "goto <n|name>: item n (1 = first) or the item with that name" );
	addVerb( "again", "level", ::verbAgain, "lists", "again: apply the current item again" );
	addVerb( "auto", "level", ::verbAuto, "lists", "auto <seconds>: step through the rest of the list by itself; stop ends it" );
	addVerb( "stop", "level", ::verbStop, "lists", "stop: end auto" );
	addVerb( "where", "level", ::verbWhere, "lists", "where: list in use, position and current item" );
}


watchBus()
{
	for ( ;; )
	{
		wait 0.05;
		line = getDvar( "r1dbg" );
		if ( line == "" )
			continue;
		setDvar( "r1dbg", "" );
		codolPrintLn( "r1dbg> " + line );
		level thread runLine( line );
	}
}


runLine( line )
{
	parts = strTok( line, "|" );
	for ( p = 0; p < parts.size; p++ )
	{
		words = strTok( parts[p], " " );
		if ( !words.size )
			continue;
		if ( toLower( words[0] ) == "wait" )
		{
			seconds = 1.0;
			if ( words.size > 1 )
				seconds = float( words[1] );
			if ( seconds < 0.05 )
				seconds = 0.05;
			wait seconds;
			continue;
		}
		dispatch( words );
		// the commands of this part start before the next part runs
		wait 0.05;
	}
}


dispatch( words )
{
	spec = undefined;
	if ( getSubStr( words[0], 0, 1 ) == "@" )
	{
		spec = getSubStr( words[0], 1, words[0].size );
		rest = [];
		for ( i = 1; i < words.size; i++ )
			rest[rest.size] = words[i];
		words = rest;
		if ( !words.size )
		{
			dbgOut( "@" + spec + ": no command" );
			return;
		}
	}

	name = toLower( words[0] );
	args = [];
	for ( i = 1; i < words.size; i++ )
		args[args.size] = words[i];

	if ( !isDefined( level.r1dbg_verbs[name] ) )
	{
		dbgOut( "unknown command '" + name + "' (help lists them)" );
		return;
	}
	verb = level.r1dbg_verbs[name];

	if ( !isDefined( spec ) )
		spec = getDvar( "r1dbg_target" );

	if ( verb.kind == "level" )
	{
		level thread [[ verb.fn ]]( args, spec );
		return;
	}

	targets = dbgResolve( spec );
	if ( !targets.size )
	{
		dbgOut( name + ": no player matches '" + spec + "'" );
		return;
	}
	for ( i = 0; i < targets.size; i++ )
		targets[i] thread [[ verb.fn ]]( args );
}


onPlayerConnect()
{
	for ( ;; )
	{
		level waittill( "connected", player );
		player thread onPlayerSpawned();
	}
}


// Settings that belong to a life are put back on every spawn.
onPlayerSpawned()
{
	self endon( "disconnect" );
	for ( ;; )
	{
		self waittill( "spawned_player" );
		if ( isDefined( self.r1dbg_god ) && self.r1dbg_god )
			self thread godLoop();
		if ( isDefined( self.r1dbg_frozen ) && self.r1dbg_frozen )
			self freezeControls( true );
		self maps\mp\gametypes\_r1dbg_weapons::onSpawned();
		self maps\mp\gametypes\_r1dbg_hud::onSpawned();
	}
}


/*
	core
*/
verbHelp( args, spec )
{
	if ( !args.size )
	{
		text = "";
		for ( i = 0; i < level.r1dbg_groups.size; i++ )
			text = text + " " + level.r1dbg_groups[i];
		dbgOut( "r1dbg groups:" + text + " (help <group>, help <command>)" );
		dbgOut( "line: [@me|all|bots|humans|<num>|<name>] <command> [args] [| wait <s> | <command> ...]" );
		return;
	}
	key = toLower( args[0] );
	if ( isDefined( level.r1dbg_verbs[key] ) )
	{
		dbgOut( level.r1dbg_verbs[key].usage );
		return;
	}
	count = 0;
	for ( i = 0; i < level.r1dbg_verbNames.size; i++ )
	{
		verb = level.r1dbg_verbs[level.r1dbg_verbNames[i]];
		if ( verb.group != key )
			continue;
		dbgOut( verb.usage );
		count++;
	}
	if ( !count )
		dbgOut( "help: no group or command '" + key + "'" );
}


verbTarget( args, spec )
{
	if ( args.size )
		setDvar( "r1dbg_target", args[0] );
	spec = getDvar( "r1dbg_target" );
	targets = dbgResolve( spec );
	names = "";
	for ( i = 0; i < targets.size; i++ )
		names = names + " " + targets[i].name;
	dbgOut( "target " + spec + ":" + names );
}


verbPlayers( args, spec )
{
	for ( i = 0; i < level.players.size; i++ )
	{
		p = level.players[i];
		kind = "human";
		if ( dbgIsBot( p ) )
			kind = "bot";
		team = "none";
		if ( isDefined( p.pers ) && isDefined( p.pers["team"] ) )
			team = p.pers["team"];
		state = "dead";
		if ( isAlive( p ) )
			state = "alive";
		dbgOut( p getEntityNumber() + " " + p.name + " " + kind + " " + team + " " + state );
	}
	if ( !level.players.size )
		dbgOut( "players: nobody is connected" );
}


verbInfo( args )
{
	weapon = self getCurrentWeapon();
	text = self.name + ": ";
	if ( isDefined( weapon ) && weapon != "none" )
	{
		text = text + maps\mp\gametypes\_r1dbg_weapons::describe( weapon );
		text = text + " clip " + self getWeaponAmmoClip( weapon ) + " stock " + self getWeaponAmmoStock( weapon );
	}
	else
	{
		text = text + "no weapon";
	}
	dbgOut( text );
	dbgOut( self.name + ": view model " + self getViewModel() + ", body " + self.model + ", " + self getAttachSize() + " attached (parts lists them)" );
	dbgOut( self.name + ": origin " + dbgVec( self.origin ) + " angles " + dbgVec( self getPlayerAngles() ) + " stance " + self getStance() );
}


verbPos( args )
{
	angles = self getPlayerAngles();
	dbgOut( self.name + ": tp " + int( self.origin[0] ) + " " + int( self.origin[1] ) + " " + int( self.origin[2] ) + " " + int( angles[1] ) );
}


verbTp( args )
{
	if ( args.size == 1 || args.size == 2 )
	{
		others = dbgResolve( args[0] );
		if ( !others.size || others[0] == self )
		{
			dbgOut( "tp: no other player matches '" + args[0] + "'" );
			return;
		}
		other = others[0];
		self setOrigin( other.origin + anglesToForward( other getPlayerAngles() ) * -64 );
		self setPlayerAngles( other getPlayerAngles() );
		dbgOut( self.name + " -> " + other.name );
		return;
	}
	if ( args.size < 3 )
	{
		dbgOut( level.r1dbg_verbs["tp"].usage );
		return;
	}
	self setOrigin( ( float( args[0] ), float( args[1] ), float( args[2] ) ) );
	if ( args.size > 3 )
		self setPlayerAngles( ( 0, float( args[3] ), 0 ) );
	dbgOut( self.name + " -> " + dbgVec( self.origin ) );
}


verbSave( args )
{
	key = dbgArg( args, 0, "default" );
	spot = spawnStruct();
	spot.origin = self.origin;
	spot.angles = self getPlayerAngles();
	level.r1dbg_saved[key] = spot;
	dbgOut( "saved '" + key + "' " + dbgVec( spot.origin ) );
}


verbLoad( args )
{
	key = dbgArg( args, 0, "default" );
	if ( !isDefined( level.r1dbg_saved[key] ) )
	{
		dbgOut( "load: nothing saved as '" + key + "'" );
		return;
	}
	spot = level.r1dbg_saved[key];
	self setOrigin( spot.origin );
	self setPlayerAngles( spot.angles );
	dbgOut( self.name + " -> '" + key + "'" );
}


verbBring( args, spec )
{
	host = dbgHost();
	if ( !isDefined( host ) )
		return;
	distance = 120;
	if ( args.size )
		distance = float( args[0] );
	targets = dbgResolve( spec );
	others = [];
	for ( i = 0; i < targets.size; i++ )
	{
		if ( targets[i] != host && isAlive( targets[i] ) )
			others[others.size] = targets[i];
	}
	if ( !others.size )
	{
		dbgOut( "bring: no other living player in '" + spec + "' (try @bots bring)" );
		return;
	}
	angles = host getPlayerAngles();
	yaw = angles[1];
	forward = anglesToForward( ( 0, yaw, 0 ) );
	right = anglesToRight( ( 0, yaw, 0 ) );
	for ( i = 0; i < others.size; i++ )
	{
		side = ( i - ( others.size - 1 ) / 2 ) * 48;
		others[i] setOrigin( host.origin + forward * distance + right * side );
		others[i] setPlayerAngles( ( 0, yaw + 180, 0 ) );
	}
	dbgOut( "bring: " + others.size + " player(s) in front of " + host.name );
}


verbFreeze( args )
{
	current = isDefined( self.r1dbg_frozen ) && self.r1dbg_frozen;
	self.r1dbg_frozen = dbgSwitch( args, 0, current );
	self freezeControls( self.r1dbg_frozen );
	dbgOut( self.name + ": freeze " + self.r1dbg_frozen );
}


verbGod( args )
{
	current = isDefined( self.r1dbg_god ) && self.r1dbg_god;
	self.r1dbg_god = dbgSwitch( args, 0, current );
	if ( self.r1dbg_god )
		self thread godLoop();
	dbgOut( self.name + ": god " + self.r1dbg_god );
}


godLoop()
{
	self notify( "r1dbg_god" );
	self endon( "r1dbg_god" );
	self endon( "disconnect" );
	self endon( "death" );
	while ( isDefined( self.r1dbg_god ) && self.r1dbg_god )
	{
		self.health = self.maxhealth;
		wait 0.05;
	}
}


verbHide( args )
{
	self hide();
	dbgOut( self.name + ": hidden" );
}


verbShow( args )
{
	self show();
	dbgOut( self.name + ": shown" );
}


verbThird( args )
{
	current = isDefined( self.r1dbg_third ) && self.r1dbg_third;
	self.r1dbg_third = dbgSwitch( args, 0, current );
	self setClientDvar( "camera_thirdPerson", self.r1dbg_third );
	dbgOut( self.name + ": third person " + self.r1dbg_third );
}


verbFov( args )
{
	scale = 1.0;
	if ( args.size )
		scale = float( args[0] );
	self setClientDvar( "582", scale );
	dbgOut( self.name + ": fov scale " + scale );
}


verbClientDvar( args )
{
	if ( args.size < 2 )
	{
		dbgOut( level.r1dbg_verbs["cdvar"].usage );
		return;
	}
	value = dbgJoin( args, 1 );
	self setClientDvar( args[0], value );
	dbgOut( self.name + ": " + args[0] + " = " + value );
}


verbDvar( args, spec )
{
	if ( !args.size )
	{
		dbgOut( level.r1dbg_verbs["dvar"].usage );
		return;
	}
	if ( args.size > 1 )
		setDvar( args[0], dbgJoin( args, 1 ) );
	dbgOut( args[0] + " = \"" + getDvar( args[0] ) + "\"" );
}


// The 1.1.1.13 bot script (_codol_bots.gsc) adds bots up to scr_codol_bots once a second; lowering it kicks none.
verbBots( args, spec )
{
	if ( args.size )
		setDvar( "scr_codol_bots", int( args[0] ) );
	dbgOut( "scr_codol_bots " + getDvar( "scr_codol_bots" ) + ", " + dbgBots().size + " bot(s) on" );
}


/*
	Lists: w (weapons, given to the targets), m (models, set on the selected dummy), a (animations, played on the
	selected dummy). The words come from the command line, or from a file in the server's home folder:
	<fs_homepath>\r1dbg\<name>.txt, names separated by spaces, commas or lines, # comments.
*/
verbWeaponList( args, spec )
{
	setList( "w", args );
}


verbModelList( args, spec )
{
	setList( "m", args );
}


verbAnimList( args, spec )
{
	setList( "a", args );
}


listName( kind )
{
	if ( kind == "w" )
		return "weapon list";
	if ( kind == "m" )
		return "model list";
	return "animation list";
}


setList( kind, args )
{
	if ( !isDefined( level.r1dbg_lists[kind] ) )
	{
		level.r1dbg_lists[kind] = [];
		level.r1dbg_listPos[kind] = -1;
	}
	if ( !args.size || args[0] == "show" )
	{
		showList( kind );
		return;
	}
	words = [];
	mode = "set";
	if ( args[0] == "clear" )
	{
		level.r1dbg_lists[kind] = [];
		level.r1dbg_listPos[kind] = -1;
		dbgOut( listName( kind ) + " cleared" );
		return;
	}
	if ( args[0] == "file" || args[0] == "addfile" )
	{
		if ( args.size < 2 )
		{
			dbgOut( args[0] + ": which file?" );
			return;
		}
		path = dbgListPath( args[1] );
		words = dbgWordsOfFile( path );
		if ( !isDefined( words ) )
		{
			dbgOut( "cannot open " + path + " (files are read from the server's fs_homepath, " + getDvar( "fs_homepath" ) + ")" );
			return;
		}
		if ( args[0] == "addfile" )
			mode = "add";
	}
	else if ( args[0] == "add" )
	{
		mode = "add";
		for ( i = 1; i < args.size; i++ )
			words[words.size] = args[i];
	}
	else
	{
		words = args;
	}

	if ( mode == "set" )
	{
		level.r1dbg_lists[kind] = [];
		level.r1dbg_listPos[kind] = -1;
	}
	list = level.r1dbg_lists[kind];
	for ( i = 0; i < words.size; i++ )
		list[list.size] = words[i];
	level.r1dbg_lists[kind] = list;
	level.r1dbg_listKind = kind;
	dbgOut( listName( kind ) + ": " + list.size + " item(s), in use; next starts at item " + ( level.r1dbg_listPos[kind] + 2 ) );
}


showList( kind )
{
	list = level.r1dbg_lists[kind];
	if ( !list.size )
	{
		dbgOut( listName( kind ) + " is empty" );
		return;
	}
	pos = level.r1dbg_listPos[kind];
	current = "none yet";
	if ( pos >= 0 )
		current = ( pos + 1 ) + " " + list[pos];
	dbgOut( listName( kind ) + ": " + list.size + " item(s), current " + current );
	// the first items, a line at a time, so a long list does not flood the screen
	shown = 0;
	text = "";
	for ( i = 0; i < list.size && i < 24; i++ )
	{
		text = text + " " + ( i + 1 ) + ":" + list[i];
		shown++;
		if ( shown == 6 )
		{
			dbgOut( text );
			text = "";
			shown = 0;
		}
	}
	if ( text != "" )
		dbgOut( text );
	if ( list.size > 24 )
		dbgOut( "... " + ( list.size - 24 ) + " more" );
}


verbUse( args, spec )
{
	kind = toLower( dbgArg( args, 0, "" ) );
	if ( kind != "w" && kind != "m" && kind != "a" )
	{
		dbgOut( level.r1dbg_verbs["use"].usage );
		return;
	}
	level.r1dbg_listKind = kind;
	if ( !isDefined( level.r1dbg_lists[kind] ) )
	{
		level.r1dbg_lists[kind] = [];
		level.r1dbg_listPos[kind] = -1;
	}
	dbgOut( "using the " + listName( kind ) + " (" + level.r1dbg_lists[kind].size + " items)" );
}


verbNext( args, spec )
{
	step = 1;
	if ( args.size )
		step = int( args[0] );
	stepList( step, spec );
}


verbPrev( args, spec )
{
	step = 1;
	if ( args.size )
		step = int( args[0] );
	stepList( 0 - step, spec );
}


verbGoto( args, spec )
{
	kind = level.r1dbg_listKind;
	if ( !args.size || !isDefined( level.r1dbg_lists[kind] ) )
	{
		dbgOut( level.r1dbg_verbs["goto"].usage );
		return;
	}
	list = level.r1dbg_lists[kind];
	index = -1;
	if ( dbgIsNumber( args[0] ) )
	{
		index = int( args[0] ) - 1;
	}
	else
	{
		for ( i = 0; i < list.size; i++ )
		{
			if ( list[i] == args[0] )
				index = i;
		}
	}
	if ( index < 0 || index >= list.size )
	{
		dbgOut( "goto: " + args[0] + " is not in the " + listName( kind ) + " (" + list.size + " items)" );
		return;
	}
	level.r1dbg_listPos[kind] = index;
	applyItem( kind, spec );
}


verbAgain( args, spec )
{
	kind = level.r1dbg_listKind;
	if ( !isDefined( level.r1dbg_lists[kind] ) || level.r1dbg_listPos[kind] < 0 )
	{
		dbgOut( "again: no current item" );
		return;
	}
	applyItem( kind, spec );
}


stepList( step, spec )
{
	kind = level.r1dbg_listKind;
	if ( !isDefined( level.r1dbg_lists[kind] ) || !level.r1dbg_lists[kind].size )
	{
		dbgOut( "the " + listName( kind ) + " is empty (" + kind + "list <names> or " + kind + "list file <name>)" );
		return false;
	}
	size = level.r1dbg_lists[kind].size;
	pos = level.r1dbg_listPos[kind] + step;
	if ( pos >= size )
	{
		dbgOut( listName( kind ) + ": end reached (" + size + " items); goto 1 starts again" );
		return false;
	}
	if ( pos < 0 )
		pos = 0;
	level.r1dbg_listPos[kind] = pos;
	applyItem( kind, spec );
	return true;
}


applyItem( kind, spec )
{
	list = level.r1dbg_lists[kind];
	pos = level.r1dbg_listPos[kind];
	item = list[pos];
	prefix = "[" + ( pos + 1 ) + "/" + list.size + "] ";
	setDvar( "r1dbg_item", item );
	setDvar( "r1dbg_itemIndex", pos + 1 );
	if ( kind == "w" )
	{
		targets = dbgResolve( spec );
		if ( !targets.size )
		{
			dbgOut( prefix + item + ": no player matches '" + spec + "'" );
			return;
		}
		for ( i = 0; i < targets.size; i++ )
			targets[i] thread maps\mp\gametypes\_r1dbg_weapons::giveListWeapon( item, prefix );
	}
	else if ( kind == "m" )
	{
		level thread maps\mp\gametypes\_r1dbg_models::listModel( item, prefix );
	}
	else
	{
		level thread maps\mp\gametypes\_r1dbg_models::listAnim( item, prefix );
	}
}


verbAuto( args, spec )
{
	seconds = 3.0;
	if ( args.size )
		seconds = float( args[0] );
	if ( seconds < 0.25 )
		seconds = 0.25;
	level notify( "r1dbg_auto" );
	level endon( "r1dbg_auto" );
	level.r1dbg_auto = 1;
	dbgOut( "auto: one " + listName( level.r1dbg_listKind ) + " item every " + seconds + " s (stop ends it)" );
	for ( ;; )
	{
		if ( !stepList( 1, spec ) )
			break;
		wait seconds;
	}
	level.r1dbg_auto = 0;
	dbgOut( "auto: done" );
}


verbStop( args, spec )
{
	level notify( "r1dbg_auto" );
	level.r1dbg_auto = 0;
	dbgOut( "auto: stopped" );
}


verbWhere( args, spec )
{
	kind = level.r1dbg_listKind;
	if ( !isDefined( level.r1dbg_lists[kind] ) )
	{
		dbgOut( "using the " + listName( kind ) + ", which is empty" );
		return;
	}
	showList( kind );
}
