/*
	codjumper: a port of the CoDJumper.com CoD4 jump mod (v3.12b, by the CoDJumper team, Drofder@CoDJumper.com) to
	CoDOL's server scripts. The mod's own header allows borrowing its code; this is a rewrite of its game-play half for
	the IW4-style script base here, with the same controls and dvars where they still make sense.

	Controls (same as the original)
		double-tap [{+melee}]                     save position 1
		[{+melee}] then [{+attack}] (tap / hold)  save position 2 / 3
		double-tap [{+activate}]                  load position 1
		[{+activate}] then [{+attack}] (tap/hold) load position 2 / 3
		hold [{+melee}] for 2 seconds             suicide
		[{+actionslot 4}]                         switch to the RPG (the original put the RPG on that slot)
	Saving needs you on the ground; loading is refused while you mantle.

	Server dvars (all optional; the same names as the original where one existed)
		cj_allowdamage        0 (default) damage capped at 99 and no fall damage, so rocket jumps do not kill
		                      1 all damage, 2 only damage you do to yourself
		cj_showdamage         1 (default) prints the damage you take from yourself and from falling
		cj_triggerkill        0 (default) trigger_hurt damage is shown and ignored, as in the original; 1 applies it
		cj_disablerpg         1 takes the RPG away (cj_<map>_disablerpg per map)
		cj_enablenades        1 gives one frag, refilled a second after each throw
		cj_nosave             1 turns saving off (cj_<map>_nosave per map)
		cj_weapons            sidearm candidates, space separated, first one the server has is used
		cj_perks              perks given on every spawn, space separated
		cj_welcome            "<wait>::<message>::<wait>::<message>" shown after the first spawn (cj_<map>_welcome)
		cj_msg_rotate_1..n    rotating server messages, cj_msg_delay seconds apart (default 45)
		cj_svr_msg            set to "[s::]text" to print to everybody (b/s = size), the dvar clears itself
		cj_player_msg         "name::text" or "size::name::text" to print to players whose name contains name
		punish                "kill::<clientnum>", "freeze::<clientnum>[::<seconds>]", "give::<clientnum>::<weapon>[::no]"
		cj_rocketjump         1 (default) sets bg_rocketJump 1 (the server's CoD4 rocket kickback)
		cj_knockback          g_knockback to set (default 1000, CoD4's value; -1 leaves it alone)
		cj_bounces            bg_bounces to set (default 1 = bounces on, 2 = double bounces; -1 leaves it alone)
		cj_bouncesAllAngles   bg_bouncesAllAngles to set (default 1 = bounce from all angles, 2 = all surfaces; -1 leaves it)
	Map entities from CoDJumper maps: no_save_zone, auto_save_zone (script_index = slot, target = where to save),
	auto_load_zone (script_index = slot), all by targetname.

	Not ported: the ranks and admin/VIP levels, the vote system, the admin and graphics menus, the language packs, the
	sponsor logos, flash and spectate punishments and the free-run weapon. The client menus need menu files this client
	does not read; see README.md.
*/

