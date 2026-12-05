#include common_scripts\utility;
#include maps\mp\gametypes\_r1dbg_util;
/*
	r1dbg models: player bodies, heads and attachments, view models, dummies (script models to look at from every
	side: a copy of a player, any model, a weapon's world model), animations on dummies and emotes.

	Precache. After the map has started the server sets only models it precached at the start. A model already in use
	(a player's body or attachment, a dummy, a map prop) can always be set; any other must be named before the map
	starts, in the dvar r1dbg_models or the file <fs_homepath>\r1dbg\precache_models.txt, then map_restart. "!model"
	skips the check (the server stops the command with a script error if the model is not precached). Animations
	are the same: r1dbg_anims or r1dbg\precache_anims.txt; with neither set the in-match emote clips QA's common_mp
	carries are precached (r1dbg_anims none: nothing).

	The client draws only what its zones hold: a model or clip the client lacks shows as nothing or the default.
*/

init()
{
	level.r1dbg_dummies = [];
	level.r1dbg_dummySel = -1;
	level.r1dbg_models = [];
	level.r1dbg_modelNames = [];
	level.r1dbg_anims = [];
	level.r1dbg_animNames = [];

	maps\mp\gametypes\_r1dbg::addVerb( "body", "player", ::verbBody, "models", "body <model>: the target's body model" );
	maps\mp\gametypes\_r1dbg::addVerb( "head", "player", ::verbHead, "models", "head <model>: replace the attached model(s) named *head* with this one" );
	maps\mp\gametypes\_r1dbg::addVerb( "attach", "player", ::verbAttach, "models", "attach <model> [tag]: attach a model to the target (no tag: the root)" );
	maps\mp\gametypes\_r1dbg::addVerb( "detach", "player", ::verbDetach, "models", "detach <model|all> [tag]: detach one attached model, or all" );
	maps\mp\gametypes\_r1dbg::addVerb( "parts", "player", ::verbParts, "models", "parts: body, every attached model with its tag, view model" );
	maps\mp\gametypes\_r1dbg::addVerb( "char", "player", ::verbChar, "models", "char: dress the target again from its profile character (undoes body/head/attach)" );
	maps\mp\gametypes\_r1dbg::addVerb( "copy", "player", ::verbCopy, "models", "copy <player>: take another player's body and attachments" );
	maps\mp\gametypes\_r1dbg::addVerb( "vm", "player", ::verbViewModel, "models", "vm [model]: show or set the view model (first person arms)" );
	maps\mp\gametypes\_r1dbg::addVerb( "models", "level", ::verbModels, "models", "models: the models r1dbg precached and the anims it registered" );

	maps\mp\gametypes\_r1dbg::addVerb( "spawn", "level", ::verbSpawn, "dummies", "spawn [model|me|@<player>]: a dummy where you look, facing you; no argument or me: a copy of you with your gun" );
	maps\mp\gametypes\_r1dbg::addVerb( "dlist", "level", ::verbDummyList, "dummies", "dlist: the dummies, the selected one marked" );
	maps\mp\gametypes\_r1dbg::addVerb( "dsel", "level", ::verbDummySelect, "dummies", "dsel <n>: select dummy n (d commands, mlist and alist act on it)" );
	maps\mp\gametypes\_r1dbg::addVerb( "dmodel", "level", ::verbDummyModel, "dummies", "dmodel <model>: the selected dummy's model (attachments stay)" );
	maps\mp\gametypes\_r1dbg::addVerb( "dattach", "level", ::verbDummyAttach, "dummies", "dattach <model> [tag]: attach a model to the dummy" );
	maps\mp\gametypes\_r1dbg::addVerb( "ddetach", "level", ::verbDummyDetach, "dummies", "ddetach <model|all> [tag]: detach from the dummy" );
	maps\mp\gametypes\_r1dbg::addVerb( "dweapon", "level", ::verbDummyWeapon, "dummies", "dweapon [weapon|none]: a weapon's world model in the dummy's right hand (default: your held weapon)" );
	maps\mp\gametypes\_r1dbg::addVerb( "dparts", "level", ::verbDummyParts, "dummies", "dparts: the dummy's model and attachments" );
	maps\mp\gametypes\_r1dbg::addVerb( "spin", "level", ::verbSpin, "dummies", "spin [degrees per second]: turn the dummy (default 45; 0 stops)" );
	maps\mp\gametypes\_r1dbg::addVerb( "dturn", "level", ::verbDummyTurn, "dummies", "dturn <yaw> [pitch] [roll]: set the dummy's angles" );
	maps\mp\gametypes\_r1dbg::addVerb( "dscale", "level", ::verbDummyScale, "dummies", "dscale <scale>: draw the dummy larger or smaller (0.01..100)" );
	maps\mp\gametypes\_r1dbg::addVerb( "dmove", "level", ::verbDummyMove, "dummies", "dmove [here]: move the dummy where you look (here: where you stand)" );
	maps\mp\gametypes\_r1dbg::addVerb( "dface", "level", ::verbDummyFace, "dummies", "dface: turn the dummy to face you" );
	maps\mp\gametypes\_r1dbg::addVerb( "dtag", "level", ::verbDummyTag, "dummies", "dtag <tag>: where a tag of the dummy is (a missing tag is a script error)" );
	maps\mp\gametypes\_r1dbg::addVerb( "dclear", "level", ::verbDummyClear, "dummies", "dclear [n|all]: delete the selected dummy, dummy n, or all" );

	maps\mp\gametypes\_r1dbg::addVerb( "danim", "level", ::verbDummyAnim, "anims", "danim <anim>: play an animation on the dummy (registered at map start, see models)" );
	maps\mp\gametypes\_r1dbg::addVerb( "dstop", "level", ::verbDummyStop, "anims", "dstop: stop the dummy's animation" );
	maps\mp\gametypes\_r1dbg::addVerb( "emote", "player", ::verbEmote, "anims", "emote <anim> [seconds]: play an animation as the target, seen in third person (a dummy stands in)" );

	level thread precacheModels();
	level thread precacheAnims();
	level thread noteMapModels();
}


