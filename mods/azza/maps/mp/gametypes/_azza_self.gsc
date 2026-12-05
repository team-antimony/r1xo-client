#include maps\mp\gametypes\_r1dbg_util;
#include maps\mp\gametypes\_azza_util;
/*
	azza self: what a player does to themselves. God, ammo, camera, save/load position and teleports, UFO, bolt
	movement, the weapon tricks the binds run (canswap, instaswap, nac, clip tricks) and explosive bullets (EB).

	EB works like the IW4 menus did: when you fire, the shot's line is checked against every enemy, and the nearest one
	within the EB range of that line takes the shot through the game's own damage callback, so it counts as your kill
	with your weapon (killcam, feed, score). Range 0 is off; 100000 is anywhere you aim.
*/

init()
{
	// binds: actions the actionslots run when the menu is closed (key bind_<name>, value: slot 1-4, 0 = off)
	level.azzaBindNames = strTok( "canswap instaswap nac emptyclip onebullet removebullet refill bolt", " " );
	level.azzaBindFns = [];
	level.azzaBindFns["canswap"] = ::canswap;
	level.azzaBindFns["instaswap"] = ::instaswap;
	level.azzaBindFns["nac"] = ::nac;
	level.azzaBindFns["emptyclip"] = ::emptyClip;
	level.azzaBindFns["onebullet"] = ::oneBullet;
	level.azzaBindFns["removebullet"] = ::removeBullet;
	level.azzaBindFns["refill"] = ::refill;
	level.azzaBindFns["bolt"] = ::boltGo;

	level.azzaSnipers = strTok( "cheytac_mp msr_mp as50_mp wa2000_mp m21ebr_mp rsrt3_mp", " " );

	addVerb( "canswap", ::verbCanswap, "canswap: take and give back the held weapon (keeps its ammo)" );
	addVerb( "instaswap", ::verbInstaswap, "instaswap: the other primary, in hand at once" );
	addVerb( "nac", ::verbNac, "nac: take the held weapon, switch, give it back" );
	addVerb( "emptyclip", ::verbEmptyClip, "emptyclip: empty the held weapon's clip" );
	addVerb( "onebullet", ::verbOneBullet, "onebullet: one round in the clip" );
	addVerb( "savepos", ::verbSavePos, "savepos: azza save position (as the menu and crouch + [{+actionslot 3}])" );
	addVerb( "loadpos", ::verbLoadPos, "loadpos: azza load position" );
	addVerb( "eb", ::verbEb, "eb <range>: explosive bullets range (0 off, 100000 anywhere)" );
	addVerb( "boltgo", ::verbBolt, "boltgo: run your bolt movement points" );
}


// an r1dbg command on the "azza" group (cx_rcon set r1dbg [@player] <name> [args])
addVerb( name, fn, usage )
{
	maps\mp\gametypes\_r1dbg::addVerb( name, "player", fn, "azza", usage );
}


onSpawned()
{
	self endon( "disconnect" );
	self endon( "death" );
	wait 0.05;
	if ( self pGet( "god" ) )
		self thread godLoop();
	if ( self pGet( "infammo" ) )
		self thread infAmmoLoop();
	if ( self pGet( "third" ) )
		self setThird( true );
	if ( self pGet( "spawnsave" ) )
		self loadPos( undefined );
	self thread ebLoop();
}


/*
	binds
*/
onSlot( slot )
{
	self endon( "disconnect" );
	if ( !isAlive( self ) )
		return;
	if ( self pGet( "slbinds" ) && self getStance() == "crouch" )
	{
		if ( slot == 3 )
			self savePos( undefined );
		else if ( slot == 2 )
			self loadPos( undefined );
		if ( slot == 3 || slot == 2 )
			return;
	}
	for ( i = 0; i < level.azzaBindNames.size; i++ )
	{
		name = level.azzaBindNames[i];
		if ( self pVal( "bind_" + name, 0 ) == slot )
			self thread [[ level.azzaBindFns[name] ]]();
	}
}


