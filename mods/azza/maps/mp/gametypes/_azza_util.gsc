// azza: state and message helpers every azza file includes (no init here, so including it never clashes).
//
// A player's settings live in self.pers["azza"], the lobby's in game["azza"]: both survive round restarts.

pGet( key )
{
	if ( !isDefined( self.pers["azza"] ) || !isDefined( self.pers["azza"][key] ) )
		return 0;
	return self.pers["azza"][key];
}


pSet( key, value )
{
	if ( !isDefined( self.pers["azza"] ) )
		self.pers["azza"] = [];
	self.pers["azza"][key] = value;
}


// The value, or fallback when it was never set (the same default the menu shows).
pVal( key, fallback )
{
	if ( !isDefined( self.pers["azza"] ) || !isDefined( self.pers["azza"][key] ) )
		return fallback;
	return self.pers["azza"][key];
}


lGet( key )
{
	if ( !isDefined( game["azza"][key] ) )
		return 0;
	return game["azza"][key];
}


lSet( key, value )
{
	game["azza"][key] = value;
}


lVal( key, fallback )
{
	if ( !isDefined( game["azza"][key] ) )
		return fallback;
	return game["azza"][key];
}


// A message for one player (iPrintLn text takes no configstring).
say( text )
{
	if ( isPlayer( self ) && !azIsBot( self ) )
		self iPrintLn( text );
}


onOff( on )
{
	if ( on )
		return "^2on";
	return "^1off";
}


azIsBot( player )
{
	return maps\mp\gametypes\_r1dbg_util::dbgIsBot( player );
}


// Living players on the other side (everyone else in free-for-all).
azEnemies( player )
{
	result = [];
	for ( i = 0; i < level.players.size; i++ )
	{
		p = level.players[i];
		if ( p == player || !isAlive( p ) )
			continue;
		if ( level.teamBased && isDefined( p.pers["team"] ) && isDefined( player.pers["team"] ) && p.pers["team"] == player.pers["team"] )
			continue;
		result[result.size] = p;
	}
	return result;
}
