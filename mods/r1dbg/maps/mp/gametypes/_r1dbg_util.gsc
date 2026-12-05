// r1dbg: helpers every r1dbg file includes. Names start with dbg so they never meet a function of the game's own
// includes (maps\mp\_utility, _hud_util).

// One line of output: the server console and log, r1dbg_out (readable over rcon: cx_rcon r1dbg_out) and the game
// message window of every human player (r1-mod's in-game console shows it too). iPrintLn text takes no configstring.
dbgOut( text )
{
	codolPrintLn( "r1dbg: " + text );
	setDvar( "r1dbg_out", text );
	humans = dbgHumans();
	for ( i = 0; i < humans.size; i++ )
		humans[i] iPrintLn( text );
}


dbgIsBot( player )
{
	if ( isDefined( player.isbot ) && player.isbot )
		return true;
	if ( isDefined( player.pers ) && isDefined( player.pers["isBot"] ) && player.pers["isBot"] )
		return true;
	return false;
}


dbgHumans()
{
	result = [];
	for ( i = 0; i < level.players.size; i++ )
	{
		if ( !dbgIsBot( level.players[i] ) )
			result[result.size] = level.players[i];
	}
	return result;
}


dbgBots()
{
	result = [];
	for ( i = 0; i < level.players.size; i++ )
	{
		if ( dbgIsBot( level.players[i] ) )
			result[result.size] = level.players[i];
	}
	return result;
}


// The player commands act on when nothing else is named: the first human, else the first player (a server with only
// bots, as in a headless test).
dbgHost()
{
	humans = dbgHumans();
	if ( humans.size )
		return humans[0];
	if ( level.players.size )
		return level.players[0];
	return undefined;
}


// Players a target spec names: me, all, bots, humans, an entity number, or part of a name (any case, colour codes
// ignored).
dbgResolve( spec )
{
	spec = toLower( spec );
	result = [];
	if ( spec == "" || spec == "me" || spec == "host" )
	{
		host = dbgHost();
		if ( isDefined( host ) )
			result[0] = host;
		return result;
	}
	if ( spec == "all" )
		return level.players;
	if ( spec == "bots" )
		return dbgBots();
	if ( spec == "humans" )
		return dbgHumans();

	if ( dbgIsNumber( spec ) )
	{
		num = int( spec );
		for ( i = 0; i < level.players.size; i++ )
		{
			if ( level.players[i] getEntityNumber() == num )
				result[0] = level.players[i];
		}
		return result;
	}

	for ( i = 0; i < level.players.size; i++ )
	{
		name = toLower( strColorStrip( level.players[i].name ) );
		if ( isSubStr( name, spec ) )
			result[result.size] = level.players[i];
	}
	return result;
}


dbgIsNumber( text )
{
	if ( text == "" )
		return false;
	digits = "0123456789";
	for ( i = 0; i < text.size; i++ )
	{
		c = text[i];
		if ( i == 0 && c == "-" && text.size > 1 )
			continue;
		if ( !isSubStr( digits, c ) )
			return false;
	}
	return true;
}


// The words of args from index first on, joined by spaces.
dbgJoin( args, first )
{
	text = "";
	for ( i = first; i < args.size; i++ )
	{
		if ( text != "" )
			text = text + " ";
		text = text + args[i];
	}
	return text;
}


dbgArg( args, index, fallback )
{
	if ( index < args.size )
		return args[index];
	return fallback;
}


// "1", "on", "yes" -> true; "0", "off", "no" -> false; a missing word toggles current.
dbgSwitch( args, index, current )
{
	if ( index >= args.size )
		return !current;
	word = toLower( args[index] );
	if ( word == "0" || word == "off" || word == "no" || word == "false" )
		return false;
	return true;
}


dbgVec( v )
{
	return "(" + int( v[0] ) + " " + int( v[1] ) + " " + int( v[2] ) + ")";
}


// Where a player looks: the first thing a bullet would hit within range, or the point at range.
dbgLookPoint( range )
{
	eye = self getEye();
	end = eye + anglesToForward( self getPlayerAngles() ) * range;
	trace = bulletTrace( eye, end, false, self );
	return trace["position"];
}


// Lines of a text file under the server's home folder (fs_homepath), without blank lines and # or // comments.
// Script files cannot reach anything outside that folder. Undefined when the file cannot be opened.
dbgReadLines( path )
{
	fh = fs_fopen( path, "read" );
	if ( !fh )
		return undefined;
	lines = [];
	for ( ;; )
	{
		line = fs_readline( fh );
		if ( !isDefined( line ) )
			break;
		line = dbgTrim( line );
		if ( line == "" || getSubStr( line, 0, 1 ) == "#" || getSubStr( line, 0, 2 ) == "//" )
			continue;
		lines[lines.size] = line;
	}
	fs_fclose( fh );
	return lines;
}


// The words of every line of a list file (several names may share a line), or of a dvar's value.
dbgWordsOfFile( path )
{
	lines = dbgReadLines( path );
	if ( !isDefined( lines ) )
		return undefined;
	words = [];
	for ( i = 0; i < lines.size; i++ )
	{
		parts = strTok( lines[i], " \t," );
		for ( j = 0; j < parts.size; j++ )
			words[words.size] = parts[j];
	}
	return words;
}


dbgTrim( text )
{
	start = 0;
	end = text.size;
	while ( start < end && dbgIsSpace( text[start] ) )
		start++;
	while ( end > start && dbgIsSpace( text[end - 1] ) )
		end--;
	if ( start == 0 && end == text.size )
		return text;
	return getSubStr( text, start, end );
}


dbgIsSpace( c )
{
	return c == " " || c == "\t" || c == "\n";
}


// The file name r1dbg reads for a list: a bare name gets the r1dbg\ folder and .txt.
dbgListPath( name )
{
	if ( !isSubStr( name, "." ) )
		name = name + ".txt";
	if ( !isSubStr( name, "/" ) && !isSubStr( name, "\\" ) )
		name = "r1dbg/" + name;
	return name;
}
