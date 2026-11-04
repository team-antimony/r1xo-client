param([string]$Map = 'mp_killhouse_sh', [string]$GameType = 'dm', [int]$Bots = 0, [switch]$Build,
      [string]$Native = '', [switch]$Iw4SpawnRaise, [string]$C1Install = '', [string]$QaGame = '', [string]$Backend = '',
      [string]$RconPassword = $(if ($env:R1MOD_RCON_PASSWORD) { $env:R1MOD_RCON_PASSWORD } else { 'r1modlocal' }))
# Start the native QA server (codol-qa-server; plaintext, no DTLS key) on port 28960; log to build\native.log
# Server data comes from this repository's data\ folder (tools\data\setup_data.ps1 fills it).
# -Build: relink bin\codol_dedrun.exe after the old server stops (the running exe is locked); the previous exe
# is kept in bin\rollback and restored if the link fails, so a server always comes back up.
# Only the native QA build: a 2.6.9.7 server (bin2697) has the same process name.
# -Native: the server checkout (codol-qa-server), default the folder next to this repository
# -Iw4SpawnRaise: codol_iw4SpawnRaise 1, the IW4 first raise on spawn instead of C1's ready gun (players only)
# -C1Install: your CoD Online 1.1.1.13 install (CODOL_Client, CODOL_Server\dedicated); default c1_install in r1-mod.ini
# (build\bin\Win32\Release), else $env:R1MOD_C1_INSTALL
# -QaGame: your unpacked QA 3.3.3.3 game folder (its zones are mounted for QA-only maps); default game_dir in r1-mod.ini
# -Backend: the Demonware backend, whose state\ holds the server home; default backend_dir in r1-mod.ini, else backend\
# -RconPassword: default $env:R1MOD_RCON_PASSWORD, else r1modlocal (r1-mod.ini rcon_password must match). The server
# listens on 127.0.0.1 only; set another password before binding it to a reachable address.
$root = Split-Path (Split-Path $PSScriptRoot)
$ini = "$root\build\bin\Win32\Release\r1-mod.ini"
function IniValue([string]$key) {
    if (-not (Test-Path $ini)) { return '' }
    $m = Select-String -Path $ini -Pattern "^$key=(.+)$" | Select-Object -First 1
    if ($m) { $m.Matches[0].Groups[1].Value.Trim() } else { '' }
}
if (-not $Native) { $Native = Join-Path (Split-Path $root) 'codol-qa-server' }
if (-not $C1Install) { $C1Install = IniValue 'c1_install' }
if (-not $C1Install) { $C1Install = $env:R1MOD_C1_INSTALL }
if (-not $QaGame) { $QaGame = IniValue 'game_dir' }
if (-not $Backend) { $Backend = IniValue 'backend_dir' }
if (-not $Backend) { $Backend = "$root\backend" }
if (-not $C1Install -or -not $QaGame) {
    'set -C1Install (or c1_install in r1-mod.ini) and -QaGame (or game_dir in r1-mod.ini)'
    exit 1
}
$data = "$root\data"
$nat=$Native.TrimEnd('\')
$exe="$nat\bin\codol_dedrun.exe"
if ($Build) {
    New-Item -ItemType Directory -Force "$nat\bin\rollback" | Out-Null
    $backup = "$nat\bin\rollback\codol_dedrun_$(Get-Date -Format 'yyyyMMdd_HHmmss').exe"
    Copy-Item $exe $backup
}
Get-Process codol_dedrun -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$nat\*" } | Stop-Process -Force
if ($Build) {
    Start-Sleep 2
    powershell -ExecutionPolicy Bypass -File "$nat\tools\BUILD-CODOL.ps1" -Jobs 8 2>&1 | Select-String -Pattern ' error|undefined reference' | ForEach-Object Line
    if (-not (Test-Path $exe)) { Copy-Item $backup $exe; 'link failed: previous server restored' } else { 'linked' }
}
$sh1x="$C1Install\CODOL_Server\dedicated\bin"; $install="$C1Install\CODOL_Client"
$state="$Backend\state"; $scripts="$sh1x\home\codol_rawfiles"
Remove-Item "$state\sh1x_home\codol_sessions.txt" -ErrorAction SilentlyContinue
Set-Location $sh1x
$a=@('+set','codol_qaGamestateProbe','1','+set','codol_qaSnapshotProbe','1','+set','codol_qaUsermoveProbe','1',
'+set','codol_qaTypesPath',"$state\qa_cs_types.bin",'+set','codol_qaConstChecksum','3852334052',
'+set','codol_qaDumpSnapshots',"$root\build\qa_snapdump.txt",'+set','codol_qaWeaponKeysPath',"$data\qa_client_weapon_keys.tsv",'+set','codol_pushSecureProfile','0','+set','codol_qaNcsPath',"$data\qa_ncs.tsv",'+set','codol_qaAnimsPath',"$data\qa_player_anims.tsv",'+set','codol_qaGunBasesPath',"$data\qa_gun_bases.tsv",'+set','codol_qaPartsPath',"$data\qa_parts.tsv",'+set','codol_qaReplicatedPath',"$data\qa_replicated_dvars.tsv",'+set','codol_qaEntityTypes','1','+set','codol_qaWeaponTimesPath',"$data\qa_weapon_times.tsv",'+set','codol_qaWeaponPartsPath',"$data\qa_weapon_parts.tsv",'+set','codol_qaWeaponCamosPath',"$data\qa_weapon_camos.tsv",'+set','codol_qaWeaponDefaultsPath',"$data\qa_weapon_defaults.tsv",'+set','codol_qaHud','1','+set','codol_scriptErrorsFatal','0',
'+set','codol_dtlsQa','1','+set','rcon_password',$RconPassword,'+set','dedicated','1','+set','fs_basepath',$install,'+set','fs_homepath',"$state\sh1x_home",
'+set','codol_zonePath',"$install\client_shipRetail\chinese",'+set','codol_clientExe',"$install\c1_keys.bin",
'+set','codol_qaZonePath',"$QaGame\client_shipRetail\chinese",
'+set','net_enabled','1','+set','net_ip','127.0.0.1','+set','net_port','28960','+set','sv_master1','127.0.0.1:20810','+set','logfile','2','+set','developer','1','+set','sv_fps','60',
'+set','codol_scriptPath',$scripts,'+set','codol_scriptOverlay',$scripts,'+set','codol_scriptNativeOverlay',$scripts,
'+set','codol_securityKeyPath',"$state\securitykey.bin",'+set','codol_admissionPath',"$state\game_admissions.txt",'+set','codol_admissionRequired','0','+set','codol_profilePath',"$state\profiles",
'+set','codol_zoneType','mp','+set','codol_sessionMap',$Map,'+set','g_gametype',$GameType,'+set','scr_codol_bots',"$Bots",'+set','codol_qaComposeWeapons','all','+set','codol_qaWeaponParts','5:3048','+set','codol_qaDefaultArms','fja_redsnake_ss_f_vmchar','+set','codol_qaAppearance','"1 0 0 1 1 71 54 1 0 0 0 0 0 0"','+set','scr_dm_timelimit','0','+set','scr_dm_scorelimit','0','+set','scr_war_timelimit','0','+set','scr_war_scorelimit','0',
'+set','scr_game_playerwaittime','0','+set','scr_game_matchstarttime','0','+set','codol_iw4SpawnRaise',$(if ($Iw4SpawnRaise) { '1' } else { '0' }),
'+set','codol_qaClassLayoutPath',"$data\qa_weapon_classes.tsv",'+set','codol_qaMarketplacePath',"$data\tables\mp_coMarketplaceItems.csv",'+set','codol_qaSplashTablePath',"$data\tables\mp_splashTable.csv",'+set','codol_qaOperatorsPath',"$data\qa_operators.tsv",
'+map',$Map)
Start-Process $exe -ArgumentList $a -WorkingDirectory $sh1x -WindowStyle Hidden -RedirectStandardOutput "$root\build\native.log" -RedirectStandardError "$root\build\native.err"
