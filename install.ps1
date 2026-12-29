# Comtrader built on this computer, from its source, and installed for this
# user: Windows, with g++ (MinGW-w64). It needs g++ 11 or newer and CMake
# 3.17 or newer. When this computer has none, it offers to download one that
# needs no installing and no administrator: WinLibs, g++ with CMake and Ninja
# in one zip, checked against the SHA-256 written below, unpacked where the
# build runs and deleted after it (the program built needs none of it).
#
#     powershell -ExecutionPolicy Bypass -File install.ps1      from a copy of the repository: builds that copy
#     irm https://raw.githubusercontent.com/renzo70/Comtrader/master/install.ps1 | iex
#                                                               downloads the source first
#
# Where it goes: %LOCALAPPDATA%\Programs\comtrader\bin\comtrader.exe, added
# to this user's PATH ($env:COMTRADER_PREFIX = DIR for DIR\bin).
# Which source, when it downloads it: master ($env:COMTRADER_REF = a branch or a tag).
# -Test runs the tests (ctest) before installing; -Yes downloads what is missing without asking;
# -Portable builds with the downloaded g++ even when this computer has one.
# ($env:COMTRADER_YES = 1 is -Yes, for irm ... | iex, which takes no switches.)
param([switch]$Test, [switch]$Yes, [switch]$Portable)
if ($env:COMTRADER_YES -eq '1') { $Yes = $true }
# (not Stop: a compiler's line on stderr would end the script in Windows
# PowerShell; each step is checked instead)
$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'

$repo = 'https://github.com/renzo70/Comtrader'
$ref = if ($env:COMTRADER_REF) { $env:COMTRADER_REF } else { 'master' }
$prefix = if ($env:COMTRADER_PREFIX) { $env:COMTRADER_PREFIX } else { Join-Path $env:LOCALAPPDATA 'Programs\comtrader' }

# The g++ downloaded when this computer has none: this zip and no other (its
# SHA-256, from WinLibs' release, checked here against the zip downloaded).
$winlibs = @{
    Url    = 'https://github.com/brechtsanders/winlibs_mingw/releases/download/16.2.0posix-14.0.0-ucrt-r2/winlibs-x86_64-posix-seh-gcc-16.2.0-mingw-w64ucrt-14.0.0-r2.zip'
    Sha256 = 'd5dbafc4a170e762ca6143151ec918fb9e2c72736fb14cd704abebc6bdd5276a'
    What   = 'g++ 16.2 with CMake 4.4 and Ninja (WinLibs, a 274 MB zip)'
}

# (throw, not exit: run as irm ... | iex, exit would close the terminal)
function Fail([string]$why) { throw "install.ps1: $why" }
function Have([string]$name) { [bool](Get-Command $name -ErrorAction SilentlyContinue) }
# a g++ that takes C++20 (said now, not after a minute of building)
function Cxx20 {
    if (-not (Have 'g++')) { return $false }
    $probe = Join-Path $work 't.cpp'
    Set-Content -Encoding ascii $probe "#include <span>`n#include <bit>`nint main() { int a[2] = {1, 2}; std::span<int> s(a); return std::popcount(unsigned(s[0])) - 1; }`n"
    & g++ -std=c++20 $probe -o (Join-Path $work 't.exe') 2>$null | Out-Null
    return ($LASTEXITCODE -eq 0)
}
# CMake 3.17 or newer
function CMakeOk {
    if (-not (Have 'cmake')) { return $false }
    $v = [regex]::Match((cmake --version | Select-Object -First 1), '(\d+)\.(\d+)')
    return ([int]$v.Groups[1].Value -gt 3 -or ([int]$v.Groups[1].Value -eq 3 -and [int]$v.Groups[2].Value -ge 17))
}
# WinLibs, downloaded and unpacked here, first in this script's PATH only
function Get-WinLibs([string]$why) {
    if (-not $Yes) {
        $a = Read-Host "$why. Download $($winlibs.What), for this build only, no administrator needed? [Y/n]"
        if ($a -and $a -notmatch '^[yY]') { Fail 'g++ 11 or newer and CMake 3.17 or newer are needed: install them, or run this again and let it download them.' }
    }
    Write-Host "downloading $($winlibs.What)"
    $zip = Join-Path $work 'winlibs.zip'
    try { Invoke-WebRequest -UseBasicParsing -Uri $winlibs.Url -OutFile $zip -ErrorAction Stop }
    catch { Fail "cannot download $($winlibs.Url)" }
    $got = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLower()
    if ($got -ne $winlibs.Sha256) { Fail "the zip downloaded is not the one expected (its SHA-256 is $got, not $($winlibs.Sha256)): not used" }
    Write-Host 'unpacking it'
    $tc = Join-Path $work 'tc'
    New-Item -ItemType Directory $tc | Out-Null
    # Windows' own tar (10 and later) unpacks a zip in seconds; Expand-Archive takes minutes
    $tar = Join-Path $env:SystemRoot 'System32\tar.exe'
    if (Test-Path $tar) { & $tar -xf $zip -C $tc; $ok = ($LASTEXITCODE -eq 0) }
    else { try { Expand-Archive $zip -DestinationPath $tc -ErrorAction Stop; $ok = $true } catch { $ok = $false } }
    if (-not $ok) { Fail 'cannot unpack the zip' }
    Remove-Item -Force $zip
    $env:Path = (Join-Path $tc 'mingw64\bin') + ';' + $env:Path
    if (-not (Cxx20)) { Fail "the downloaded g++ does not compile C++20 here" }
    if (-not (CMakeOk)) { Fail "the downloaded CMake does not run here" }
}