init()
{
	if ( isDefined( level.cjStarted ) )
		return;
	level.cjStarted = true;

	cjDefault( "cj_allowdamage", "0" );
	cjDefault( "cj_showdamage", "1" );
	cjDefault( "cj_triggerkill", "0" );
	cjDefault( "cj_disablerpg", "0" );
	cjDefault( "cj_enablenades", "0" );
	cjDefault( "cj_nosave", "0" );
	cjDefault( "cj_weapons", "deserteagle_mp m9_mp usp_mp" );
	cjDefault( "cj_perks", "" );
	cjDefault( "cj_msg_delay", "45" );
	cjDefault( "cj_rocketjump", "1" );
	cjDefault( "cj_knockback", "1000" );
	cjDefault( "cj_bounces", "1" );
	cjDefault( "cj_bouncesAllAngles", "1" );
	cjDefault( "cj_welcome", "1::CoDJumper (CoD4 jump mod port)::2::^1Save position^7 - double-tap ^2Melee^7::0.05::^1Load position^7 - double-tap ^2Use^7::0.05::^1Suicide^7 - hold ^2Melee^7 [2 seconds]" );

	// per-map overrides, as in the original: cj_<map>_<name>
	mapname = getDvar( "mapname" );
	level.cjNoSave = cjMapInt( mapname, "nosave" );
	level.cjNoRpg = cjMapInt( mapname, "disablerpg" );
	level.cjWelcome = getDvar( "cj_welcome" );
	if ( getDvar( "cj_" + mapname + "_welcome" ) != "" )
		level.cjWelcome = getDvar( "cj_" + mapname + "_welcome" );

	level.cjVersion = "codjumper 3.12b port";

	if ( getDvarInt( "cj_rocketjump" ) )
		setDvar( "bg_rocketJump", 1 );
	if ( getDvarInt( "cj_bounces" ) >= 0 )
		setDvar( "bg_bounces", getDvarInt( "cj_bounces" ) );
	if ( getDvarInt( "cj_bouncesAllAngles" ) >= 0 )
		setDvar( "bg_bouncesAllAngles", getDvarInt( "cj_bouncesAllAngles" ) );
	if ( getDvarInt( "cj_knockback" ) >= 0 )
		setDvar( "g_knockback", getDvarInt( "cj_knockback" ) );

	// wrap the game's damage callback: the cj_allowdamage rules, then the stock code
	if ( isDefined( level.callbackPlayerDamage ) )
	{
		level.cjOldDamage = level.callbackPlayerDamage;
		level.callbackPlayerDamage = ::onDamage;
	}

	level thread removeTurrets();
	level thread setupZones();
	level thread rotateMessages();
	level thread watchServerMessage();
	level thread watchPlayerMessage();
	level thread watchPunish();
	level thread onPlayerConnect();

	codolPrintLn( level.cjVersion + ": ready on " + mapname + " (" + getDvar( "g_gametype" ) + "), saving " + cjOnOff( !level.cjNoSave ) + ", rpg " + cjOnOff( !level.cjNoRpg ) );
}


cjDefault( name, value )
{
	if ( getDvar( name ) == "" )
		setDvar( name, value );
}


cjMapInt( mapname, name )
{
	if ( getDvar( "cj_" + mapname + "_" + name ) != "" )
		return getDvarInt( "cj_" + mapname + "_" + name );
	return getDvarInt( "cj_" + name );
}


cjOnOff( on )
{
	if ( on )
		return "on";
	return "off";
}


/*
	damage: CoDJumper's rules. self = the player who is hit.
*/
onDamage( eInflictor, eAttacker, iDamage, iDFlags, sMeansOfDeath, sWeapon, vPoint, vDir, sHitLoc, psOffsetTime )
{
	own = isDefined( eAttacker ) && eAttacker == self;

	if ( getDvarInt( "cj_showdamage" ) && ( own || sMeansOfDeath == "MOD_FALLING" ) )
	{
		if ( iDamage > 99 )
			self iPrintLn( "Damage taken: ^1" + iDamage );
		else
			self iPrintLn( "Damage taken: ^2" + iDamage );
	}

	if ( sMeansOfDeath == "MOD_TRIGGER_HURT" && !getDvarInt( "cj_triggerkill" ) )
	{
		if ( getDvarInt( "cj_showdamage" ) && !isDefined( self.cjTrigWait ) )
		{
			self iPrintLn( "Trigger damage: ^1" + iDamage );
			self.cjTrigWait = true;
			self thread clearTrigWait();
		}
		return;
	}

	// a suicide (hold melee, or the console) is meant to kill: the cap below would leave the player at 1 health
	if ( sMeansOfDeath == "MOD_SUICIDE" || isDefined( self.cjSuiciding ) )
	{
		self.cjSuiciding = undefined;
		self [[level.cjOldDamage]]( eInflictor, eAttacker, iDamage, iDFlags, sMeansOfDeath, sWeapon, vPoint, vDir, sHitLoc, psOffsetTime );
		return;
	}

	mode = getDvarInt( "cj_allowdamage" );
	if ( mode == 0 )
	{
		if ( iDamage > 99 )
			iDamage = 99;
		if ( sMeansOfDeath == "MOD_FALLING" )
			iDamage = 0;
	}
	else if ( mode == 2 && !own )
		iDamage = 0;

	if ( iDamage <= 0 )
		return;

	self [[level.cjOldDamage]]( eInflictor, eAttacker, iDamage, iDFlags, sMeansOfDeath, sWeapon, vPoint, vDir, sHitLoc, psOffsetTime );
}