/*
	self
*/
setGod( on )
{
	self notify( "azza_god" );
	if ( on && isAlive( self ) )
		self thread godLoop();
}


godLoop()
{
	self endon( "azza_god" );
	self endon( "disconnect" );
	self endon( "death" );
	while ( self pGet( "god" ) )
	{
		self.health = self.maxhealth;
		wait 0.05;
	}
}


setInfAmmo( on )
{
	self notify( "azza_infammo" );
	if ( on && isAlive( self ) )
		self thread infAmmoLoop();
}


infAmmoLoop()
{
	self endon( "azza_infammo" );
	self endon( "disconnect" );
	self endon( "death" );
	while ( self pGet( "infammo" ) )
	{
		self refill();
		wait 0.5;
	}
}


refill()
{
	if ( !isAlive( self ) )
		return;
	list = self getWeaponsList();
	for ( i = 0; i < list.size; i++ )
		self giveMaxAmmo( list[i] );
	weapon = self heldWeapon();
	if ( isDefined( weapon ) )
		self setWeaponAmmoClip( weapon, weaponClipSize( codol_getWeaponBaseName( weapon ) ) );
}


// menu actions get one argument
refillAct( arg )
{
	self refill();
}


boltRun( arg )
{
	self thread boltGo();
}


setThird( on )
{
	self setClientDvar( "camera_thirdPerson", on );
	self setClientDvar( "cg_thirdPerson", on );
}


setFov( scale )
{
	self setClientDvar( "582", scale );
}


killSelf( arg )
{
	if ( isAlive( self ) )
		self suicide();
}


printPos( arg )
{
	angles = self getPlayerAngles();
	self say( "origin " + dbgVec( self.origin ) + " yaw " + int( angles[1] ) );
	codolPrintLn( "azza: " + self.name + " at " + dbgVec( self.origin ) + " yaw " + int( angles[1] ) );
}


/*
	position
*/
savePos( arg )
{
	if ( !isAlive( self ) )
		return;
	self pSet( "savepos", self.origin );
	self pSet( "saveang", self getPlayerAngles() );
	self say( "position saved" );
}


loadPos( arg )
{
	if ( !isAlive( self ) )
		return;
	spot = self pVal( "savepos", undefined );
	if ( !isDefined( spot ) )
	{
		self say( "no position saved yet" );
		return;
	}
	self setOrigin( spot );
	self setPlayerAngles( self pVal( "saveang", ( 0, 0, 0 ) ) );
}


toCrosshair( arg )
{
	if ( !isAlive( self ) )
		return;
	self setOrigin( self crosshairSpot() );
}


// where the player aims, pulled back a little so a wall does not swallow whoever is put there
crosshairSpot()
{
	eye = self getEye();
	forward = anglesToForward( self getPlayerAngles() );
	trace = bulletTrace( eye, eye + forward * 100000, false, self );
	return trace["position"] - forward * 24;
}


goUp( height )
{
	if ( isAlive( self ) )
		self setOrigin( self.origin + ( 0, 0, height ) );
}


/*
	UFO: the player rides a script origin; hold [{+frag}] to fly where you look, [{+smoke}] to fly back
*/
setUfo( on )
{
	self notify( "azza_ufo" );
	if ( isDefined( self.azzaUfo ) )
	{
		self unlink();
		self.azzaUfo delete();
		self.azzaUfo = undefined;
	}
	if ( on && isAlive( self ) )
		self thread ufoLoop();
}


ufoLoop()
{
	self endon( "azza_ufo" );
	self endon( "disconnect" );
	self endon( "death" );
	self.azzaUfo = spawn( "script_origin", self.origin );
	self playerLinkTo( self.azzaUfo );
	self say( "UFO: hold [{+frag}] to fly, [{+smoke}] to fly back" );
	for ( ;; )
	{
		forward = anglesToForward( self getPlayerAngles() );
		if ( self fragButtonPressed() )
			self.azzaUfo.origin = self.azzaUfo.origin + forward * 30;
		else if ( self secondaryOffhandButtonPressed() )
			self.azzaUfo.origin = self.azzaUfo.origin - forward * 30;
		wait 0.05;
	}
}


