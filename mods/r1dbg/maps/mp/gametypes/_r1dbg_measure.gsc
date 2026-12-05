#include maps\mp\gametypes\_hud_util;
#include maps\mp\gametypes\_r1dbg_util;
/*
	r1dbg measure: where things are and how far apart, for placing things by eye (devmap / sv_cheats 1 only).
	Fly with ufo or noclip and read the numbers:

	measure [0|1]       a readout on the right: your eye, view angles, the point you aim at and its distance, the
	                    ground under you, and the distances to marks A and B
	mark <a|b> [here]   put mark A or B where you aim (here: where you stand); clear removes both
	menucam [0|1|all]   the 3.19 menu backdrop from your point of view: your eye is the lobby camera, and dummies
	                    dressed like you stand where the lobby characters would (1: your own character, all: the
	                    whole line-up of 9). They follow your view.
	menucam pin         prints the r1-mod line that puts the menu camera here (cx_menuscene_pos x y z yaw)

	The line-up comes from the 3.19 viewer map (mp_ui_viewer, station team_lobby): camera team_camera_urb, 31.7
	above the floor, characters s1_place1..9 on the floor in front of it. r1-mod's menu_scene moves that station
	so the camera's floor point is (x, y, z) of cx_menuscene_pos and its yaw is the yaw given. Numbers are in the
	camera's frame: units forward, units to the left, height above the floor, the character's yaw relative to
	the camera's.
*/

init()
{
	maps\mp\gametypes\_r1dbg::addVerb( "measure", "player", ::verbMeasure, "measure", "measure [0|1]: readout of your eye, aim point and distance, ground, marks (sv_cheats 1)" );
	maps\mp\gametypes\_r1dbg::addVerb( "mark", "player", ::verbMark, "measure", "mark <a|b> [here] | mark clear: a point to measure to (sv_cheats 1)" );
	maps\mp\gametypes\_r1dbg::addVerb( "menucam", "player", ::verbMenuCam, "measure", "menucam [0|1|all|pin]: preview the 3.19 menu line-up from your view; pin prints cx_menuscene_pos (sv_cheats 1)" );

	level.r1dbg_measureLabels = strTok( "eye_x eye_y eye_z yaw pitch aim_dist aim_x aim_y aim_z ground above to_A to_B A-B A-B_flat A-B_up menu_dist menu_floor cam_drop uneven", " " );

	// team_lobby line-up: forward, left, height, yaw relative to the camera
	level.r1dbg_menuCamHeight = 31.7;
	level.r1dbg_menuSlots = [];
	addSlot( 216.8, -4.5, 0, 175.6 );
	addSlot( 195.5, 15.6, 0, 177.6 );
	addSlot( 236.6, 26.6, 0, 180.6 );
	addSlot( 253.6, 56.8, 0, 185.6 );
	addSlot( 217.0, -33.7, 0, 166.6 );
	addSlot( 210.9, 44.5, 0, 187.6 );
	addSlot( 238.9, -59.8, 0, 161.6 );
	addSlot( 191.3, -22.3, 0, 169.6 );
	addSlot( 253.7, -18.7, 29.4, 173.6 );
}


addSlot( forward, left, up, yaw )
{
	slot = spawnStruct();
	slot.forward = forward;
	slot.left = left;
	slot.up = up;
	slot.yaw = yaw;
	level.r1dbg_menuSlots[level.r1dbg_menuSlots.size] = slot;
}


// These tools are for a devmap / sv_cheats 1 server, as god, noclip and ufo are.
measureAllowed( what )
{
	if ( getDvarInt( "sv_cheats" ) == 1 )
		return true;
	dbgOut( what + ": needs sv_cheats 1 (devmap)" );
	return false;
}


/*
	Geometry
*/

// The first thing below a point (within 8192 units), or the point itself when nothing is there.
groundBelow( point )
{
	trace = bulletTrace( point, point - ( 0, 0, 8192 ), false, self );
	return trace["position"];
}


// A line-up slot for a camera floor point and yaw: (x, y) on the map, height = floor + the slot's own height.
slotPoint( base, yaw, slot )
{
	flat = ( 0, yaw, 0 );
	point = base + anglesToForward( flat ) * slot.forward - anglesToRight( flat ) * slot.left;
	return ( point[0], point[1], base[2] + slot.up );
}


// Where the menu camera's floor point would be for this player's view: under the eye, at the height of the
// ground under the player's own character (slot 1), so that character stands on the ground.
menuFloor()
{
	eye = self getEye();
	view = self getPlayerAngles();
	yaw = view[1];
	feet = slotPoint( ( eye[0], eye[1], eye[2] ), yaw, level.r1dbg_menuSlots[0] );
	ground = self groundBelow( ( feet[0], feet[1], eye[2] ) );
	return ( eye[0], eye[1], ground[2] );
}