/*
	Precache
*/
precacheModels()
{
	names = strTok( getDvar( "r1dbg_models" ), " ," );
	fromFile = dbgWordsOfFile( "r1dbg/precache_models.txt" );
	if ( isDefined( fromFile ) )
	{
		for ( i = 0; i < fromFile.size; i++ )
			names[names.size] = fromFile[i];
	}
	for ( i = 0; i < names.size; i++ )
	{
		if ( isDefined( level.r1dbg_models[names[i]] ) )
			continue;
		precacheModel( names[i] );
		level.r1dbg_models[names[i]] = true;
		level.r1dbg_modelNames[level.r1dbg_modelNames.size] = names[i];
	}
	if ( names.size )
		codolPrintLn( "r1dbg: " + level.r1dbg_modelNames.size + " model(s) precached" );
}


// The in-match emote clips of QA's common_mp (the end-of-match podium's emotes).
defaultAnims()
{
	anims = [];
	places = strTok( "1st 2nd 3rd", " " );
	kinds = strTok( "rifle knife riot", " " );
	parts = strTok( "emote_in emote_out idle", " " );
	for ( p = 0; p < places.size; p++ )
	{
		for ( k = 0; k < kinds.size; k++ )
		{
			for ( s = 0; s < parts.size; s++ )
				anims[anims.size] = "post_game_" + places[p] + "_" + kinds[k] + "_" + parts[s];
		}
	}
	return anims;
}


precacheAnims()
{
	setting = getDvar( "r1dbg_anims" );
	names = [];
	if ( setting != "none" )
		names = strTok( setting, " ," );
	fromFile = dbgWordsOfFile( "r1dbg/precache_anims.txt" );
	if ( isDefined( fromFile ) )
	{
		for ( i = 0; i < fromFile.size; i++ )
			names[names.size] = fromFile[i];
	}
	if ( setting == "" && !names.size )
		names = defaultAnims();
	for ( i = 0; i < names.size; i++ )
	{
		if ( isDefined( level.r1dbg_anims[names[i]] ) )
			continue;
		precacheMpAnim( names[i] );
		level.r1dbg_anims[names[i]] = true;
		level.r1dbg_animNames[level.r1dbg_animNames.size] = names[i];
	}
	if ( names.size )
		codolPrintLn( "r1dbg: " + level.r1dbg_animNames.size + " animation(s) registered" );
}