clearTrigWait()
{
	self endon( "disconnect" );
	wait 10;
	self.cjTrigWait = undefined;
}


/*
	players
*/
onPlayerConnect()
{
	for ( ;; )
	{
		level waittill( "connected", player );
		player.cjOrg = [];
		player.cjAng = [];
		player thread watchRpgSlot();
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
		self thread meleeKey();
		self thread useKey();
		self thread suicideKey();
		self thread welcome();
	}
}


/*
	loadout: the first sidearm the server has, the RPG, optional frag and perks
*/
loadout()
{
	self endon( "disconnect" );
	self endon( "death" );
	self notify( "cj_loadout" );
	self endon( "cj_loadout" );

	wait 0.05;
	self takeAllWeapons();

	main = undefined;
	names = strTok( getDvar( "cj_weapons" ), " " );
	for ( i = 0; i < names.size && !isDefined( main ); i++ )
	{
		self giveWeapon( names[i] );
		if ( self hasWeapon( names[i] ) )
			main = names[i];
	}
	if ( isDefined( main ) )
		self giveMaxAmmo( main );
	else
		self iPrintLn( "codjumper: none of the weapons in cj_weapons exist on this server" );

	if ( !level.cjNoRpg )
	{
		self giveWeapon( "rpg_mp" );
		if ( self hasWeapon( "rpg_mp" ) )
			self thread rpgRefill();
	}

	if ( getDvarInt( "cj_enablenades" ) )
	{
		self giveWeapon( "frag_grenade_mp" );
		self setWeaponAmmoClip( "frag_grenade_mp", 1 );
		self thread grenadeRefill();
	}

	if ( isDefined( main ) )
	{
		for ( t = 0; t < 20 && self getCurrentWeapon() != main; t++ )
		{
			self switchToWeapon( main );
			wait 0.05;
		}
	}

	perks = strTok( getDvar( "cj_perks" ), " " );
	for ( i = 0; i < perks.size; i++ )
		self setPerk( perks[i] );
}


rpgRefill()
{
	self endon( "disconnect" );
	self endon( "death" );
	self endon( "cj_loadout" );

	for ( ;; )
	{
		while ( self getCurrentWeapon() != "rpg_mp" )
			wait 0.05;
		if ( self getAmmoCount( "rpg_mp" ) < 2 )
			self giveMaxAmmo( "rpg_mp" );
		wait 0.5;
	}
}


grenadeRefill()
{
	self endon( "disconnect" );
	self endon( "death" );
	self endon( "cj_loadout" );

	for ( ;; )
	{
		self setWeaponAmmoClip( "frag_grenade_mp", 1 );
		self waittill( "grenade_fire" );
		wait 1;
	}
}


watchRpgSlot()
{
	self endon( "disconnect" );
	self notifyOnPlayerCommand( "cj_rpg", "+actionslot 4" );
	for ( ;; )
	{
		self waittill( "cj_rpg" );
		if ( isAlive( self ) && self hasWeapon( "rpg_mp" ) )
			self switchToWeapon( "rpg_mp" );
	}
}


