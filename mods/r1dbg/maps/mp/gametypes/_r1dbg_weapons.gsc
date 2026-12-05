#include maps\mp\gametypes\_r1dbg_util;
/*
	r1dbg weapons: give and take weapons by name, the profile's classes, ammo, dropped world models, and the weapon
	list (wlist + next/prev/goto/auto in _r1dbg.gsc) for sweeping ports and skins one by one.

	Names are the server's weapon names (ak47_mp). A gun only the 3.19 bridge defines on the client is not a server
	weapon: the server plays it as its QA stand-in, and only a class carries the skin (cx_loadout in the lobby, then
	"class <n>" here). A composed name (the "*a 20 1 ..." a class gives) is shown with its base and attachments.
*/

init()
{
	maps\mp\gametypes\_r1dbg::addVerb( "give", "player", ::verbGive, "weapons", "give <weapon> [nosw]: give, fill and raise a weapon (nosw: do not raise it); it comes back on respawn" );
	maps\mp\gametypes\_r1dbg::addVerb( "killstreak", "player", ::verbKillstreak, "weapons", "killstreak <name>: give a killstreak reward (on action slot 1, key 8 by default), e.g. missile_drone, uav, ac130" );
	maps\mp\gametypes\_r1dbg::addVerb( "take", "player", ::verbTake, "weapons", "take [weapon|all]: take the held weapon, one by name, or all" );
	maps\mp\gametypes\_r1dbg::addVerb( "weapons", "player", ::verbWeapons, "weapons", "weapons: every weapon the target holds" );
	maps\mp\gametypes\_r1dbg::addVerb( "switch", "player", ::verbSwitch, "weapons", "switch <weapon>: raise a weapon the target holds" );
	maps\mp\gametypes\_r1dbg::addVerb( "ammo", "player", ::verbAmmo, "weapons", "ammo [clip [stock]]: fill every weapon, or set the held one's ammo" );
	maps\mp\gametypes\_r1dbg::addVerb( "infammo", "player", ::verbInfAmmo, "weapons", "infammo [0|1]: keep the held weapon's clip and stock full" );
	maps\mp\gametypes\_r1dbg::addVerb( "drop", "player", ::verbDrop, "weapons", "drop: drop the held weapon (its world model on the ground)" );
	maps\mp\gametypes\_r1dbg::addVerb( "class", "player", ::verbClass, "weapons", "class <1-8>: give the two weapons of the target's own profile class (composed, skins, akimbo as in a match)" );
	maps\mp\gametypes\_r1dbg::addVerb( "weapinfo", "player", ::verbWeapInfo, "weapons", "weapinfo [weapon]: class, type, ammo, timings, world model of the held weapon or one by name" );

	precacheFromSettings();
}


// Weapons named in r1dbg_weapons (dvar) or <fs_homepath>\r1dbg\precache_weapons.txt are precached at map start.
// A thread of its own: a bad name stops only the precache.
precacheFromSettings()
{
	level thread precacheWeapons();
}


precacheWeapons()
{
	names = strTok( getDvar( "r1dbg_weapons" ), " ," );
	fromFile = dbgWordsOfFile( "r1dbg/precache_weapons.txt" );
	if ( isDefined( fromFile ) )
	{
		for ( i = 0; i < fromFile.size; i++ )
			names[names.size] = fromFile[i];
	}
	for ( i = 0; i < names.size; i++ )
		precacheItem( names[i] );
	if ( names.size )
		codolPrintLn( "r1dbg: " + names.size + " weapon(s) precached" );
}


// "ak47_mp", or for a composed name "ak47_mp + reflex_ak47 grip_ak47 (*a 20 1 ...)".
describe( weapon )
{
	base = codol_getWeaponBaseName( weapon );
	if ( base == weapon )
		return weapon;
	parts = codol_getWeaponAttachmentNames( weapon );
	text = base + " +";
	for ( i = 0; i < parts.size; i++ )
		text = text + " " + parts[i];
	return text + " (" + weapon + ")";
}


