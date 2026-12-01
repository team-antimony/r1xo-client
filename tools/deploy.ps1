<#
    Copies a finished build into a folder a launcher runs from (build.bat deploy).

    Not needed for the usual setup: the launcher stages copies of its DLLs in %LOCALAPPDATA%\r1-mod\run\ and injects
    those, so r1-mod.exe can run from build\bin\Win32\Release\ with game_dir_319 pointing at the install, and no DLL
    is put in the game folder. Use this only for a launcher that lives in another folder (stage_dll=0 loads the DLLs
    next to the exe).
    This copies r1-mod.dll, r1-mod.exe, r1-iips.dll and the launcher skins folder. r1-mod.ini, the log and the data files r1-mod writes
    next to the DLL stay as they are.

    Target: -Target, else game_dir_319 in build\bin\Win32\Release\r1-mod.ini.
    Each file that changes is backed up first as <name>.bak-deploy-<yyyyMMdd-HHmmss>; the newest 2 of those are
    kept per file. When a game holds the DLL (it is running), nothing is copied and the script fails.
#>
param(
    [string] $Target = '',
    [string] $Config = 'Release'
)
$ErrorActionPreference = 'Stop'
function Fail([string] $why) { Write-Host "deploy: $why" -ForegroundColor Red; exit 1 }
$repo = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $repo "build\bin\Win32\$Config"
$files = 'r1-mod.dll', 'r1-mod.exe', 'r1-iips.dll'

if (-not $Target) {
    $ini = Join-Path $bin 'r1-mod.ini'
    if (Test-Path $ini) {
        $line = Select-String -Path $ini -Pattern '^\s*game_dir_319\s*=\s*(.+?)\s*$' | Select-Object -First 1
        if ($line) { $Target = $line.Matches[0].Groups[1].Value }
        # a relative path in the ini is relative to the ini's folder
        if ($Target -and -not [IO.Path]::IsPathRooted($Target)) {
            $Target = [IO.Path]::GetFullPath((Join-Path $bin $Target))
        }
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
        Get-ChildItem $Target -Filter "$f.bak-deploy-*" | Sort-Object Name -Descending | Select-Object -Skip 2 |
            Remove-Item
    }
    Copy-Item $src $dst -Force
    Write-Host ("  {0} -> {1} ({2:N0} bytes)" -f $f, $Target, (Get-Item $dst).Length)
    $copied++
}
# the launcher skins (loose BMPs + CREDITS.md beside r1-mod.exe); fall back to assets\launcher if missing in bin
$skinSrc = Join-Path $bin "skins"
if (-not (Test-Path $skinSrc)) { $skinSrc = Join-Path $repo "assets\launcher" }
if (Test-Path $skinSrc) {
    foreach ($f in Get-ChildItem $skinSrc -Recurse -File) {
        $rel = $f.FullName.Substring($skinSrc.Length).TrimStart("\")
        $dst = Join-Path (Join-Path $Target "skins") $rel
        if ((Test-Path $dst) -and ((Get-FileHash $f.FullName).Hash -eq (Get-FileHash $dst).Hash)) { continue }
        New-Item -ItemType Directory -Force (Split-Path $dst) | Out-Null
        Copy-Item $f.FullName $dst -Force
        Write-Host "  skins\$rel -> $Target"
        $copied++
    }
}
# optional controller rumble curves (tools\data\gen_rumble319.py makes them from an Atlas dump); only if present
$rum = Join-Path $repo 'data\319\rumble319.tsv'
$rumDst = Join-Path $Target 'r1-mod_rumble319.tsv'
if ((Test-Path $rum) -and (-not (Test-Path $rumDst) -or (Get-FileHash $rum).Hash -ne (Get-FileHash $rumDst).Hash)) {
    Copy-Item $rum $rumDst -Force
    Write-Host "  r1-mod_rumble319.tsv -> $Target"
    $copied++
}
Write-Host "deployed $copied file(s) to $Target"