/*
	bolt movement: points you save, run in order by a bind or the menu
*/
boltAdd( arg )
{
	if ( !isAlive( self ) )
		return;
	points = self pVal( "boltpts", [] );
	points[points.size] = self.origin;
	self pSet( "boltpts", points );
	self say( "bolt point " + points.size + " saved" );
}


boltClear( arg )
{
	self pSet( "boltpts", [] );
	self say( "bolt points cleared" );
}


boltGo()
{
	self endon( "disconnect" );
	self endon( "death" );
	points = self pVal( "boltpts", [] );
	if ( !points.size || !isAlive( self ) || isDefined( self.azzaBolt ) )
		return;
	step = self pVal( "bolttime", 2 ) / points.size;
	if ( step < 0.05 )
		step = 0.05;
	mover = spawn( "script_origin", self.origin );
	self.azzaBolt = mover;
	self thread boltCleanup( mover );
	self playerLinkTo( mover );
	for ( i = 0; i < points.size; i++ )
	{
		mover moveTo( points[i], step );
		wait step;
	}
	self notify( "azza_bolt_done" );
}


boltCleanup( mover )
{
	self waittill_any3( "azza_bolt_done", "death", "disconnect" );
	if ( isDefined( self ) )
	{
		self unlink();
		self.azzaBolt = undefined;
	}
	mover delete();
}


waittill_any3( a, b, c )
{
	self endon( a );
	self endon( b );
	self waittill( c );
}


/*
	weapon tricks
*/
heldWeapon()
{
	weapon = self getCurrentWeapon();
	if ( !isDefined( weapon ) || weapon == "none" )
		return undefined;
	return weapon;
}


otherPrimary( weapon )
{
	list = self getWeaponsListPrimaries();
	for ( i = 0; i < list.size; i++ )
	{
		if ( list[i] != weapon )
			return list[i];
	}
	return undefined;
}


// take a weapon and give it back with the ammo it had
regive( weapon )
{
	clip = self getWeaponAmmoClip( weapon );
	stock = self getWeaponAmmoStock( weapon );
	self takeWeapon( weapon );
	self giveWeapon( weapon );
	self setWeaponAmmoClip( weapon, clip );
	self setWeaponAmmoStock( weapon, stock );
}


canswap()
{
	weapon = self heldWeapon();
	if ( isDefined( weapon ) && isAlive( self ) )
		self regive( weapon );
}


instaswap()
{
	weapon = self heldWeapon();
	if ( !isDefined( weapon ) || !isAlive( self ) )
		return;
	other = self otherPrimary( weapon );
	if ( isDefined( other ) )
		self setSpawnWeapon( other );
}


nac()
{
	self endon( "disconnect" );
	self endon( "death" );
	weapon = self heldWeapon();
	if ( !isDefined( weapon ) )
		return;
	other = self otherPrimary( weapon );
	if ( !isDefined( other ) )
		return;
	clip = self getWeaponAmmoClip( weapon );
	stock = self getWeaponAmmoStock( weapon );
	self takeWeapon( weapon );
	self switchToWeapon( other );
	wait 0.05;
	self giveWeapon( weapon );
	self setWeaponAmmoClip( weapon, clip );
	self setWeaponAmmoStock( weapon, stock );
}


emptyClip()
{
	weapon = self heldWeapon();
	if ( isDefined( weapon ) )
		self setWeaponAmmoClip( weapon, 0 );
}


oneBullet()
{
	weapon = self heldWeapon();
	if ( isDefined( weapon ) )
		self setWeaponAmmoClip( weapon, 1 );
}


removeBullet()
{
	weapon = self heldWeapon();
	if ( !isDefined( weapon ) )
		return;
	clip = self getWeaponAmmoClip( weapon );
	if ( clip > 0 )
		self setWeaponAmmoClip( weapon, clip - 1 );
}