giveTo( weapon, prefix, raise )
{
	if ( !isAlive( self ) )
	{
		dbgOut( prefix + self.name + " is dead; " + weapon + " comes with the next spawn" );
		self.r1dbg_respawnWeapon = weapon;
		return false;
	}
	self giveWeapon( weapon );
	if ( !self hasWeapon( weapon ) )
	{
		dbgOut( prefix + weapon + ": the server did not give it (not a server weapon name?)" );
		return false;
	}
	self giveMaxAmmo( weapon );
	if ( raise )
		self switchToWeapon( weapon );
	self.r1dbg_respawnWeapon = weapon;
	dbgOut( prefix + self.name + " <- " + describe( weapon ) );
	return true;
}


verbGive( args )
{
	if ( !args.size )
	{
		dbgOut( level.r1dbg_verbs["give"].usage );
		return;
	}
	raise = !( args.size > 1 && args[1] == "nosw" );
	self giveTo( args[0], "", raise );
}


// A list step takes the previous list weapon, so a sweep does not pile up guns.
giveListWeapon( weapon, prefix )
{
	if ( isDefined( self.r1dbg_listWeapon ) && self.r1dbg_listWeapon != weapon && isAlive( self ) && self hasWeapon( self.r1dbg_listWeapon ) )
		self takeWeapon( self.r1dbg_listWeapon );
	self.r1dbg_listWeapon = weapon;
	self giveTo( weapon, prefix, true );
}


verbKillstreak( args )
{
	if ( !args.size )
	{
		dbgOut( level.r1dbg_verbs["killstreak"].usage );
		return;
	}
	if ( !isDefined( level.killstreakFuncs[ args[0] ] ) )
	{
		dbgOut( "killstreak " + args[0] + " has no handler on this server" );
		return;
	}
	self maps\mp\killstreaks\_killstreaks::giveKillstreak( args[0], false, false );
	dbgOut( self.name + ": " + args[0] + " given" );
}


verbTake( args )
{
	what = dbgArg( args, 0, "" );
	self.r1dbg_respawnWeapon = undefined;
	if ( what == "all" )
	{
		self takeAllWeapons();
		dbgOut( self.name + ": all weapons taken" );
		return;
	}
	if ( what == "" )
		what = self getCurrentWeapon();
	if ( !isDefined( what ) || what == "none" || !self hasWeapon( what ) )
	{
		dbgOut( self.name + " has no " + what );
		return;
	}
	self takeWeapon( what );
	dbgOut( self.name + ": took " + describe( what ) );
}


verbWeapons( args )
{
	list = self getWeaponsListAll();
	current = self getCurrentWeapon();
	dbgOut( self.name + ": " + list.size + " weapon(s)" );
	for ( i = 0; i < list.size; i++ )
	{
		mark = "  ";
		if ( list[i] == current )
			mark = "> ";
		dbgOut( mark + describe( list[i] ) + " clip " + self getWeaponAmmoClip( list[i] ) + " stock " + self getWeaponAmmoStock( list[i] ) );
	}
}


verbSwitch( args )
{
	if ( !args.size || !self hasWeapon( args[0] ) )
	{
		dbgOut( self.name + ": switch needs a weapon the player holds (weapons lists them)" );
		return;
	}
	self switchToWeapon( args[0] );
	dbgOut( self.name + ": switching to " + args[0] );
}


verbAmmo( args )
{
	if ( args.size )
	{
		weapon = self getCurrentWeapon();
		if ( !isDefined( weapon ) || weapon == "none" )
			return;
		self setWeaponAmmoClip( weapon, int( args[0] ) );
		if ( args.size > 1 )
			self setWeaponAmmoStock( weapon, int( args[1] ) );
		dbgOut( self.name + ": clip " + self getWeaponAmmoClip( weapon ) + " stock " + self getWeaponAmmoStock( weapon ) );
		return;
	}
	list = self getWeaponsListAll();
	for ( i = 0; i < list.size; i++ )
		self giveMaxAmmo( list[i] );
	dbgOut( self.name + ": ammo filled (" + list.size + " weapons)" );
}