// The map's own props are precached by the map; note them so they pass the check.
noteMapModels()
{
	ents = getEntArray( "script_model", "classname" );
	for ( i = 0; i < ents.size; i++ )
	{
		if ( isDefined( ents[i].model ) && ents[i].model != "" )
			level.r1dbg_models[ents[i].model] = true;
	}
}


// The name to set, or undefined (after saying why) when the server cannot set it. "!name" skips the check.
usableModel( name, what )
{
	if ( getSubStr( name, 0, 1 ) == "!" )
		return getSubStr( name, 1, name.size );
	if ( isDefined( level.r1dbg_models[name] ) )
		return name;
	if ( modelInUse( name ) )
	{
		level.r1dbg_models[name] = true;
		return name;
	}
	dbgOut( what + ": model " + name + " was not precached; add it to r1dbg_models (or r1dbg\\precache_models.txt) and map_restart, or try !" + name );
	return undefined;
}


modelInUse( name )
{
	for ( i = 0; i < level.players.size; i++ )
	{
		if ( level.players[i] hasModel( name ) )
			return true;
	}
	for ( i = 0; i < level.r1dbg_dummies.size; i++ )
	{
		if ( isDefined( level.r1dbg_dummies[i] ) && level.r1dbg_dummies[i] hasModel( name ) )
			return true;
	}
	return false;
}


hasModel( name )
{
	if ( isDefined( self.model ) && self.model == name )
		return true;
	count = self getAttachSize();
	for ( i = 0; i < count; i++ )
	{
		if ( self getAttachModelName( i ) == name )
			return true;
	}
	return false;
}


/*
	Attachments, shared by players and dummies
*/
listParts( label )
{
	count = self getAttachSize();
	dbgOut( label + ": model " + self.model + ", " + count + " attached" );
	for ( i = 0; i < count; i++ )
		dbgOut( "  " + i + ": " + self getAttachModelName( i ) + " on '" + self getAttachTagName( i ) + "'" );
}


attachModel( args, label )
{
	if ( !args.size )
	{
		dbgOut( "attach: which model?" );
		return;
	}
	model = usableModel( args[0], label );
	if ( !isDefined( model ) )
		return;
	tag = dbgArg( args, 1, "" );
	self attach( model, tag, true );
	dbgOut( label + ": attached " + model + " on '" + tag + "'" );
}


detachModel( args, label )
{
	what = dbgArg( args, 0, "" );
	if ( what == "" )
	{
		dbgOut( "detach: which model? (or all)" );
		return;
	}
	if ( what == "all" )
	{
		self detachAll();
		self.r1dbg_weaponModel = undefined;
		dbgOut( label + ": everything detached" );
		return;
	}
	count = self getAttachSize();
	for ( i = 0; i < count; i++ )
	{
		if ( self getAttachModelName( i ) != what )
			continue;
		tag = self getAttachTagName( i );
		if ( args.size > 1 && args[1] != tag )
			continue;
		self detach( what, tag );
		dbgOut( label + ": detached " + what + " from '" + tag + "'" );
		return;
	}
	dbgOut( label + ": " + what + " is not attached" );
}


// Body and attachments of src on self.
copyLook( src )
{
	self detachAll();
	self setModel( src.model );
	count = src getAttachSize();
	for ( i = 0; i < count; i++ )
		self attach( src getAttachModelName( i ), src getAttachTagName( i ), true );
}


/*
	Players
*/
verbBody( args )
{
	if ( !args.size )
	{
		dbgOut( self.name + ": body " + self.model );
		return;
	}
	model = usableModel( args[0], "body" );
	if ( !isDefined( model ) )
		return;
	self setModel( model );
	dbgOut( self.name + ": body " + model );
}