/*
	save and load: the original's double-tap detection, 0.5 s window, 0.05 s steps
*/
meleeKey()
{
	self endon( "disconnect" );
	self endon( "death" );

	for ( ;; )
	{
		if ( self meleeButtonPressed() )
		{
			next = false;
			held = 0;
			for ( i = 0; i < 0.5; i += 0.05 )
			{
				if ( next && self meleeButtonPressed() && self isOnGround() )
				{
					self thread savePos( 1 );
					wait 1;
					break;
				}
				else if ( next && self attackButtonPressed() && self isOnGround() )
				{
					while ( self attackButtonPressed() && held < 1 )
					{
						held += 0.1;
						wait 0.1;
					}
					if ( held >= 1 && self isOnGround() )
						self thread savePos( 3 );
					else if ( held < 1 && self isOnGround() )
						self thread savePos( 2 );
					wait 1;
					break;
				}
				else if ( !self meleeButtonPressed() && !self attackButtonPressed() )
					next = true;
				wait 0.05;
			}
		}
		wait 0.05;
	}
}


useKey()
{
	self endon( "disconnect" );
	self endon( "death" );

	for ( ;; )
	{
		if ( self useButtonPressed() )
		{
			next = false;
			held = 0;
			for ( i = 0; i <= 0.5; i += 0.05 )
			{
				if ( next && self useButtonPressed() && !self isMantling() )
				{
					self thread loadPos( 1 );
					wait 1;
					break;
				}
				else if ( next && self attackButtonPressed() && !self isMantling() )
				{
					while ( self attackButtonPressed() && held < 1 )
					{
						held += 0.1;
						wait 0.1;
					}
					if ( held < 1 && self isOnGround() && !self isMantling() )
						self thread loadPos( 2 );
					else if ( held >= 1 && self isOnGround() && !self isMantling() )
						self thread loadPos( 3 );
					wait 1;
					break;
				}
				else if ( !self useButtonPressed() )
					next = true;
				wait 0.05;
			}
		}
		wait 0.05;
	}
}


suicideKey()
{
	self endon( "disconnect" );
	self endon( "death" );

	for ( ;; )
	{
		while ( !self meleeButtonPressed() )
			wait 0.05;

		t = 0;
		while ( self meleeButtonPressed() && t < 2 )
		{
			wait 0.05;
			t += 0.05;
		}
		if ( t >= 2 )
		{
			self.cjSuiciding = true;
			self suicide();
		}
	}
}


savePos( slot )
{
	if ( slot < 0 || slot > 100 )
		return;

	if ( level.cjNoSave )
	{
		self iPrintLn( "Saving is disabled on " + getDvar( "mapname" ) );
		return;
	}

	if ( self inNoSaveZone() )
	{
		self iPrintLn( "You cannot save in this area" );
		return;
	}

	wait 0.05;
	self.cjOrg[slot] = self.origin;
	self.cjAng[slot] = self getPlayerAngles();
	// also in server dvars, so the spot survives a reconnect or a map reload (not a server restart)
	setDvar( self cjPosDvar( slot ) + "_o", self.cjOrg[slot] );
	setDvar( self cjPosDvar( slot ) + "_a", self.cjAng[slot] );
	self iPrintLn( "Position " + slot + " saved" );
}


cjPosDvar( slot )
{
	return "cj_save_" + getDvar( "mapname" ) + "_" + self getGuid() + "_" + slot;
}


