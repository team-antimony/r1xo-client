#include maps\mp\gametypes\_hud_util;
#include maps\mp\gametypes\_r1dbg_util;
#include maps\mp\gametypes\_azza_util;
/*
	azza: a trickshot lobby menu for CoDOL, rewritten from the ideas of the IW4x "nuisance" menu.

	Controls (the client sends only its fixed action table, so everything sits on real buttons):
		ADS + [{+actionslot 2}]   open the menu
		[{+actionslot 1}] / [{+actionslot 2}]   move
		[{+usereload}]            select (a toggle flips, a value steps forward)
		[{+actionslot 3}] / [{+actionslot 4}]   step a value back / forward
		[{+melee}]                back, and close from the main page
	With the menu closed the actionslots run the binds chosen in "Binds" (and crouch + left/down save/load).

	Every distinct string a hud elem shows takes one of 512 configstrings until the next map (shared with the game),
	so rows reuse a fixed set of labels, toggles show their state as a coloured square and values as numbers.

	State: a player's settings live in self.pers["azza"] and the lobby's in game["azza"], so both survive round
	restarts. Files: _azza_menu (the pages), _azza_self (self, teleport, binds, UFO, EB), _azza_bots (bots),
	_azza_lobby (lobby settings, slow motion, killcam, time, spawnables, bolt movement). Started by _r1_main.gsc.
*/

init()
{
	precacheShader( "white" );

	if ( !isDefined( game["azza"] ) )
		game["azza"] = [];
	if ( getDvar( "azza_access" ) == "" )
		setDvar( "azza_access", "all" );

	level.azzaRows = 14;
	level.azzaRowH = 16;
	level.azzaMenus = [];
	level.azzaHint = "ADS+[{+actionslot 2}] open   [{+actionslot 1}]/[{+actionslot 2}] move   [{+usereload}] select   [{+melee}] back";

	maps\mp\gametypes\_azza_self::init();
	maps\mp\gametypes\_azza_bots::init();
	maps\mp\gametypes\_azza_lobby::init();
	maps\mp\gametypes\_azza_menu::build();

	level thread onPlayerConnect();
	codolPrintLn( "azza: ready on " + getDvar( "mapname" ) + " (" + getDvar( "g_gametype" ) + "), " + level.azzaMenus.size + " pages; ADS + actionslot 2 opens the menu" );
}


/*
	access: azza_access "all" (default) gives everyone the menu, "admins" only the admins. Admins are the first human
	on the server and every name in azza_admins (space separated, colour codes ignored). Lobby pages are admin only.
*/
isAdmin()
{
	if ( dbgIsBot( self ) )
		return false;
	host = dbgHost();
	if ( isDefined( host ) && host == self )
		return true;
	names = strTok( toLower( getDvar( "azza_admins" ) ), " ," );
	mine = toLower( strColorStrip( self.name ) );
	for ( i = 0; i < names.size; i++ )
	{
		if ( names[i] == mine )
			return true;
	}
	return false;
}


canUseMenu()
{
	if ( dbgIsBot( self ) )
		return false;
	if ( getDvar( "azza_access" ) == "admins" )
		return self isAdmin();
	return true;
}


/*
	players
*/
onPlayerConnect()
{
	for ( ;; )
	{
		level waittill( "connected", player );
		if ( !isDefined( player.pers["azza"] ) )
			player.pers["azza"] = [];
		player thread watchInput();
		player thread onPlayerSpawned();
	}
}


onPlayerSpawned()
{
	self endon( "disconnect" );
	for ( ;; )
	{
		self waittill( "spawned_player" );
		self thread maps\mp\gametypes\_azza_self::onSpawned();
		self thread maps\mp\gametypes\_azza_bots::onSpawned();
		self thread maps\mp\gametypes\_azza_lobby::onSpawned();
	}
}


