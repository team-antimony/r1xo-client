#include maps\mp\gametypes\_hud_util;
#include maps\mp\gametypes\_r1dbg_util;
/*
	prodiigy: a snipers-only mod for CoDOL in the spirit of the MW2-era sniper lobbies. It replaces no game type and
	works in any mode.

	- Every spawn: the stock loadout is replaced by two snipers (the one you picked and the next on the list), full
	  ammo, optional perks. Nothing else is handed out.
	- Kills are classified from the shot: distance (metres), headshot, no scope, quick scope. Long shots are announced.
	- Stats per player (kills, deaths, headshots, kill streak, best streak, longest shot) survive round restarts.
	- A small stats block on the left of the screen.

	Controls (the client sends only its fixed action table, so everything sits on actionslots):
		[{+actionslot 1}]   next sniper (applies at once)
		[{+actionslot 2}]   stats block on / off
		[{+actionslot 3}]   lasers on / off (laserForceOn)
		[{+actionslot 4}]   print my stats

	Server dvars (all optional):
		prodiigy_snipers    weapon names, space separated; the first one is the default
		prodiigy_perks      perk names given on every spawn, space separated (empty = none)
		prodiigy_infammo    1 (default) refills the reserve after every shot
		prodiigy_longshot   metres from which a kill is a "LONGSHOT" (default 60)
		prodiigy_announce   metres from which everybody is told about it (default 100, 0 = never)
		prodiigy_log        1 prints every scored kill to the server console (default 0)

	Hud strings: every distinct string a hud element shows takes one of the 512 configstrings until the next map, so
	the stats block uses four fixed labels and shows numbers with setValue.
*/

init()
{
	setDefault( "prodiigy_snipers", "cheytac_mp msr_mp as50_mp wa2000_mp m21ebr_mp rsrt3_mp" );
	setDefault( "prodiigy_perks", "" );
	setDefault( "prodiigy_infammo", "1" );
	setDefault( "prodiigy_longshot", "60" );
	setDefault( "prodiigy_announce", "100" );

	level.prodiigyList = strTok( getDvar( "prodiigy_snipers" ), " " );

	// Wrap the game's kill callback: count the kill, then run the stock code unchanged.
	if ( isDefined( level.callbackPlayerKilled ) )
	{
		level.prodiigyOldKilled = level.callbackPlayerKilled;
		level.callbackPlayerKilled = ::onKilled;
	}

	level.prodiigyVersion = "codol_prodiigy_v1";

	level thread onPlayerConnect();
	codolPrintLn( level.prodiigyVersion + ": ready on " + getDvar( "mapname" ) + " (" + getDvar( "g_gametype" ) + "), " + level.prodiigyList.size + " snipers" );
}


setDefault( name, value )
{
	if ( getDvar( name ) == "" )
		setDvar( name, value );
}


/*
	stats: self.pers["prodiigy"] keeps them over round restarts
*/
sGet( key )
{
	if ( !isDefined( self.pers["prodiigy"] ) || !isDefined( self.pers["prodiigy"][key] ) )
		return 0;
	return self.pers["prodiigy"][key];
}


sSet( key, value )
{
	if ( !isDefined( self.pers["prodiigy"] ) )
		self.pers["prodiigy"] = [];
	self.pers["prodiigy"][key] = value;
}


sAdd( key, amount )
{
	self sSet( key, self sGet( key ) + amount );
}


/*
	players
*/
onPlayerConnect()
{
	for ( ;; )
	{
		level waittill( "connected", player );
		if ( !isDefined( player.pers["prodiigy"] ) )
			player.pers["prodiigy"] = [];
		player thread hudInit();
		player thread watchSlot( 1 );
		player thread watchSlot( 2 );
		player thread watchSlot( 3 );
		player thread watchSlot( 4 );
		player thread onPlayerSpawned();
	}
}


onPlayerSpawned()
{
	self endon( "disconnect" );
	for ( ;; )
	{
		self waittill( "spawned_player" );
		self thread loadout();
		self thread watchShots();
		self thread adsTracker();
	}
}