verbHead( args )
{
	if ( !args.size )
	{
		dbgOut( level.r1dbg_verbs["head"].usage );
		return;
	}
	model = usableModel( args[0], "head" );
	if ( !isDefined( model ) )
		return;
	tag = "";
	removed = 0;
	for ( i = self getAttachSize() - 1; i >= 0; i-- )
	{
		name = self getAttachModelName( i );
		if ( !isSubStr( toLower( name ), "head" ) )
			continue;
		tag = self getAttachTagName( i );
		self detach( name, tag );
		removed++;
	}
	self attach( model, tag, true );
	dbgOut( self.name + ": head " + model + " on '" + tag + "' (" + removed + " removed)" );
}


verbAttach( args )
{
	self attachModel( args, self.name );
}


verbDetach( args )
{
	self detachModel( args, self.name );
}


verbParts( args )
{
	self listParts( self.name );
	dbgOut( "  view model " + self getViewModel() );
}


verbChar( args )
{
	weapon = self getCurrentWeapon();
	self detachAll();
	self maps\mp\gametypes\_teams::playerModelForWeapon( weapon, false );
	dbgOut( self.name + ": dressed from the profile again (" + self.model + ", " + self getAttachSize() + " attached)" );
}


verbCopy( args )
{
	others = dbgResolve( dbgArg( args, 0, "" ) );
	if ( !args.size || !others.size || others[0] == self )
	{
		dbgOut( "copy: name another player (players lists them)" );
		return;
	}
	self copyLook( others[0] );
	dbgOut( self.name + ": now looks like " + others[0].name );
}


verbViewModel( args )
{
	if ( !args.size )
	{
		dbgOut( self.name + ": view model " + self getViewModel() );
		return;
	}
	model = usableModel( args[0], "vm" );
	if ( !isDefined( model ) )
		return;
	self setViewModel( model );
	dbgOut( self.name + ": view model " + model );
}


verbModels( args, spec )
{
	dbgOut( level.r1dbg_modelNames.size + " model(s) precached by r1dbg, " + level.r1dbg_animNames.size + " animation(s) registered" );
	text = "";
	for ( i = 0; i < level.r1dbg_modelNames.size && i < 30; i++ )
		text = text + " " + level.r1dbg_modelNames[i];
	if ( text != "" )
		dbgOut( "models:" + text );
	text = "";
	for ( i = 0; i < level.r1dbg_animNames.size && i < 30; i++ )
		text = text + " " + level.r1dbg_animNames[i];
	if ( text != "" )
		dbgOut( "anims:" + text );
}


/*
	Dummies: script models spawned for looking at. The selected one is what d* commands, mlist and alist use.
*/
selectedDummy()
{
	if ( level.r1dbg_dummySel >= 0 && level.r1dbg_dummySel < level.r1dbg_dummies.size )
	{
		dummy = level.r1dbg_dummies[level.r1dbg_dummySel];
		if ( isDefined( dummy ) )
			return dummy;
	}
	return undefined;
}


needDummy( what )
{
	dummy = selectedDummy();
	if ( !isDefined( dummy ) )
		dbgOut( what + ": no dummy selected (spawn makes one)" );
	return dummy;
}


// A dummy where the host looks, facing the host. look: "me" or "@spec" copies a player, else a model name.
newDummy( look )
{
	host = dbgHost();
	if ( !isDefined( host ) )
	{
		dbgOut( "spawn: nobody is connected" );
		return undefined;
	}
	source = undefined;
	model = undefined;
	if ( look == "me" )
	{
		source = host;
	}
	else if ( getSubStr( look, 0, 1 ) == "@" )
	{
		players = dbgResolve( getSubStr( look, 1, look.size ) );
		if ( !players.size )
		{
			dbgOut( "spawn: no player matches '" + look + "'" );
			return undefined;
		}
		source = players[0];
	}
	else
	{
		model = usableModel( look, "spawn" );
		if ( !isDefined( model ) )
			return undefined;
	}

	point = host dbgLookPoint( 512 );
	toHost = host.origin - point;
	dummy = spawn( "script_model", point );
	dummy.angles = ( 0, vectorToYaw( toHost ), 0 );
	if ( isDefined( source ) )
	{
		dummy copyLook( source );
		weapon = source getCurrentWeapon();
		if ( isDefined( weapon ) && weapon != "none" )
			dummy setDummyWeapon( weapon );
		dummy.r1dbg_label = "copy of " + source.name;
	}
	else
	{
		dummy setModel( model );
		dummy.r1dbg_label = model;
	}
	level.r1dbg_dummies[level.r1dbg_dummies.size] = dummy;
	level.r1dbg_dummySel = level.r1dbg_dummies.size - 1;
	dbgOut( "dummy " + level.r1dbg_dummySel + ": " + dummy.r1dbg_label + " at " + dbgVec( point ) );
	return dummy;
}


