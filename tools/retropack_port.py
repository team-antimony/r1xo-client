#!/usr/bin/env python3
"""Build private\\mods\\retropack from the retro-pack MW2 1.0.2b sources (third party, no licence: stays in private\\).

usage: retropack_port.py <clone>\\(Outdated) MW2\\maps\\mp  <mod dir>

The mod replaces none of the stock files. It copies the retropack folder, applies the small source patches below,
and keeps the menu hooks of the original _missions.gsc in _retropack_missions.gsc (written by hand, see there).
"""
import os
import re
import shutil
import sys

PATCHES = {
    '_retropack_utility.gsc': [
        # createBarElem: an elemType "bar" makes setPoint touch self.bar, which this hud has not got; a plain icon works
        ('barElemBG.elemType = "bar";', 'barElemBG.elemType = "icon";'),
        ('    barElemBG setPoint(align, relative, x, y);', '    barElemBG setParent( level.uiParent );\n    barElemBG setPoint(align, relative, x, y);'),
        # setText(undefined) raises here; the menu has slots with no entry
        ('    fontElem setText(text);', '    if ( !isDefined( text ) )\n\t\ttext = "";\n    fontElem setText(text);'),
    ],
    '_retropack.gsc': [
        # this VM raises where IW4 returned undefined: negative array index, undefined array index, field of undefined
        ('    self.menu = spawnStruct();', '    self.menu = spawnStruct();\n    self.menu.savedPos = [];'),
        ('self.menu.savedPos[self.menu.current] = self.scroller;',
         'if ( isDefined( self.menu.current ) )\n\t\tself.menu.savedPos[self.menu.current] = self.scroller;'),
        ('if(!isDefined(self.menu.text[self.menu.current][self.Scroller-self.MenuMaxSizeHalf])||',
         'if(self.Scroller-self.MenuMaxSizeHalf<0||!isDefined(self.menu.text[self.menu.current][self.Scroller-self.MenuMaxSizeHalf])||'),
        (r'level\.players\[(\d+)\]\.name', r'maps\mp\gametypes\_retropack_missions::rpPlayerName(\1)', True),
        # the menu opened on a stale ADS tap: waittill blocked until actionslot 1 came, whatever ADS did meanwhile
        ('            if(self adsbuttonpressed()) //open\n            {\n\t\t\t\tself waittill("menu_open");\n',
         '            self waittill("menu_open");\n            if(self adsbuttonpressed()) //open\n            {\n'),
    ],
    '_retropack_functions.gsc': [
        # the original includes the replaced _missions; ours holds the same hooks
        (r'#include maps\mp\gametypes\_missions;', r'#include maps\mp\gametypes\_retropack_missions;'),
        # giveperk lives in _perks on 3.19 (an #include would clash on init/onPlayerSpawned)
        (r'(?i)(?<!::)\bgiveperk\(', r'maps\mp\perks\_perks::givePerk(', True),
        # bots: 3.19 test clients need the combat-bot mark (else the loadout code raises) and have no secure profile
        ('        bot[i] thread spawnBot(team);',
         '\t\tbot[i].codolCombatBot = true;\n\t\tbot[i].codolBotClass = randomInt( 9 );\n'
         '\t\tbot[i].pers["codolCombatBot"] = true;\n\t\tbot[i].pers["codolBotClass"] = bot[i].codolBotClass;\n'
         '        bot[i] thread spawnBot(team);'),
        ('\t\tbot[i] setPlayerData( "experience", randomInt(2516000));\n', ''),
        ('\t\tbot[i] setPlayerData( "prestige", randomInt(11));\n', ''),
        ('\t\tbot[i] _clearPerks();', '\t\tif ( !isDefined( bot[i].perks ) )\n\t\t\tbot[i].perks = [];'),
        # bots join as azza's do (team and class through the level callbacks); the menuresponse class names are
        # empty custom classes on 3.19 and give the bot the default weapon, whose model the 3.19 client cannot load
        (r'(?s)\nspawnBot\(team\)\n\{.*?\n\}\n',
         '\nspawnBot(team)\n{\n\tself endon("disconnect");\n\twait 1;\n\tif ( team == "axis" )\n\t\tself [[ level.axis ]]();\n'
         '\telse\n\t\tself [[ level.allies ]]();\n\twait 0.25;\n\tself.selectedClass = true;\n\tself [[ level.class ]]( "class0" );\n}\n', True),
        # explosive bullets: no living target (or no eb choice yet) raised on this VM
        ('\t\tdoMod = "MOD_RIFLE_BULLET";',
         '\t\tif ( !isDefined( aimAt ) || !isDefined( self.selecteb ) )\n\t\t\tcontinue;\n\t\tdoMod = "MOD_RIFLE_BULLET";'),
        # IW4-only builtin
        (r'(?i)switchToWeaponImmediate', 'switchToWeapon', True),
    ],
}


def main():
    src, mod = sys.argv[1], sys.argv[2]
    dst = os.path.join(mod, 'maps', 'mp', 'retropack')
    os.makedirs(dst, exist_ok=True)
    for name in os.listdir(os.path.join(src, 'retropack')):
        with open(os.path.join(src, 'retropack', name), encoding='utf-8', errors='replace', newline='') as f:
            text = f.read().replace('\r\n', '\n')
        # IW4 compares undefined == value as false; this VM raises. Guard comparisons of pers[...] with a literal.
        text, g = re.subn(r'([A-Za-z_][\w\.\[\]]*\.pers\["\w+"\])\s*(==|!=)\s*("[^"]*"|true|false|-?\d+)',
                          lambda m: ('(isDefined(%s) && %s == %s)' if m.group(2) == '==' else '(!isDefined(%s) || %s != %s)')
                          % (m.group(1), m.group(1), m.group(3)), text)
        if g:
            print('%s: %d guarded pers comparisons' % (name, g))
        for pat, rep, *rx in PATCHES.get(name, []):
            if rx:
                text, n = re.subn(pat, lambda m: rep.replace(chr(92) + '1', m.group(1) if m.groups() else ''), text)
            else:
                n = text.count(pat)
                text = text.replace(pat, rep)
            print('%s: %d x %s' % (name, n, pat[:50]))
        with open(os.path.join(dst, name), 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)


if __name__ == '__main__':
    main()