/*
	loadout: two snipers starting at the chosen one, then optional perks
*/
loadout()
{
	self endon( "disconnect" );
	self endon( "death" );
	self notify( "prodiigy_loadout" );
	self endon( "prodiigy_loadout" );

	wait 0.05;
	list = level.prodiigyList;
	if ( !list.size )
		return;

	first = int( self sGet( "gun" ) ) % list.size;

	self takeAllWeapons();
	given = [];
	for ( i = 0; i < list.size && given.size < 2; i++ )
	{
		weapon = list[( first + i ) % list.size];
		self giveWeapon( weapon );
		if ( !self hasWeapon( weapon ) )
			continue;
		self giveMaxAmmo( weapon );
		given[given.size] = weapon;
	}

	if ( !given.size )
	{
		self iPrintLn( "prodiigy: none of the weapons in prodiigy_snipers exist on this server" );
		return;
	}

	for ( t = 0; t < 20 && self getCurrentWeapon() != given[0]; t++ )
	{
		self switchToWeapon( given[0] );
		wait 0.05;
	}

	perks = strTok( getDvar( "prodiigy_perks" ), " " );
	for ( i = 0; i < perks.size; i++ )
		self setPerk( perks[i] );
}


/*
	shots: remember how the last shot was taken (scoped or not, how soon after aiming), refill the reserve
*/
watchShots()
{
	self endon( "disconnect" );
	self endon( "death" );
	for ( ;; )
	{
		self waittill( "weapon_fired" );
		self.prodiigyShotAds = self playerADS();
		self.prodiigyShotQuick = ( getTime() - self.prodiigyAdsStart ) < 450;
		if ( getDvarInt( "prodiigy_infammo" ) )
		{
			weapon = self getCurrentWeapon();
			if ( isDefined( weapon ) && weapon != "none" )
				self giveMaxAmmo( weapon );
		}
	}
}


adsTracker()
{
	self endon( "disconnect" );
	self endon( "death" );
	self.prodiigyAdsStart = 0;
	was = false;
	for ( ;; )
	{
		ads = self playerADS();
		if ( ads > 0.05 && !was )
		{
			self.prodiigyAdsStart = getTime();
			was = true;
		}
		else if ( ads <= 0.05 )
		{
			was = false;
		}
		wait 0.05;
	}
}


/*
	kills
*/
isKillMod( mod )
{
	return mod == "MOD_RIFLE_BULLET" || mod == "MOD_PISTOL_BULLET" || mod == "MOD_HEAD_SHOT";
}


// self is the victim, as in the stock callback
onKilled( eInflictor, eAttacker, iDamage, sMeansOfDeath, sWeapon, vDir, sHitLoc, timeOffset, deathAnimDuration )
{
	if ( isDefined( eAttacker ) && isPlayer( eAttacker ) && eAttacker != self && isKillMod( sMeansOfDeath ) )
	{
		sameTeam = level.teamBased && isDefined( eAttacker.pers["team"] ) && isDefined( self.pers["team"] ) && eAttacker.pers["team"] == self.pers["team"];
		if ( !sameTeam )
			eAttacker scoreKill( self, sMeansOfDeath, sHitLoc );
	}

	self sAdd( "deaths", 1 );
	self sSet( "streak", 0 );
	self refreshHud();

	self [[ level.prodiigyOldKilled ]]( eInflictor, eAttacker, iDamage, sMeansOfDeath, sWeapon, vDir, sHitLoc, timeOffset, deathAnimDuration );
}