verbSpawn( args, spec )
{
	newDummy( dbgArg( args, 0, "me" ) );
}


verbDummyList( args, spec )
{
	count = 0;
	for ( i = 0; i < level.r1dbg_dummies.size; i++ )
	{
		dummy = level.r1dbg_dummies[i];
		if ( !isDefined( dummy ) )
			continue;
		mark = "  ";
		if ( i == level.r1dbg_dummySel )
			mark = "> ";
		dbgOut( mark + i + ": " + dummy.model + " (" + dummy.r1dbg_label + ") at " + dbgVec( dummy.origin ) + ", " + dummy getAttachSize() + " attached" );
		count++;
	}
	if ( !count )
		dbgOut( "no dummies (spawn makes one)" );
}


verbDummySelect( args, spec )
{
	index = int( dbgArg( args, 0, "-1" ) );
	if ( index < 0 || index >= level.r1dbg_dummies.size || !isDefined( level.r1dbg_dummies[index] ) )
	{
		dbgOut( "dsel: no dummy " + index + " (dlist)" );
		return;
	}
	level.r1dbg_dummySel = index;
	dbgOut( "dummy " + index + " selected" );
}


verbDummyModel( args, spec )
{
	dummy = needDummy( "dmodel" );
	if ( !isDefined( dummy ) || !args.size )
		return;
	model = usableModel( args[0], "dmodel" );
	if ( !isDefined( model ) )
		return;
	dummy setModel( model );
	dbgOut( "dummy " + level.r1dbg_dummySel + ": model " + model );
}


verbDummyAttach( args, spec )
{
	dummy = needDummy( "dattach" );
	if ( isDefined( dummy ) )
		dummy attachModel( args, "dummy " + level.r1dbg_dummySel );
}


verbDummyDetach( args, spec )
{
	dummy = needDummy( "ddetach" );
	if ( isDefined( dummy ) )
		dummy detachModel( args, "dummy " + level.r1dbg_dummySel );
}


verbDummyParts( args, spec )
{
	dummy = needDummy( "dparts" );
	if ( isDefined( dummy ) )
		dummy listParts( "dummy " + level.r1dbg_dummySel );
}


// A weapon's world model in the dummy's right hand, replacing the one put there before.
setDummyWeapon( weapon )
{
	if ( isDefined( self.r1dbg_weaponModel ) )
	{
		self detach( self.r1dbg_weaponModel, "tag_weapon_right" );
		self.r1dbg_weaponModel = undefined;
	}
	if ( weapon == "none" )
		return "";
	model = getWeaponModel( weapon );
	if ( !isDefined( model ) || model == "" )
		return "";
	self attach( model, "tag_weapon_right", true );
	self.r1dbg_weaponModel = model;
	return model;
}


verbDummyWeapon( args, spec )
{
	dummy = needDummy( "dweapon" );
	if ( !isDefined( dummy ) )
		return;
	weapon = dbgArg( args, 0, "" );
	if ( weapon == "" )
	{
		host = dbgHost();
		weapon = host getCurrentWeapon();
	}
	model = dummy setDummyWeapon( weapon );
	if ( model == "" )
		dbgOut( "dummy " + level.r1dbg_dummySel + ": no weapon model (" + weapon + ")" );
	else
		dbgOut( "dummy " + level.r1dbg_dummySel + ": " + weapon + " world model " + model );
}


