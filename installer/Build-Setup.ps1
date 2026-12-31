<#
Builds CrystalChroniclesPC-Setup.exe from this repository alone; nothing from the game is needed or used.

    ./Launcher/Prepare-PortableTools.ps1; ./Launcher/Prepare-Dependencies.ps1      # once: the pinned tools and libraries
    ./installer/Build-Setup.ps1

Needs the .NET 8 SDK and Python with numpy on the path (python -m pip install numpy). .github/workflows/installer.yml runs the same.
-Servers <file> puts another list of online servers into the setup than projects/ffcc/servers.txt.
#>
param([string]$Tools, [string]$Dependencies, [string]$Dotnet, [string]$Work, [string]$Out, [string]$Servers, [int]$Jobs = [Environment]::ProcessorCount)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
function Full([string]$given, [string]$usual) { [IO.Path]::GetFullPath($(if ($given) { [IO.Path]::Combine((Get-Location).Path, $given) } else { $usual })) }
$Tools = Full $Tools "$repo\Launcher\artifacts\portable-tools"
$Dependencies = Full $Dependencies "$repo\Launcher\artifacts\dependencies"
$Work = Full $Work "$repo\build-setup"
$Out = Full $Out "$repo\dist\CrystalChroniclesPC-Setup.exe"
if (-not $Dotnet) { $Dotnet = if ($env:DOTNET_ROOT) { $env:DOTNET_ROOT } else { Split-Path -Parent (Get-Command dotnet).Source } }
$env:PATH = "$Tools\llvm-mingw\bin;$Tools\CMake\bin;$Tools\Ninja;$Dotnet;$env:PATH"
function Run { $ErrorActionPreference = 'Continue'; $exe, $rest = $args; & $exe @rest; if ($LASTEXITCODE -ne 0) { throw "$exe failed ($LASTEXITCODE)" } }

$slash = { param($p) $p.Replace('\', '/') }
$bin = & $slash "$Tools\llvm-mingw\bin"
$flags = @('-G', 'Ninja', '-S', "$repo\runtime", '-B', "$Work\build", '-DCMAKE_BUILD_TYPE=Release', '-DFFCC_KIT=ON',
    "-DCMAKE_C_COMPILER=$bin/clang.exe", "-DCMAKE_CXX_COMPILER=$bin/clang++.exe", "-DCMAKE_RC_COMPILER=$bin/llvm-windres.exe",
    '-DCMAKE_CXX_FLAGS=-DRECOMP_PROJECT_FFCC=1', '-DMKW_BUILD_PRODUCTS=ON')
foreach ($d in Get-ChildItem -LiteralPath $Dependencies -Directory) {
    if ($d.Name -eq 'cppwinrt') { $flags += "-DMKW_CPPWINRT_INCLUDE_DIR=$(& $slash $d.FullName)" }
    elseif (-not $d.Name.StartsWith('.')) { $flags += "-DFETCHCONTENT_SOURCE_DIR_$($d.Name.ToUpperInvariant())=$(& $slash $d.FullName)" }
}
if (-not ($flags -match 'MKW_CPPWINRT')) {                      # else those of an installed Windows SDK
    $sdk = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\Include\*\cppwinrt" -Directory -ErrorAction SilentlyContinue | Sort-Object FullName | Select-Object -Last 1
    if ($sdk) { $flags += "-DMKW_CPPWINRT_INCLUDE_DIR=$(& $slash $sdk.FullName)" }
}
Run cmake @flags
$regions = @()
foreach ($r in 'usa', 'japan') {                                 # the same source with the addresses of the other discs
    Run python "$repo\scripts\ffcc\region_tree.py" $r "$Work\$r\tree"
    $theirs = $flags | ForEach-Object { if ($_ -eq "$repo\runtime") { "$Work\$r\tree\runtime" } elseif ($_ -eq "$Work\build") { "$Work\$r\build" }
        elseif ($_ -like '-DCMAKE_CXX_FLAGS=*') { "$_ -DFFCC_$($r.ToUpperInvariant())=1" } else { $_ } }
    Run cmake @theirs
    $regions += '--region', "$r=$Work\$r\tree,$Work\$r\build"
}
if (Test-Path -LiteralPath "$Work\kit") { Remove-Item -LiteralPath "$Work\kit" -Recurse -Force }
Run python "$PSScriptRoot\make_kit.py" "$Work\build" "$Work\kit" --toolchain "$Tools\llvm-mingw" --dotnet $Dotnet --jobs $Jobs @regions
$list = if ($Servers) { @('--servers', (Full $Servers '')) } else { @() }
Run python "$PSScriptRoot\make_setup.py" "$Work\kit" $Out @list
