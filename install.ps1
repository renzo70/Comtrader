# Comtrader built on this computer, from its source, and installed for this
# user: Windows, with g++ (MinGW-w64). It needs g++ 11 or newer and CMake
# 3.17 or newer; when they are missing it offers to install them with winget
# (WinLibs, a g++ for Windows, and Kitware's CMake), and asks first.
#
#     powershell -ExecutionPolicy Bypass -File install.ps1      from a copy of the repository: builds that copy
#     irm https://raw.githubusercontent.com/renzo70/Comtrader/master/install.ps1 | iex
#                                                               downloads the source first
#
# Where it goes: %LOCALAPPDATA%\Programs\comtrader\bin\comtrader.exe, added
# to this user's PATH ($env:COMTRADER_PREFIX = DIR for DIR\bin).
# Which source, when it downloads it: master ($env:COMTRADER_REF = a branch or a tag).
# -Test runs the tests (ctest) before installing; -Yes installs what is missing without asking.
param([switch]$Test, [switch]$Yes)
# (not Stop: a compiler's line on stderr would end the script in Windows
# PowerShell; each step is checked instead)
$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'

$repo = 'https://github.com/renzo70/Comtrader'
$ref = if ($env:COMTRADER_REF) { $env:COMTRADER_REF } else { 'master' }
$prefix = if ($env:COMTRADER_PREFIX) { $env:COMTRADER_PREFIX } else { Join-Path $env:LOCALAPPDATA 'Programs\comtrader' }

# (throw, not exit: run as irm ... | iex, exit would close the terminal)
function Fail([string]$why) { throw "install.ps1: $why" }
function Have([string]$name) { [bool](Get-Command $name -ErrorAction SilentlyContinue) }
# the PATH as Windows has it now (a program just installed is in it)
function Refresh-Path {
    $env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
}
function Offer([string]$what, [string]$id) {
    if (-not (Have 'winget')) {
        Fail "$what is not here, and neither is winget to install it. Install $what (winget id $id), then run this again."
    }
    if (-not $Yes) {
        $a = Read-Host "$what is not here. Install it with winget ($id)? [Y/n]"
        if ($a -and $a -notmatch '^[yY]') { Fail "$what is needed: install it, then run this again." }
    }
    winget install --id $id -e --accept-source-agreements --accept-package-agreements
    if ($LASTEXITCODE -ne 0) { Fail "winget could not install $id" }
    Refresh-Path
}

# ---- what building needs
if (-not (Have 'g++')) {
    Offer 'g++ (MinGW-w64)' 'BrechtSanders.WinLibs.POSIX.UCRT'
    if (-not (Have 'g++')) { Fail 'g++ was installed but is not in the PATH yet: open a new terminal and run this again.' }
}
if (-not (Have 'cmake')) {
    Offer 'CMake' 'Kitware.CMake'
    if (-not (Have 'cmake')) { Fail 'CMake was installed but is not in the PATH yet: open a new terminal and run this again.' }
}
$v = [regex]::Match((cmake --version | Select-Object -First 1), '(\d+)\.(\d+)')
if ([int]$v.Groups[1].Value -lt 3 -or ([int]$v.Groups[1].Value -eq 3 -and [int]$v.Groups[2].Value -lt 17)) {
    Fail "CMake $($v.Value) is too old: 3.17 or newer is needed (winget upgrade Kitware.CMake)."
}

$work = Join-Path ([IO.Path]::GetTempPath()) ('comtrader-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $work | Out-Null
try {
    # a g++ that takes C++20 (said now, not after a minute of building)
    $probe = Join-Path $work 't.cpp'
    Set-Content -Encoding ascii $probe "#include <span>`n#include <bit>`nint main() { int a[2] = {1, 2}; std::span<int> s(a); return std::popcount(unsigned(s[0])) - 1; }`n"
    & g++ -std=c++20 $probe -o (Join-Path $work 't.exe') 2>$null
    if ($LASTEXITCODE -ne 0) { Fail 'this g++ does not compile C++20: g++ 11 or newer is needed (winget install BrechtSanders.WinLibs.POSIX.UCRT).' }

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
    & $exe help | Select-Object -First 1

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