verbSpin( args, spec )
{
	dummy = needDummy( "spin" );
	if ( !isDefined( dummy ) )
		return;
	speed = 45.0;
	if ( args.size )
		speed = float( args[0] );
	dummy notify( "r1dbg_spin" );
	if ( speed == 0 )
	{
		dbgOut( "dummy " + level.r1dbg_dummySel + ": spin stopped" );
		return;
	}
	dummy thread spinLoop( speed );
	dbgOut( "dummy " + level.r1dbg_dummySel + ": spinning " + speed + " degrees a second" );
}


spinLoop( speed )
{
	self endon( "r1dbg_spin" );
	self endon( "death" );
	for ( ;; )
	{
		self rotateYaw( speed, 1 );
		wait 1;
	}
}


verbDummyTurn( args, spec )
{
	dummy = needDummy( "dturn" );
	if ( !isDefined( dummy ) || !args.size )
		return;
	dummy notify( "r1dbg_spin" );
	dummy.angles = ( float( dbgArg( args, 1, "0" ) ), float( args[0] ), float( dbgArg( args, 2, "0" ) ) );
	dbgOut( "dummy " + level.r1dbg_dummySel + ": angles " + dbgVec( dummy.angles ) );
}


verbDummyScale( args, spec )
{
	dummy = needDummy( "dscale" );
	if ( !isDefined( dummy ) || !args.size )
		return;
	dummy setModelScale( float( args[0] ) );
	dbgOut( "dummy " + level.r1dbg_dummySel + ": scale " + args[0] );
}


verbDummyMove( args, spec )
{
	dummy = needDummy( "dmove" );
	host = dbgHost();
	if ( !isDefined( dummy ) || !isDefined( host ) )
		return;
	if ( dbgArg( args, 0, "" ) == "here" )
		dummy.origin = host.origin;
	else
		dummy.origin = host dbgLookPoint( 512 );
	dbgOut( "dummy " + level.r1dbg_dummySel + ": at " + dbgVec( dummy.origin ) );
}


verbDummyFace( args, spec )
{
	dummy = needDummy( "dface" );
	host = dbgHost();
	if ( !isDefined( dummy ) || !isDefined( host ) )
		return;
	dummy notify( "r1dbg_spin" );
	dummy.angles = ( 0, vectorToYaw( host.origin - dummy.origin ), 0 );
	dbgOut( "dummy " + level.r1dbg_dummySel + ": facing " + host.name );
}


verbDummyTag( args, spec )
{
	dummy = needDummy( "dtag" );
	if ( !isDefined( dummy ) || !args.size )
		return;
	origin = dummy getTagOrigin( args[0] );
	angles = dummy getTagAngles( args[0] );
	dbgOut( "dummy " + level.r1dbg_dummySel + ": " + args[0] + " at " + dbgVec( origin ) + " angles " + dbgVec( angles ) + ", offset " + dbgVec( origin - dummy.origin ) );
}


verbDummyClear( args, spec )
{
	what = dbgArg( args, 0, "" );
	if ( what == "all" )
	{
		count = 0;
		for ( i = 0; i < level.r1dbg_dummies.size; i++ )
		{
			if ( isDefined( level.r1dbg_dummies[i] ) )
			{
				level.r1dbg_dummies[i] delete();
				count++;
			}
		}
		level.r1dbg_dummies = [];
		level.r1dbg_dummySel = -1;
		dbgOut( count + " dumm(ies) deleted" );
		return;
	}
	index = level.r1dbg_dummySel;
	if ( what != "" )
		index = int( what );
	if ( index < 0 || index >= level.r1dbg_dummies.size || !isDefined( level.r1dbg_dummies[index] ) )
	{
		dbgOut( "dclear: no dummy " + index );
		return;
	}
	level.r1dbg_dummies[index] delete();
	level.r1dbg_dummies[index] = undefined;
	if ( index == level.r1dbg_dummySel )
		level.r1dbg_dummySel = -1;
	dbgOut( "dummy " + index + " deleted" );
}