/*
	measure
*/

verbMeasure( args )
{
	if ( dbgIsBot( self ) || !measureAllowed( "measure" ) )
		return;
	current = isDefined( self.r1dbg_measure ) && self.r1dbg_measure;
	self.r1dbg_measure = dbgSwitch( args, 0, current );
	self notify( "r1dbg_measure" );
	self destroyMeasureHud();
	if ( self.r1dbg_measure )
		self thread measureLoop();
	dbgOut( self.name + ": measure " + self.r1dbg_measure );
}


destroyMeasureHud()
{
	if ( isDefined( self.r1dbg_measureLabelElems ) )
	{
		for ( i = 0; i < self.r1dbg_measureLabelElems.size; i++ )
			self.r1dbg_measureLabelElems[i] destroy();
	}
	if ( isDefined( self.r1dbg_measureValues ) )
	{
		for ( i = 0; i < self.r1dbg_measureValues.size; i++ )
			self.r1dbg_measureValues[i] destroy();
	}
	self.r1dbg_measureLabelElems = undefined;
	self.r1dbg_measureValues = undefined;
}


createMeasureHud()
{
	labels = [];
	values = [];
	for ( i = 0; i < level.r1dbg_measureLabels.size; i++ )
	{
		y = 90 + i * 13;
		label = self createFontString( "default", 1.1 );
		label setPoint( "TOPRIGHT", "TOPRIGHT", -70, y );
		label.alpha = 0.8;
		label.sort = 20;
		label setText( level.r1dbg_measureLabels[i] );
		labels[i] = label;

		value = self createFontString( "default", 1.1 );
		value setPoint( "TOPRIGHT", "TOPRIGHT", -8, y );
		value.color = ( 0.6, 1, 1 );
		value.sort = 20;
		value setValue( 0 );
		values[i] = value;
	}
	self.r1dbg_measureLabelElems = labels;
	self.r1dbg_measureValues = values;
}


measureLoop()
{
	self endon( "disconnect" );
	self endon( "r1dbg_measure" );
	self createMeasureHud();
	for ( ;; )
	{
		self updateMeasureHud();
		wait 0.1;
	}
}


// One decimal is enough to place things and keeps the readout steady.
tenth( number )
{
	return int( number * 10 ) / 10;
}


updateMeasureHud()
{
	values = self.r1dbg_measureValues;
	if ( !isDefined( values ) )
		return;
	eye = self getEye();
	angles = self getPlayerAngles();
	trace = bulletTrace( eye, eye + anglesToForward( angles ) * 8192, false, self );
	aim = trace["position"];
	ground = self groundBelow( eye );

	toA = 0;
	toB = 0;
	ab = 0;
	abFlat = 0;
	abUp = 0;
	if ( isDefined( self.r1dbg_markA ) )
		toA = distance( eye, self.r1dbg_markA );
	if ( isDefined( self.r1dbg_markB ) )
		toB = distance( eye, self.r1dbg_markB );
	if ( isDefined( self.r1dbg_markA ) && isDefined( self.r1dbg_markB ) )
	{
		d = self.r1dbg_markB - self.r1dbg_markA;
		ab = length( d );
		abFlat = length( ( d[0], d[1], 0 ) );
		abUp = d[2];
	}

	menuDist = 0;
	menuFloorZ = 0;
	camDrop = 0;
	uneven = 0;
	if ( isDefined( self.r1dbg_menuCam ) && self.r1dbg_menuCam )
	{
		base = self menuFloor();
		feet = slotPoint( base, angles[1], level.r1dbg_menuSlots[0] );
		menuDist = distance( eye, feet );
		menuFloorZ = base[2];
		camDrop = eye[2] - ( base[2] + level.r1dbg_menuCamHeight );
		uneven = self menuUneven( base, angles[1] );
	}

	values[0] setValue( tenth( eye[0] ) );
	values[1] setValue( tenth( eye[1] ) );
	values[2] setValue( tenth( eye[2] ) );
	values[3] setValue( tenth( angles[1] ) );
	values[4] setValue( tenth( angles[0] ) );
	values[5] setValue( tenth( distance( eye, aim ) ) );
	values[6] setValue( tenth( aim[0] ) );
	values[7] setValue( tenth( aim[1] ) );
	values[8] setValue( tenth( aim[2] ) );
	values[9] setValue( tenth( ground[2] ) );
	values[10] setValue( tenth( eye[2] - ground[2] ) );
	values[11] setValue( tenth( toA ) );
	values[12] setValue( tenth( toB ) );
	values[13] setValue( tenth( ab ) );
	values[14] setValue( tenth( abFlat ) );
	values[15] setValue( tenth( abUp ) );
	values[16] setValue( tenth( menuDist ) );
	values[17] setValue( tenth( menuFloorZ ) );
	values[18] setValue( tenth( camDrop ) );
	values[19] setValue( tenth( uneven ) );
}