verbInfAmmo( args )
{
	current = isDefined( self.r1dbg_infAmmo ) && self.r1dbg_infAmmo;
	self.r1dbg_infAmmo = dbgSwitch( args, 0, current );
	if ( self.r1dbg_infAmmo )
		self thread infAmmoLoop();
	dbgOut( self.name + ": infinite ammo " + self.r1dbg_infAmmo );
}


infAmmoLoop()
{
	self notify( "r1dbg_infammo" );
	self endon( "r1dbg_infammo" );
	self endon( "disconnect" );
	self endon( "death" );
	while ( isDefined( self.r1dbg_infAmmo ) && self.r1dbg_infAmmo )
	{
		weapon = self getCurrentWeapon();
		if ( isDefined( weapon ) && weapon != "none" )
		{
			self setWeaponAmmoClip( weapon, weaponClipSize( weapon ) );
			self giveMaxAmmo( weapon );
		}
		wait 0.1;
	}
}


verbDrop( args )
{
	weapon = self getCurrentWeapon();
	if ( !isDefined( weapon ) || weapon == "none" )
	{
		dbgOut( self.name + ": nothing to drop" );
		return;
	}
	item = self dropItem( weapon );
	if ( isDefined( item ) )
		dbgOut( self.name + ": dropped " + describe( weapon ) + " at " + dbgVec( item.origin ) );
	else
		dbgOut( self.name + ": dropped " + describe( weapon ) );
}


verbClass( args )
{
	number = int( dbgArg( args, 0, "1" ) );
	if ( number < 1 || number > 8 )
	{
		dbgOut( level.r1dbg_verbs["class"].usage );
		return;
	}
	if ( dbgIsBot( self ) )
	{
		dbgOut( self.name + " is a bot: bots have no profile class" );
		return;
	}
	first = undefined;
	for ( slot = 0; slot < 2; slot++ )
	{
		weapon = self codol_getLoadoutWeapon( number - 1, slot );
		if ( !isDefined( weapon ) || weapon == "" || weapon == "none" )
			continue;
		if ( self giveTo( weapon, "class " + number + " " + ( slot + 1 ) + ": ", false ) && !isDefined( first ) )
			first = weapon;
	}
	if ( isDefined( first ) )
		self switchToWeapon( first );
	else
		dbgOut( self.name + ": class " + number + " gave nothing" );
}


verbWeapInfo( args )
{
	weapon = dbgArg( args, 0, "" );
	if ( weapon == "" )
		weapon = self getCurrentWeapon();
	if ( !isDefined( weapon ) || weapon == "none" )
	{
		dbgOut( "weapinfo: no weapon" );
		return;
	}
	dbgOut( describe( weapon ) );
	dbgOut( "  class " + weaponClass( weapon ) + ", type " + weaponType( weapon ) + ", inventory " + weaponInventoryType( weapon ) + ", alt " + weaponAltWeaponName( weapon ) );
	dbgOut( "  clip " + weaponClipSize( weapon ) + ", start " + weaponStartAmmo( weapon ) + ", max " + weaponMaxAmmo( weapon ) + ", fire time " + weaponFireTime( weapon ) + ", reload " + weaponReloadTime( weapon ) + ", auto " + weaponIsAuto( weapon ) );
	dbgOut( "  world model " + getWeaponModel( weapon ) );
}


// Called on every spawn (from _r1dbg.gsc).
onSpawned()
{
	if ( isDefined( self.r1dbg_infAmmo ) && self.r1dbg_infAmmo )
		self thread infAmmoLoop();
	if ( isDefined( self.r1dbg_respawnWeapon ) )
		self thread giveAfterSpawn( self.r1dbg_respawnWeapon );
}


// After the class's own weapons are given.
giveAfterSpawn( weapon )
{
	self endon( "disconnect" );
	self endon( "death" );
	wait 0.25;
	self giveTo( weapon, "respawn: ", true );
}
