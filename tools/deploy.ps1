<#
    Copies a finished build into the game folder the launcher runs from (build.bat deploy).

    The launcher injects the r1-mod.dll next to its own r1-mod.exe, and the game is started from its own folder
    (D:\CODOL_v3.19.26.22\r1-mod.exe), so a build in build\bin\Win32\Release\ does nothing until it is copied there.
    This copies r1-mod.dll, r1-mod.exe, r1-mod-steam.exe and r1-iips.dll. r1-mod.ini, the log and the data files r1-mod writes
    next to the DLL stay as they are.

    Target: -Target, else game_dir_319 in build\bin\Win32\Release\r1-mod.ini.
    Each file that changes is backed up first as <name>.bak-deploy-<yyyyMMdd-HHmmss>; the newest 5 of those are
    kept per file. When the game holds the DLL (it is running), nothing is copied and the script fails.
#>
param(
    [string] $Target = '',
    [string] $Config = 'Release'
)
$ErrorActionPreference = 'Stop'
function Fail([string] $why) { Write-Host "deploy: $why" -ForegroundColor Red; exit 1 }
$repo = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $repo "build\bin\Win32\$Config"
$files = 'r1-mod.dll', 'r1-mod.exe', 'r1-mod-steam.exe', 'r1-iips.dll'

if (-not $Target) {
    $ini = Join-Path $bin 'r1-mod.ini'
    if (Test-Path $ini) {
        $line = Select-String -Path $ini -Pattern '^\s*game_dir_319\s*=\s*(.+?)\s*$' | Select-Object -First 1
        if ($line) { $Target = $line.Matches[0].Groups[1].Value }
    }
}
if (-not $Target) { Fail "no target: pass a folder (build.bat deploy <folder>) or set game_dir_319 in $bin\r1-mod.ini" }
if (-not (Test-Path $Target -PathType Container)) { Fail "target folder not found: $Target" }

foreach ($f in $files) {
    if (-not (Test-Path (Join-Path $bin $f))) { Fail "not built: $bin\$f" }
}

# the game holds r1-mod.dll while it runs; check before touching anything
$dll = Join-Path $Target 'r1-mod.dll'
if (Test-Path $dll) {
    try { $s = [IO.File]::Open($dll, 'Open', 'ReadWrite', 'None'); $s.Close() }
    catch { Fail "the game is running (r1-mod.dll in $Target is in use); close it and run build.bat deploy again" }
}

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$copied = 0
foreach ($f in $files) {
    $src = Join-Path $bin $f
    $dst = Join-Path $Target $f
    if ((Test-Path $dst) -and ((Get-FileHash $src).Hash -eq (Get-FileHash $dst).Hash)) {
        Write-Host "  $f unchanged"
        continue
    }
    if (Test-Path $dst) {
        Copy-Item $dst "$dst.bak-deploy-$stamp"
        Get-ChildItem $Target -Filter "$f.bak-deploy-*" | Sort-Object Name -Descending | Select-Object -Skip 5 |
            Remove-Item
    }
    Copy-Item $src $dst -Force
    Write-Host ("  {0} -> {1} ({2:N0} bytes)" -f $f, $Target, (Get-Item $dst).Length)
    $copied++
}
Write-Host "deployed $copied file(s) to $Target"