/*
	mark
*/

verbMark( args )
{
	if ( dbgIsBot( self ) || !measureAllowed( "mark" ) )
		return;
	which = dbgArg( args, 0, "a" );
	if ( which == "clear" )
	{
		self.r1dbg_markA = undefined;
		self.r1dbg_markB = undefined;
		dbgOut( self.name + ": marks cleared" );
		return;
	}
	point = self dbgLookPoint( 8192 );
	if ( dbgArg( args, 1, "" ) == "here" )
		point = self.origin;
	if ( which == "b" )
		self.r1dbg_markB = point;
	else
		self.r1dbg_markA = point;
	dbgOut( self.name + ": mark " + which + " at " + dbgVec( point ) );
}


/*
	menucam
*/

verbMenuCam( args )
{
	if ( dbgIsBot( self ) || !measureAllowed( "menucam" ) )
		return;
	mode = dbgArg( args, 0, "" );
	if ( mode == "pin" )
	{
		self menuPin();
		return;
	}
	count = 1;
	if ( mode == "all" )
	{
		self.r1dbg_menuCam = 1;
		count = level.r1dbg_menuSlots.size;
	}
	else
	{
		current = isDefined( self.r1dbg_menuCam ) && self.r1dbg_menuCam;
		self.r1dbg_menuCam = dbgSwitch( args, 0, current );
	}
	self notify( "r1dbg_menucam" );
	self clearMenuDummies();
	if ( self.r1dbg_menuCam )
		self thread menuCamLoop( count );
	dbgOut( self.name + ": menucam " + self.r1dbg_menuCam + " (" + count + " character(s); measure shows menu_dist, menu_floor, cam_drop, uneven)" );
}


clearMenuDummies()
{
	if ( !isDefined( self.r1dbg_menuDummies ) )
		return;
	for ( i = 0; i < self.r1dbg_menuDummies.size; i++ )
	{
		if ( isDefined( self.r1dbg_menuDummies[i] ) )
			self.r1dbg_menuDummies[i] delete();
	}
	self.r1dbg_menuDummies = undefined;
}


menuCamLoop( count )
{
	self endon( "disconnect" );
	self endon( "r1dbg_menucam" );
	dummies = [];
	for ( i = 0; i < count; i++ )
	{
		dummy = spawn( "script_model", self.origin );
		dummy maps\mp\gametypes\_r1dbg_models::copyLook( self );
		dummies[i] = dummy;
	}
	self.r1dbg_menuDummies = dummies;
	for ( ;; )
	{
		view = self getPlayerAngles();
		yaw = view[1];
		base = self menuFloor();
		for ( i = 0; i < dummies.size; i++ )
		{
			if ( !isDefined( dummies[i] ) )
				continue;
			slot = level.r1dbg_menuSlots[i];
			dummies[i].origin = slotPoint( base, yaw, slot );
			dummies[i].angles = ( 0, yaw + slot.yaw, 0 );
		}
		wait 0.05;
	}
}


// How far the ground under the line-up strays from the floor height (largest of the 9 slots): characters on
// higher ground sink into it, on lower ground they float.
menuUneven( base, yaw )
{
	worst = 0;
	for ( i = 0; i < level.r1dbg_menuSlots.size; i++ )
	{
		point = slotPoint( base, yaw, level.r1dbg_menuSlots[i] );
		ground = self groundBelow( ( point[0], point[1], base[2] + 128 ) );
		off = ground[2] - ( base[2] + level.r1dbg_menuSlots[i].up );
		if ( off < 0 )
			off = 0 - off;
		if ( off > worst )
			worst = off;
	}
	return worst;
}


menuPin()
{
	base = self menuFloor();
	view = self getPlayerAngles();
	yaw = view[1];
	if ( yaw < 0 )
		yaw = yaw + 360;
	line = "cx_menuscene_pos " + tenth( base[0] ) + " " + tenth( base[1] ) + " " + tenth( base[2] ) + " " + tenth( yaw );
	dbgOut( line );
	dbgOut( "menucam pin on " + getDvar( "mapname" ) + ": run that line in r1-mod's console (menu_scene=" + getDvar( "mapname" ) + "), then cx_menuscene_save" );
}