loadPos( slot )
{
	if ( slot < 0 || slot > 100 )
		return;

	if ( !isDefined( self.cjOrg[slot] ) && getDvar( self cjPosDvar( slot ) + "_o" ) != "" )
	{
		self.cjOrg[slot] = getDvarVector( self cjPosDvar( slot ) + "_o" );
		self.cjAng[slot] = getDvarVector( self cjPosDvar( slot ) + "_a" );
	}

	if ( !isDefined( self.cjOrg[slot] ) )
	{
		self iPrintLn( "No position " + slot + " saved" );
		return;
	}

	self freezeControls( true );
	wait 0.05;

	if ( !self isOnGround() )
		wait 0.05;

	self setPlayerAngles( self.cjAng[slot] );
	self setOrigin( self.cjOrg[slot] );
	self setVelocity( ( 0, 0, 0 ) );

	if ( !self isOnGround() )
		wait 0.05;

	wait 0.05;
	self iPrintLn( "Position " + slot + " loaded" );
	self freezeControls( false );
}


/*
	map entities from CoDJumper maps
*/
setupZones()
{
	level.cjNoSaveZones = getEntArray( "no_save_zone", "targetname" );

	zones = getEntArray( "auto_save_zone", "targetname" );
	for ( i = 0; i < zones.size; i++ )
		zones[i] thread autoSaveZone();

	zones = getEntArray( "auto_load_zone", "targetname" );
	for ( i = 0; i < zones.size; i++ )
		zones[i] thread autoLoadZone();
}


inNoSaveZone()
{
	if ( !isDefined( level.cjNoSaveZones ) )
		return false;
	for ( i = 0; i < level.cjNoSaveZones.size; i++ )
	{
		if ( self isTouching( level.cjNoSaveZones[i] ) )
			return true;
	}
	return false;
}


autoSaveZone()
{
	slot = self.script_index;
	if ( !isDefined( slot ) )
		slot = 0;

	spot = undefined;
	if ( isDefined( self.target ) )
		spot = getEnt( self.target, "targetname" );

	for ( ;; )
	{
		self waittill( "trigger", player );
		if ( !isDefined( player.cjOrg ) || isDefined( player.cjOrg[slot] ) )
			continue;
		if ( isDefined( spot ) )
		{
			player.cjOrg[slot] = spot.origin;
			player.cjAng[slot] = spot.angles;
		}
		else
			player thread savePos( slot );
	}
}


autoLoadZone()
{
	slot = self.script_index;
	if ( !isDefined( slot ) )
		slot = 0;

	for ( ;; )
	{
		self waittill( "trigger", player );
		player thread loadPos( slot );
		wait 0.15;
	}
}


removeTurrets()
{
	removeEnts( "misc_turret" );
	removeEnts( "misc_mg42" );
}


removeEnts( classname )
{
	ents = getEntArray( classname, "classname" );
	for ( i = 0; i < ents.size; i++ )
		ents[i] delete();
}


/*
	messages
*/
welcome()
{
	self endon( "disconnect" );
	if ( isDefined( self.cjWelcomed ) )
		return;
	self.cjWelcomed = true;

	tokens = strTok( level.cjWelcome, "::" );
	if ( tokens.size == 1 )
		self iPrintLnBold( tokens[0] );
	else
	{
		for ( i = 0; i < tokens.size; i++ )
		{
			if ( i % 2 == 0 )
			{
				pause = float( tokens[i] );
				wait pause;
			}
			else
				self iPrintLnBold( tokens[i] );
		}
	}
}


rotateMessages()
{
	if ( getDvar( "cj_msg_rotate_1" ) == "" )
		return;

	list = [];
	for ( i = 1; getDvar( "cj_msg_rotate_" + i ) != ""; i++ )
		list[list.size] = getDvar( "cj_msg_rotate_" + i );

	delay = getDvarInt( "cj_msg_delay" );
	if ( delay < 1 )
		delay = 45;

	i = 0;
	for ( ;; )
	{
		if ( i >= list.size )
			i = 0;
		wait delay;
		iPrintLn( list[i] );
		i++;
	}
}


watchServerMessage()
{
	for ( ;; )
	{
		setDvar( "cj_svr_msg", "" );
		while ( getDvar( "cj_svr_msg" ) == "" )
			wait 0.5;

		tokens = strTok( getDvar( "cj_svr_msg" ), "::" );
		if ( tokens.size == 1 )
			iPrintLnBold( tokens[0] );
		else if ( tokens.size > 1 )
		{
			if ( isSmall( tokens[0] ) )
				iPrintLn( tokens[1] );
			else
				iPrintLnBold( tokens[1] );
		}
	}
}