// self is the attacker
scoreKill( victim, mod, hitLoc )
{
	meters = int( distance( self.origin, victim.origin ) * 0.0254 );
	head = hitLoc == "head" || mod == "MOD_HEAD_SHOT";

	self sAdd( "kills", 1 );
	self sAdd( "streak", 1 );
	if ( head )
		self sAdd( "hs", 1 );
	if ( self sGet( "streak" ) > self sGet( "beststreak" ) )
		self sSet( "beststreak", self sGet( "streak" ) );
	if ( meters > self sGet( "best" ) )
		self sSet( "best", meters );

	ads = 1;
	quick = false;
	if ( isDefined( self.prodiigyShotAds ) )
	{
		ads = self.prodiigyShotAds;
		quick = self.prodiigyShotQuick;
	}

	tags = "";
	if ( meters >= getDvarInt( "prodiigy_longshot" ) )
		tags = tags + "^3LONGSHOT ";
	if ( ads < 0.1 )
		tags = tags + "^5NO SCOPE ";
	else if ( ads >= 0.95 && quick )
		tags = tags + "^6QUICK SCOPE ";
	if ( head )
		tags = tags + "^1HEADSHOT ";

	if ( tags != "" )
		self iPrintLnBold( tags + "^7" + meters + "m" );
	else
		self iPrintLn( "^7" + meters + "m" );

	if ( getDvarInt( "prodiigy_log" ) )
		codolPrintLn( "prodiigy: " + self.name + " killed " + victim.name + " from " + meters + "m (" + mod + ", " + hitLoc + ", ads " + ads + ") streak " + self sGet( "streak" ) );

	announce = getDvarInt( "prodiigy_announce" );
	if ( announce > 0 && meters >= announce )
		iPrintLn( self.name + " ^7killed " + victim.name + " ^7from ^3" + meters + "m" );

	streak = self sGet( "streak" );
	if ( streak >= 5 && streak % 5 == 0 )
		iPrintLn( self.name + " ^7is on a ^2" + streak + " ^7kill streak" );

	self refreshHud();
}


/*
	controls
*/
watchSlot( slot )
{
	self endon( "disconnect" );
	event = "prodiigy_slot" + slot;
	self notifyOnPlayerCommand( event, "+actionslot " + slot );
	for ( ;; )
	{
		self waittill( event );
		if ( dbgIsBot( self ) )
			continue;
		self onSlot( slot );
	}
}


onSlot( slot )
{
	if ( slot == 1 )
	{
		list = level.prodiigyList;
		if ( !list.size )
			return;
		next = ( int( self sGet( "gun" ) ) + 1 ) % list.size;
		self sSet( "gun", next );
		self iPrintLn( "prodiigy: " + list[next] );
		if ( isAlive( self ) )
			self thread loadout();
	}
	else if ( slot == 2 )
	{
		self sSet( "hudoff", !self sGet( "hudoff" ) );
		self refreshHud();
	}
	else if ( slot == 3 )
	{
		on = !self sGet( "laser" );
		self sSet( "laser", on );
		self setClientDvar( "laserForceOn", on );
		if ( on )
			self iPrintLn( "^7LASERS: ^2ON" );
		else
			self iPrintLn( "^7LASERS: ^1OFF" );
	}
	else if ( slot == 4 )
	{
		self iPrintLnBold( "^7K " + self sGet( "kills" ) + "  D " + self sGet( "deaths" ) + "  HS " + self sGet( "hs" ) + "  Best " + self sGet( "best" ) + "m" );
	}
}


/*
	hud: four labels (fixed strings) and four numbers
*/
hudInit()
{
	self endon( "disconnect" );
	wait 1;
	if ( dbgIsBot( self ) )
		return;

	names = strTok( "Kills Streak Longest Headshots", " " );
	self.prodiigyLabels = [];
	self.prodiigyValues = [];
	for ( i = 0; i < names.size; i++ )
	{
		label = self createFontString( "default", 1.1 );
		label setPoint( "TOPLEFT", "TOPLEFT", 8, 150 + i * 14 );
		label setText( names[i] );
		label.archived = false;
		label.hidewheninmenu = true;
		self.prodiigyLabels[i] = label;

		value = self createFontString( "default", 1.1 );
		value setPoint( "TOPLEFT", "TOPLEFT", 78, 150 + i * 14 );
		value.color = ( 1, 1, 0.6 );
		value.archived = false;
		value.hidewheninmenu = true;
		self.prodiigyValues[i] = value;
	}
	self refreshHud();
}


refreshHud()
{
	if ( !isDefined( self.prodiigyValues ) )
		return;

	alpha = 0.85;
	if ( self sGet( "hudoff" ) )
		alpha = 0;

	self.prodiigyValues[0] setValue( self sGet( "kills" ) );
	self.prodiigyValues[1] setValue( self sGet( "streak" ) );
	self.prodiigyValues[2] setValue( self sGet( "best" ) );
	self.prodiigyValues[3] setValue( self sGet( "hs" ) );
	for ( i = 0; i < self.prodiigyValues.size; i++ )
	{
		self.prodiigyLabels[i].alpha = alpha;
		self.prodiigyValues[i].alpha = alpha;
	}
}