/*
	input: the client's action notifies (r1-server codol_script_notify.c), one relay thread per command
*/
watchInput()
{
	self endon( "disconnect" );
	wait 0.5;
	if ( dbgIsBot( self ) )
		return;

	self.azzaLastSel = 0;
	self.azzaOpen = false;
	self listen( "azza_up", "+actionslot 1", "up" );
	self listen( "azza_down", "+actionslot 2", "down" );
	self listen( "azza_left", "+actionslot 3", "left" );
	self listen( "azza_right", "+actionslot 4", "right" );
	self listen( "azza_sel", "+usereload", "sel" );
	self listen( "azza_sel2", "+activate", "sel" );
	self listen( "azza_sel3", "+reload", "sel" );
	self listen( "azza_back", "+melee", "back" );

	for ( ;; )
	{
		self waittill( "azza_btn", button );
		self handleButton( button );
	}
}


listen( event, command, button )
{
	self notifyOnPlayerCommand( event, command );
	self thread relay( event, button );
}


relay( event, button )
{
	self endon( "disconnect" );
	for ( ;; )
	{
		self waittill( event );
		self notify( "azza_btn", button );
	}
}


slotOf( button )
{
	if ( button == "up" )
		return 1;
	if ( button == "down" )
		return 2;
	if ( button == "left" )
		return 3;
	if ( button == "right" )
		return 4;
	return 0;
}


handleButton( button )
{
	// one key can send both +usereload and +activate: count it once
	if ( button == "sel" )
	{
		now = getTime();
		if ( now - self.azzaLastSel < 200 )
			return;
		self.azzaLastSel = now;
	}

	if ( self.azzaOpen )
	{
		self menuButton( button );
		return;
	}

	slot = slotOf( button );
	if ( !slot )
		return;
	if ( slot == 2 && self adsButtonPressed() )
	{
		if ( self canUseMenu() )
			self azOpen( "main" );
		return;
	}
	self thread maps\mp\gametypes\_azza_self::onSlot( slot );
}


/*
	menu engine. A page is level.azzaMenus[name]: title, parent, items, and optionally build (a function that makes
	the items when the page opens, for the player list). An item: label, kind (sub, act, tog, val), fn, arg, key,
	scope (self or level), values, admin.
*/
azOpen( name )
{
	if ( !isDefined( level.azzaMenus[name] ) )
		return;
	if ( !self.azzaOpen )
	{
		self.azzaOpen = true;
		self createMenuHud();
	}
	self.azzaMenu = name;
	self.azzaItems = self pageItems( name );
	self.azzaCursor = 0;
	if ( isDefined( self.azzaCursorOf ) && isDefined( self.azzaCursorOf[name] ) && self.azzaCursorOf[name] < self.azzaItems.size )
		self.azzaCursor = self.azzaCursorOf[name];
	self drawMenu();
}


azClose()
{
	if ( !self.azzaOpen )
		return;
	self.azzaOpen = false;
	self destroyMenuHud();
}


pageItems( name )
{
	page = level.azzaMenus[name];
	items = page.items;
	if ( isDefined( page.build ) )
		items = self [[ page.build ]]();
	admin = self isAdmin();
	result = [];
	for ( i = 0; i < items.size; i++ )
	{
		if ( items[i].admin && !admin )
			continue;
		result[result.size] = items[i];
	}
	return result;
}


menuButton( button )
{
	items = self.azzaItems;
	if ( button == "back" )
	{
		parent = level.azzaMenus[self.azzaMenu].parent;
		if ( isDefined( parent ) )
			self azOpen( parent );
		else
			self azClose();
		return;
	}
	if ( !items.size )
		return;
	if ( button == "up" )
	{
		self.azzaCursor--;
		if ( self.azzaCursor < 0 )
			self.azzaCursor = items.size - 1;
	}
	else if ( button == "down" )
	{
		self.azzaCursor++;
		if ( self.azzaCursor >= items.size )
			self.azzaCursor = 0;
	}
	else if ( button == "sel" || button == "right" )
	{
		self choose( items[self.azzaCursor], 1, button == "sel" );
	}
	else if ( button == "left" )
	{
		self choose( items[self.azzaCursor], -1, false );
	}
	if ( !isDefined( self.azzaCursorOf ) )
		self.azzaCursorOf = [];
	self.azzaCursorOf[self.azzaMenu] = self.azzaCursor;
	if ( self.azzaOpen )
		self drawMenu();
}