$work = Join-Path ([IO.Path]::GetTempPath()) ('comtrader-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory $work | Out-Null
try {
    # ---- what building needs: this computer's, or downloaded
    $why = if ($Portable) { 'Asked for (-Portable)' }
           elseif (-not (Have 'g++')) { 'There is no g++ here' }
           elseif (-not (Cxx20)) { 'This g++ does not compile C++20 (g++ 11 or newer is needed)' }
           elseif (-not (Have 'cmake')) { 'There is no CMake here' }
           elseif (-not (CMakeOk)) { 'This CMake is older than 3.17' }
           else { $null }
    if ($why) { Get-WinLibs $why }
    Write-Host ("with " + ((g++ --version | Select-Object -First 1)) + ', ' + ((cmake --version | Select-Object -First 1)))

    # ---- the source: this copy, or downloaded
    $here = if ($PSCommandPath) { Split-Path -Parent $PSCommandPath } else { $null }
    if ($here -and (Test-Path (Join-Path $here 'CMakeLists.txt')) -and (Test-Path (Join-Path $here 'Comtrader'))) {
        $src = $here
        Write-Host "building the source in $src"
    } else {
        Write-Host "downloading the source ($repo, $ref)"
        $zip = Join-Path $work 'source.zip'
        try { Invoke-WebRequest -UseBasicParsing -Uri "$repo/archive/$ref.zip" -OutFile $zip -ErrorAction Stop }
        catch { Fail "cannot download $repo/archive/$ref.zip" }
        try { Expand-Archive $zip -DestinationPath (Join-Path $work 'source') -ErrorAction Stop }
        catch { Fail "cannot unpack the source: $($_.Exception.Message)" }
        $src = (Get-ChildItem (Join-Path $work 'source') -Directory | Select-Object -First 1).FullName
        if (-not $src -or -not (Test-Path (Join-Path $src 'CMakeLists.txt'))) { Fail 'the download holds no source' }
    }

    # ---- build, test, install
    $build = Join-Path $work 'build'
    $gen = if (Have 'ninja') { 'Ninja' } else { 'MinGW Makefiles' }
    $jobs = [Environment]::ProcessorCount
    Write-Host "building with g++ ($gen, $jobs at a time): a minute or two"
    $env:CXX = 'g++'
    cmake -S $src -B $build -G $gen -DCMAKE_BUILD_TYPE=Release *> (Join-Path $work 'configure.log')
    if ($LASTEXITCODE -ne 0) { Get-Content (Join-Path $work 'configure.log'); Fail 'CMake could not configure the build (above)' }
    cmake --build $build -j $jobs *> (Join-Path $work 'build.log')
    if ($LASTEXITCODE -ne 0) { Get-Content (Join-Path $work 'build.log') -Tail 40; Fail 'the build failed (above)' }
    if ($Test) {
        Write-Host 'testing'
        ctest --test-dir $build --output-on-failure
        if ($LASTEXITCODE -ne 0) { Fail 'a test failed (above): nothing installed' }
    }
    cmake --install $build --prefix $prefix | Out-Null
    $bin = Join-Path $prefix 'bin'
    $exe = Join-Path $bin 'comtrader.exe'
    if (-not (Test-Path $exe)) { Fail "nothing was installed in $bin (a source older than its install rule?)" }
    Write-Host "installed: $exe"
    # (all of its output read: a pipe cut after one line leaves its exit code to chance)
    $said = @(& $exe help)
    if ($LASTEXITCODE -ne 0) { Fail "$exe does not run" }
    Write-Host $said[0]

    # ---- this user's PATH
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    if (-not (($userPath -split ';') -contains $bin)) {
        [Environment]::SetEnvironmentVariable('Path', ($(if ($userPath) { $userPath + ';' } else { '' }) + $bin), 'User')
        Write-Host "$bin added to your PATH: open a new terminal, then try: comtrader help"
    } else {
        Write-Host 'try: comtrader help'
    }
} finally {
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