watchPlayerMessage()
{
	for ( ;; )
	{
		setDvar( "cj_player_msg", "" );
		while ( getDvar( "cj_player_msg" ) == "" )
			wait 0.5;

		tokens = strTok( getDvar( "cj_player_msg" ), "::" );
		if ( tokens.size < 2 )
			continue;

		small = false;
		name = tokens[0];
		text = tokens[1];
		if ( tokens.size > 2 )
		{
			small = isSmall( tokens[0] );
			name = tokens[1];
			text = tokens[2];
		}

		for ( i = 0; i < level.players.size; i++ )
		{
			if ( !isSubStr( monotone( level.players[i].name ), name ) )
				continue;
			if ( small )
				level.players[i] iPrintLn( text );
			else
				level.players[i] iPrintLnBold( text );
		}
	}
}


isSmall( size )
{
	if ( size == "s" || size == "small" )
		return true;
	return false;
}


isDigit( ch )
{
	switch ( ch )
	{
		case "0":
		case "1":
		case "2":
		case "3":
		case "4":
		case "5":
		case "6":
		case "7":
		case "8":
		case "9":
			return true;
	}
	return false;
}


// a player name without colour codes (^0..^9 dropped, other ^x kept)
monotone( str )
{
	if ( !isDefined( str ) || str == "" )
		return "";

	out = "";
	colour = false;
	for ( i = 0; i < str.size; i++ )
	{
		ch = str[i];
		if ( colour )
		{
			colour = false;
			if ( !isDigit( ch ) )
				out += "^" + ch;
		}
		else if ( ch == "^" )
			colour = true;
		else
			out += ch;
	}
	return out;
}


/*
	punishments (set the punish dvar from rcon)
*/
watchPunish()
{
	for ( ;; )
	{
		setDvar( "punish", "" );
		while ( getDvar( "punish" ) == "" )
			wait 0.5;

		tokens = strTok( getDvar( "punish" ), "::" );
		if ( tokens.size < 2 )
			continue;

		target = playerByNumber( int( tokens[1] ) );
		if ( !isDefined( target ) )
			continue;

		switch ( tokens[0] )
		{
			case "kill":
				if ( isAlive( target ) )
					target suicide();
				break;
			case "freeze":
				time = 5;
				if ( tokens.size > 2 )
					time = float( tokens[2] );
				target thread freezeFor( time );
				break;
			case "give":
				if ( tokens.size < 3 )
					break;
				ammo = true;
				if ( tokens.size > 3 && ( tokens[3] == "no" || tokens[3] == "n" ) )
					ammo = false;
				target giveAndHold( tokens[2] + "_mp", ammo );
				break;
		}
	}
}


playerByNumber( num )
{
	for ( i = 0; i < level.players.size; i++ )
	{
		if ( level.players[i] getEntityNumber() == num )
			return level.players[i];
	}
	return undefined;
}


// time 0 toggles a permanent freeze, as in the original
freezeFor( time )
{
	self endon( "disconnect" );
	if ( time > 0 )
	{
		self freezeControls( true );
		wait time;
		self freezeControls( false );
		return;
	}

	self.cjFrozen = !isDefined( self.cjFrozen ) || !self.cjFrozen;
	self freezeControls( self.cjFrozen );
}


giveAndHold( weapon, ammo )
{
	self giveWeapon( weapon );
	if ( !self hasWeapon( weapon ) )
		return;
	self switchToWeapon( weapon );
	if ( ammo )
		self giveMaxAmmo( weapon );
	else
	{
		self setWeaponAmmoStock( weapon, 0 );
		self setWeaponAmmoClip( weapon, 0 );
	}
}