giveGun( weapon )
{
	if ( !isAlive( self ) )
		return;
	if ( self getWeaponsListPrimaries().size >= 2 )
	{
		held = self heldWeapon();
		if ( isDefined( held ) )
			self takeWeapon( held );
	}
	self giveWeapon( weapon );
	if ( !self hasWeapon( weapon ) )
	{
		self say( weapon + ": the server has no such weapon" );
		return;
	}
	self giveMaxAmmo( weapon );
	self switchToWeapon( weapon );
}


randomSniper( arg )
{
	self giveGun( level.azzaSnipers[randomInt( level.azzaSnipers.size )] );
}


takeHeld( arg )
{
	weapon = self heldWeapon();
	if ( isDefined( weapon ) )
		self takeWeapon( weapon );
}


dropHeld( arg )
{
	weapon = self heldWeapon();
	if ( isDefined( weapon ) )
		self dropItem( weapon );
}


/*
	explosive bullets
*/
isSniper( weapon )
{
	base = codol_getWeaponBaseName( weapon );
	if ( weaponClass( base ) == "sniper" )
		return true;
	for ( i = 0; i < level.azzaSnipers.size; i++ )
	{
		if ( base == level.azzaSnipers[i] )
			return true;
	}
	return false;
}


ebLoop()
{
	self endon( "disconnect" );
	self endon( "death" );
	if ( dbgIsBot( self ) )
		return;
	for ( ;; )
	{
		self waittill( "weapon_fired", weapon );
		range = self pVal( "ebrange", 0 );
		if ( range <= 0 )
			continue;
		if ( !isDefined( weapon ) )
			weapon = self getCurrentWeapon();
		if ( !self pGet( "eball" ) && !isSniper( weapon ) )
			continue;
		if ( self pGet( "ebair" ) && self isOnGround() )
			continue;
		self thread ebShot( weapon, range );
	}
}


ebShot( weapon, range )
{
	eye = self getEye();
	forward = anglesToForward( self getPlayerAngles() );
	best = undefined;
	bestDistance = range;
	for ( i = 0; i < level.players.size; i++ )
	{
		p = level.players[i];
		if ( p == self || !isAlive( p ) )
			continue;
		if ( level.teamBased && isDefined( p.pers["team"] ) && isDefined( self.pers["team"] ) && p.pers["team"] == self.pers["team"] )
			continue;
		centre = p.origin + ( 0, 0, 40 );
		along = vectorDot( centre - eye, forward );
		if ( along < 0 )
			continue;
		d = distance( centre, eye + forward * along );
		if ( d < bestDistance )
		{
			best = p;
			bestDistance = d;
		}
	}
	if ( !isDefined( best ) )
		return;

	delay = self pVal( "ebdelay", 0 );
	if ( delay > 0 )
		wait delay;
	if ( !isDefined( best ) || !isAlive( best ) || !isDefined( self ) )
		return;

	damage = 100000;
	if ( self pGet( "ebhit" ) )
		damage = 1;
	centre = best.origin + ( 0, 0, 40 );
	best thread [[ level.callbackPlayerDamage ]]( self, self, damage, 0, "MOD_RIFLE_BULLET", weapon, centre, forward, "torso_upper", 0 );
}


/*
	r1dbg commands
*/
verbCanswap( args )
{
	self canswap();
}


verbInstaswap( args )
{
	self instaswap();
}


verbNac( args )
{
	self thread nac();
}


verbEmptyClip( args )
{
	self emptyClip();
}


verbOneBullet( args )
{
	self oneBullet();
}


verbSavePos( args )
{
	self savePos( undefined );
}


verbLoadPos( args )
{
	self loadPos( undefined );
}


verbEb( args )
{
	range = 0;
	if ( args.size )
		range = float( args[0] );
	self pSet( "ebrange", range );
	dbgOut( self.name + ": eb range " + range );
}


verbBolt( args )
{
	self thread boltGo();
}