/*
	Animations. The server plays a registered animation on a script model (scriptModelPlayAnim); when it cannot (no
	declared animtree carries the clip) it says so once in its own console and the dummy stays in its pose.
*/
playOn( dummy, clip, label )
{
	if ( !isDefined( level.r1dbg_anims[clip] ) )
	{
		dbgOut( label + ": " + clip + " was not registered at map start (r1dbg_anims or r1dbg\\precache_anims.txt, then map_restart)" );
		return false;
	}
	dummy scriptModelPlayAnim( clip );
	return true;
}


verbDummyAnim( args, spec )
{
	dummy = needDummy( "danim" );
	if ( !isDefined( dummy ) || !args.size )
		return;
	if ( playOn( dummy, args[0], "danim" ) )
		dbgOut( "dummy " + level.r1dbg_dummySel + ": playing " + args[0] );
}


verbDummyStop( args, spec )
{
	dummy = needDummy( "dstop" );
	if ( !isDefined( dummy ) )
		return;
	dummy scriptModelClearAnim();
	dbgOut( "dummy " + level.r1dbg_dummySel + ": animation stopped" );
}


// The player cannot play an arbitrary clip itself: it is hidden, frozen and put in third person while a copy of it
// plays the clip where it stands, then everything is put back.
verbEmote( args )
{
	if ( !args.size )
	{
		dbgOut( level.r1dbg_verbs["emote"].usage );
		return;
	}
	clip = args[0];
	seconds = float( dbgArg( args, 1, "5" ) );
	if ( !isDefined( level.r1dbg_anims[clip] ) )
	{
		dbgOut( "emote: " + clip + " was not registered at map start (r1dbg_anims or r1dbg\\precache_anims.txt, then map_restart)" );
		return;
	}
	if ( !isAlive( self ) )
	{
		dbgOut( "emote: " + self.name + " is dead" );
		return;
	}
	// a running emote ends first: its cleanup puts the player back before this one starts
	self notify( "r1dbg_emote_end" );
	self notify( "r1dbg_emote" );
	self endon( "r1dbg_emote" );
	self endon( "disconnect" );

	angles = self getPlayerAngles();
	stand = spawn( "script_model", self.origin );
	stand.angles = ( 0, angles[1], 0 );
	stand copyLook( self );
	weapon = self getCurrentWeapon();
	if ( isDefined( weapon ) && weapon != "none" )
		stand setDummyWeapon( weapon );
	self thread emoteCleanup( stand );

	self hide();
	self freezeControls( true );
	self setClientDvar( "camera_thirdPerson", 1 );
	stand scriptModelPlayAnim( clip );
	dbgOut( self.name + ": emote " + clip + " for " + seconds + " s" );
	for ( t = 0; t < seconds && isAlive( self ); t += 0.05 )
		wait 0.05;
	self notify( "r1dbg_emote_end" );
}


emoteCleanup( stand )
{
	self waittill_any( "r1dbg_emote_end", "disconnect" );
	if ( isDefined( stand ) )
		stand delete();
	if ( !isDefined( self ) )
		return;
	self show();
	if ( !isDefined( self.r1dbg_frozen ) || !self.r1dbg_frozen )
		self freezeControls( false );
	third = 0;
	if ( isDefined( self.r1dbg_third ) && self.r1dbg_third )
		third = 1;
	self setClientDvar( "camera_thirdPerson", third );
}


/*
	List steps (from _r1dbg.gsc)
*/
listModel( model, prefix )
{
	dummy = selectedDummy();
	name = usableModel( model, prefix + "mlist" );
	if ( !isDefined( name ) )
		return;
	if ( !isDefined( dummy ) )
	{
		dummy = newDummy( name );
		if ( !isDefined( dummy ) )
			return;
	}
	dummy detachAll();
	dummy.r1dbg_weaponModel = undefined;
	dummy setModel( name );
	dbgOut( prefix + "dummy " + level.r1dbg_dummySel + ": " + name );
}


listAnim( clip, prefix )
{
	dummy = selectedDummy();
	if ( !isDefined( dummy ) )
	{
		dummy = newDummy( "me" );
		if ( !isDefined( dummy ) )
			return;
	}
	if ( playOn( dummy, clip, prefix + "alist" ) )
		dbgOut( prefix + "dummy " + level.r1dbg_dummySel + ": playing " + clip );
}
