param([string]$Native = '', [string]$C1Install = '')
# data\iw4_quick_xanims.bin: IW4's quick drop/raise clips (viewmodel_*_putaway_quick, *_pullout_quick) from your
# CoD Online 1.1.1.13 zones, for bg_weaponSwapStyle 1. The QA 3.3.3.3 zones do not carry these clips; the 1.1.1.13 ones
# animate the same bones as QA's own clips. r1-server's tools\codol_xanim_export.exe writes the bundle (built here by
# its tools\build_codol_xanim_export.ps1 if missing); the client builds the clips from it at start
# (src\client\component\weapon_anims.c). The bundle is also copied next to the Release DLL.
#   tools\data\make_quick_xanims.ps1 [-Native <r1-server checkout>] [-C1Install <1.1.1.13 install>]
# -Native defaults to r1-server next to this repository, -C1Install to c1_install in r1-mod.ini or $env:R1MOD_C1_INSTALL.
$root = Split-Path (Split-Path $PSScriptRoot)
$ini = "$root\build\bin\Win32\Release\r1-mod.ini"
function IniValue([string]$key) {
    if (-not (Test-Path $ini)) { return '' }
    $m = Select-String -Path $ini -Pattern "^$key=(.+)$" | Select-Object -First 1
    if ($m) { $m.Matches[0].Groups[1].Value.Trim() } else { '' }
}
if (-not $Native) { $Native = Join-Path (Split-Path $root) 'r1-server' }
if (-not $C1Install) { $C1Install = IniValue 'c1_install' }
if (-not $C1Install) { $C1Install = $env:R1MOD_C1_INSTALL }
if (-not $C1Install) { 'set -C1Install (or c1_install in r1-mod.ini)'; exit 1 }
$exe = "$Native\obj\codol_xanim_export.exe"
if (-not (Test-Path $exe)) {
    powershell -ExecutionPolicy Bypass -File "$Native\tools\build_codol_xanim_export.ps1"
    if (-not (Test-Path $exe)) { "could not build $exe"; exit 1 }
}
$zones = "$C1Install\CODOL_Client\client_shipRetail\chinese"
$keys = "$C1Install\CODOL_Client\codoMP_client_shipRetail.exe"
# names: every view-model quick clip the 1.1.1.13 zones list (r1-server docs\zone_assets\ALL_xanim.txt)
$list = "$env:TEMP\r1-mod-quick-xanims.txt"
$listing = "$Native\docs\zone_assets\ALL_xanim.txt"
if (Test-Path $listing) {
    Get-Content $listing | ForEach-Object { ($_ -split "`t")[0] } | Where-Object { $_ -match '^viewmodel_.*_quick$' } |
        Sort-Object -Unique | Set-Content $list -Encoding ascii
} else {
    "no ${listing}: give the clip names in $list yourself (one per line)"; exit 1
}
New-Item -ItemType Directory -Force "$root\data" | Out-Null
& $exe $keys $list "$root\data\iw4_quick_xanims.bin" "$zones\common_gametype_mp.ff" "$zones\common_mp.ff" 2>$null |
    Select-Object -Last 1
$dll = "$root\build\bin\Win32\Release"
if ((Test-Path "$root\data\iw4_quick_xanims.bin") -and (Test-Path $dll)) {
    Copy-Item "$root\data\iw4_quick_xanims.bin" $dll -Force
    "copied to $dll"
}
