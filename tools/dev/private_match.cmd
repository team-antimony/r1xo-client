@echo off
rem Template for the console command `devmap <map> [gametype]` (r1-mod.ini: private_server=<this file>).
rem Called as: private_match.cmd <port> <map> <gametype> <rcon_password> [bind ip] [master|-] [join password|-] [map|devmap]
rem (`host` passes the last three: the master it is listed with, the r1_joinPassword, and map = no cheats).
rem Starts a hidden r1-server on 127.0.0.1:<port>, off the server list, and returns at once. The game ends it when it
rem closes; `devmap` then loads the map with sv_cheats 1 and joins. For another server build, copy this file and
rem change the last line. Needs server_dir / c1_install / game_dir in r1-mod.ini (see run_native.ps1).
setlocal
set "MASTERARG=-NoMaster"
if not "%~6"=="" if not "%~6"=="-" set "MASTERARG=-Master %~6"
set "JOINARG="
if not "%~7"=="" if not "%~7"=="-" set "JOINARG=-JoinPassword %~7"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0run_native.ps1" -Port %1 -Map %2 -GameType %3 -RconPassword %4 -Bind %5 -KeepOthers %MASTERARG% %JOINARG% -HomeDir "%TEMP%\r1-private-%1" -LogName private