// step: +1 or -1 for values; activate: select pressed (subs and actions run only on select or right)
choose( item, step, activate )
{
	if ( item.kind == "sub" )
	{
		if ( step > 0 )
		{
			self.azzaArg = item.arg;
			self azOpen( item.fn );
		}
		return;
	}
	if ( item.kind == "act" )
	{
		if ( step > 0 )
			self thread [[ item.fn ]]( item.arg );
		return;
	}
	if ( item.kind == "tog" )
	{
		on = !self itemValue( item );
		self setItemValue( item, on );
		if ( isDefined( item.fn ) )
			self thread [[ item.fn ]]( on );
		self say( item.label + " " + onOff( on ) );
		return;
	}
	if ( item.kind == "val" )
	{
		current = self itemValue( item );
		index = 0;
		for ( i = 0; i < item.values.size; i++ )
		{
			if ( item.values[i] == current )
				index = i;
		}
		index = index + step;
		if ( index >= item.values.size )
			index = 0;
		if ( index < 0 )
			index = item.values.size - 1;
		value = item.values[index];
		self setItemValue( item, value );
		if ( isDefined( item.fn ) )
			self thread [[ item.fn ]]( value );
		self say( item.label + " " + value );
	}
}


// A value never set reads as the item's first value (its default); a toggle never set is off. Scope "dvar": the
// key is a server dvar (lobby settings live there, so they survive a map change and show what the server runs).
itemValue( item )
{
	if ( item.scope == "dvar" )
	{
		if ( getDvar( item.key ) == "" )
		{
			if ( item.kind == "val" )
				return item.values[0];
			return 0;
		}
		return getDvarFloat( item.key );
	}
	if ( item.scope == "level" )
		set = isDefined( game["azza"][item.key] );
	else
		set = isDefined( self.pers["azza"] ) && isDefined( self.pers["azza"][item.key] );
	if ( !set )
	{
		if ( item.kind == "val" )
			return item.values[0];
		return 0;
	}
	if ( item.scope == "level" )
		return lGet( item.key );
	return self pGet( item.key );
}


setItemValue( item, value )
{
	if ( item.scope == "dvar" )
	{
		if ( item.kind == "tog" )
			value = int( value );
		setDvar( item.key, value );
		return;
	}
	if ( item.scope == "level" )
		lSet( item.key, value );
	else
		self pSet( item.key, value );
}


/*
	hud
*/
createMenuHud()
{
	rows = level.azzaRows;
	rowH = level.azzaRowH;
	x = 24;
	y = 96;
	width = 270;

	self.azzaBg = self menuIcon( width, 44 + rows * rowH, x - 10, y - 30, 900 );
	self.azzaBg.color = ( 0, 0, 0 );
	self.azzaBg.alpha = 0.7;

	self.azzaBar = self menuIcon( width, rowH, x - 10, y, 901 );
	self.azzaBar.color = ( 0.85, 0.15, 0.55 );
	self.azzaBar.alpha = 0.6;

	self.azzaTitle = self menuText( 1.5, x, y - 26, 903 );
	self.azzaTitle.color = ( 1, 0.6, 0.85 );

	self.azzaHintElem = self menuText( 0.9, x - 6, y + rows * rowH + 2, 903 );
	self.azzaHintElem.alpha = 0.7;
	self.azzaHintElem setText( level.azzaHint );

	self.azzaLabels = [];
	self.azzaMarks = [];
	self.azzaValues = [];
	for ( i = 0; i < rows; i++ )
	{
		self.azzaMarks[i] = self menuIcon( 8, 8, x, y + i * rowH + 4, 902 );
		self.azzaLabels[i] = self menuText( 1.2, x + 14, y + i * rowH, 903 );
		self.azzaValues[i] = self menuText( 1.2, x + 200, y + i * rowH, 903 );
		self.azzaValues[i].color = ( 1, 1, 0.6 );
	}
}


menuIcon( width, height, x, y, sort )
{
	elem = self createIcon( "white", width, height );
	elem setPoint( "TOPLEFT", "TOPLEFT", x, y );
	elem.sort = sort;
	elem.foreground = true;
	elem.archived = false;
	elem.hidewheninmenu = true;
	return elem;
}


