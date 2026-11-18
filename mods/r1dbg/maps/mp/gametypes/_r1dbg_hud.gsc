#include maps\mp\gametypes\_hud_util;
#include maps\mp\gametypes\_r1dbg_util;
/*
	r1dbg hud: a readout on the left of the screen with numbers that change (ammo, list position, position, view
	angles). Names are not shown here: every distinct string a hud elem shows takes a configstring until the next
	map, and a sweep through hundreds of weapons would run them out. Names go to the message window (info).
*/

init()
{
	maps\mp\gametypes\_r1dbg::addVerb( "hud", "player", ::verbHud, "hud", "hud [0|1]: the readout (ammo, list item, origin, angles, dummies) on the target's screen" );

	level.r1dbg_hudLabels = strTok( "clip stock item of x y z yaw pitch dummies", " " );
}


verbHud( args )
{
	if ( dbgIsBot( self ) )
		return;
	current = isDefined( self.r1dbg_hud ) && self.r1dbg_hud;
	self.r1dbg_hud = dbgSwitch( args, 0, current );
	self notify( "r1dbg_hud" );
	destroyHud();
	if ( self.r1dbg_hud )
		self thread hudLoop();
	dbgOut( self.name + ": hud " + self.r1dbg_hud );
}


// Called on every spawn (from _r1dbg.gsc): hud elems survive a death, the loop does not need to restart, but a
// restart of the map clears them, and this puts them back.
onSpawned()
{
	if ( isDefined( self.r1dbg_hud ) && self.r1dbg_hud && !isDefined( self.r1dbg_hudValues ) )
		self thread hudLoop();
}


destroyHud()
{
	if ( isDefined( self.r1dbg_hudLabelElems ) )
	{
		for ( i = 0; i < self.r1dbg_hudLabelElems.size; i++ )
			self.r1dbg_hudLabelElems[i] destroy();
	}
	if ( isDefined( self.r1dbg_hudValues ) )
	{
		for ( i = 0; i < self.r1dbg_hudValues.size; i++ )
			self.r1dbg_hudValues[i] destroy();
	}
	self.r1dbg_hudLabelElems = undefined;
	self.r1dbg_hudValues = undefined;
}


createHud()
{
	labels = [];
	values = [];
	for ( i = 0; i < level.r1dbg_hudLabels.size; i++ )
	{
		y = 120 + i * 14;
		label = self createFontString( "default", 1.2 );
		label setPoint( "TOPLEFT", "TOPLEFT", 8, y );
		label.alpha = 0.8;
		label.sort = 20;
		label setText( level.r1dbg_hudLabels[i] );
		labels[i] = label;

		value = self createFontString( "default", 1.2 );
		value setPoint( "TOPLEFT", "TOPLEFT", 64, y );
		value.color = ( 1, 1, 0.6 );
		value.sort = 20;
		value setValue( 0 );
		values[i] = value;
	}
	self.r1dbg_hudLabelElems = labels;
	self.r1dbg_hudValues = values;
}


hudLoop()
{
	self endon( "disconnect" );
	self endon( "r1dbg_hud" );
	self createHud();
	for ( ;; )
	{
		self updateHud();
		wait 0.1;
	}
}


updateHud()
{
	values = self.r1dbg_hudValues;
	if ( !isDefined( values ) )
		return;
	clip = 0;
	stock = 0;
	weapon = self getCurrentWeapon();
	if ( isAlive( self ) && isDefined( weapon ) && weapon != "none" )
	{
		clip = self getWeaponAmmoClip( weapon );
		stock = self getWeaponAmmoStock( weapon );
	}
	item = 0;
	size = 0;
	kind = level.r1dbg_listKind;
	if ( isDefined( level.r1dbg_lists[kind] ) )
	{
		item = level.r1dbg_listPos[kind] + 1;
		size = level.r1dbg_lists[kind].size;
	}
	dummies = 0;
	for ( i = 0; i < level.r1dbg_dummies.size; i++ )
	{
		if ( isDefined( level.r1dbg_dummies[i] ) )
			dummies++;
	}
	angles = self getPlayerAngles();

	values[0] setValue( clip );
	values[1] setValue( stock );
	values[2] setValue( item );
	values[3] setValue( size );
	values[4] setValue( int( self.origin[0] ) );
	values[5] setValue( int( self.origin[1] ) );
	values[6] setValue( int( self.origin[2] ) );
	values[7] setValue( int( angles[1] ) );
	values[8] setValue( int( angles[0] ) );
	values[9] setValue( dummies );
}