menuText( scale, x, y, sort )
{
	elem = self createFontString( "default", scale );
	elem setPoint( "TOPLEFT", "TOPLEFT", x, y );
	elem.sort = sort;
	elem.foreground = true;
	elem.archived = false;
	elem.hidewheninmenu = true;
	return elem;
}


destroyMenuHud()
{
	elems = [];
	elems[0] = self.azzaBg;
	elems[1] = self.azzaBar;
	elems[2] = self.azzaTitle;
	elems[3] = self.azzaHintElem;
	for ( i = 0; i < elems.size; i++ )
	{
		if ( isDefined( elems[i] ) )
			elems[i] destroy();
	}
	for ( i = 0; i < self.azzaLabels.size; i++ )
	{
		self.azzaLabels[i] destroy();
		self.azzaMarks[i] destroy();
		self.azzaValues[i] destroy();
	}
	self.azzaLabels = [];
	self.azzaMarks = [];
	self.azzaValues = [];
}


drawMenu()
{
	page = level.azzaMenus[self.azzaMenu];
	items = self.azzaItems;
	rows = level.azzaRows;

	self.azzaTitle setText( page.title );

	top = 0;
	if ( self.azzaCursor >= rows )
		top = self.azzaCursor - rows + 1;

	for ( i = 0; i < rows; i++ )
	{
		index = top + i;
		label = self.azzaLabels[i];
		mark = self.azzaMarks[i];
		value = self.azzaValues[i];
		if ( index >= items.size )
		{
			label.alpha = 0;
			mark.alpha = 0;
			value.alpha = 0;
			continue;
		}
		item = items[index];
		label setText( item.label );
		label.alpha = 1;
		mark.alpha = 0;
		value.alpha = 0;
		if ( item.kind == "tog" )
		{
			mark.alpha = 1;
			if ( self itemValue( item ) )
				mark.color = ( 0.2, 1, 0.3 );
			else
				mark.color = ( 0.35, 0.35, 0.35 );
		}
		else if ( item.kind == "val" )
		{
			value setValue( self itemValue( item ) );
			value.alpha = 1;
		}
		else if ( item.kind == "sub" )
		{
			mark.alpha = 1;
			mark.color = ( 0.85, 0.15, 0.55 );
		}
	}

	if ( items.size )
	{
		self.azzaBar.alpha = 0.6;
		self.azzaBar setPoint( "TOPLEFT", "TOPLEFT", 14, 96 + ( self.azzaCursor - top ) * level.azzaRowH );
	}
	else
	{
		self.azzaBar.alpha = 0;
	}
}


/*
	page building (used by _azza_menu)
*/
addPage( name, title, parent )
{
	page = spawnStruct();
	page.name = name;
	page.title = title;
	page.parent = parent;
	page.items = [];
	level.azzaMenus[name] = page;
	return page;
}


newItem( page, label, kind, admin )
{
	item = spawnStruct();
	item.label = label;
	item.kind = kind;
	item.admin = admin;
	item.scope = "self";
	if ( isDefined( page ) )
		page.items[page.items.size] = item;
	return item;
}


addSub( page, label, target, admin )
{
	item = newItem( page, label + " >", "sub", admin );
	item.fn = target;
	return item;
}


addAct( page, label, fn, arg, admin )
{
	item = newItem( page, label, "act", admin );
	item.fn = fn;
	item.arg = arg;
	return item;
}


addTog( page, label, key, scope, fn, admin )
{
	item = newItem( page, label, "tog", admin );
	item.key = key;
	item.scope = scope;
	item.fn = fn;
	return item;
}


// values: numbers; the first is the default (a key never set shows it)
addVal( page, label, key, scope, values, fn, admin )
{
	item = newItem( page, label, "val", admin );
	item.key = key;
	item.scope = scope;
	item.values = values;
	item.fn = fn;
	return item;
}


nums( text )
{
	words = strTok( text, " " );
	result = [];
	for ( i = 0; i < words.size; i++ )
		result[i] = float( words[i] );
	return result;
}
