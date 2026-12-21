# The command on Windows: a record opened, analyzed and drawn, and
# comtrader view serving the project (Winsock), as tests/view_serve.sh does
# elsewhere.
#     powershell -File windows.ps1 COMTRADER EXAMPLES_DIR
param([string]$ct, [string]$examples)
# (not Stop: a command's line on stderr would end the script in Windows PowerShell)
$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'
$failed = 0
function Check([bool]$ok, [string]$what, [string]$more = '') {
    if ($ok) { Write-Output "ok    $what" }
    else { Write-Output "FAIL  $what"; if ($more) { Write-Output "      $more" }; $script:failed++ }
}
# a command, its exit code and what it printed
function Run([string[]]$a) {
    $out = & $ct @a 2>&1 | Out-String
    return @{ code = $LASTEXITCODE; out = $out }
}

# in the directory ctest runs in: a long name (the temporary one can be RUNNER~1)
$tmp = Join-Path (Get-Location).Path ("ct-win-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $tmp | Out-Null
Push-Location $tmp
$server = $null
try {
    $sel = Join-Path $examples '1-comtrade\sel421_ag_fault'
    Copy-Item "$sel.cfg" rel.cfg
    Copy-Item "$sel.dat" rel.dat

    # ---- the command
    $r = Run @('version')
    Check ($r.code -eq 0 -and $r.out -match '^comtrader \d+\.\d+\.\d+(-dev)?( \([0-9a-f]{7}(-dirty)?\))?\r?\n' -and $r.out -match 'Renzo Fabian' -and $r.out -notmatch '[^\x00-\x7f]') 'version: the number, the commit, the author, ASCII only' $r.out
    $h = Run @('help', 'analyze')
    Check ($h.code -eq 0 -and $h.out -match '^comtrader analyze: ' -and $h.out -notmatch 'man comtrader') 'help analyze (and no man on Windows)' $h.out
    Check ((Run @('analyze', '--help')).out -eq $h.out) 'analyze --help is help analyze'
    Check ((Run @('init')).code -eq 0) 'init'
    $r = Run @('open', "$sel.cfg", '--as', 'sel')
    Check ($r.code -eq 0) "open by its full name ($sel.cfg)" $r.out
    $r = Run @('open', '.\rel.cfg')
    Check ($r.code -eq 0) 'open by a relative name (.\rel.cfg)' $r.out
    $r = Run @('analyze', 'sel', '--json')
    Check ($r.code -eq 0 -and $r.out -match '"type":"AG"') 'analyze: an AG fault' $r.out
    $r = Run @('select', 'rel', '-a', 'IAW,IBW,ICW')
    Check ($r.code -eq 0) 'select' $r.out
    $r = Run @('look', 'sel', '-o', 'look.png')
    Check ($r.code -eq 0 -and (Test-Path look.png) -and (Get-Item look.png).Length -gt 10000) 'look -o look.png' $r.out

    # ---- view: the page, the project's files, the refusals
    Set-Content -NoNewline -Encoding ascii page.html '<!DOCTYPE html><title>t</title>the page'
    $server = Start-Process -FilePath $ct -ArgumentList @('view', '--no-browser', '--json', '--port', '0', '--page', 'page.html') `
        -WorkingDirectory $tmp -RedirectStandardOutput out.txt -RedirectStandardError err.txt -PassThru -NoNewWindow
    $url = $null
    for ($k = 0; $k -lt 50 -and -not $url; $k++) {
        Start-Sleep -Milliseconds 100
        if (Test-Path out.txt) { $m = [regex]::Match((Get-Content -Raw out.txt) + '', '"url":"([^"]*)"'); if ($m.Success) { $url = $m.Groups[1].Value } }
    }
    Check ([bool]$url) 'view prints its address' ((Get-Content -Raw out.txt -ErrorAction SilentlyContinue) + (Get-Content -Raw err.txt -ErrorAction SilentlyContinue))
    if ($url) {
        $base = $url.Substring(0, $url.IndexOf('/?'))
        $key = $url.Substring($url.IndexOf('k=') + 2)
        Check ($base -like 'http://127.0.0.1:*') 'the address is this computer''s' $url
        function Get([string]$u) {
            try { $w = Invoke-WebRequest -UseBasicParsing -Uri $u -TimeoutSec 30; return @{ code = [int]$w.StatusCode; body = $w.Content } }
            catch { $resp = $_.Exception.Response; if ($resp) { return @{ code = [int]$resp.StatusCode; body = '' } }; return @{ code = 0; body = '' } }
        }
        Check ((Get "$base/").body -eq '<!DOCTYPE html><title>t</title>the page') 'the page'
        $man = (Get "$base/api/manifest?k=$key").body
        $root = (Get-Location).Path -replace '\\', '/'
        Check ($man -match '"paths":"windows"') 'manifest: Windows paths said' $man
        Check ($man.Contains("`"root`":`"$root`"")) "manifest: the project's directory ($root)" $man
        Check ($man.Contains("$root/.comtrader/session.json")) 'manifest: session.json' $man
        Check ($man.Contains("`"path`":`"$root/rel.cfg`"")) 'manifest: a record opened by a relative name' $man
        $dat = ((Join-Path $examples '1-comtrade\sel421_ag_fault.dat') -replace '\\', '/')
        Check ($man.Contains($dat)) 'manifest: the record''s .dat' $man
        # a file of the manifest, byte for byte
        $w = Invoke-WebRequest -UseBasicParsing -Uri ("$base/api/file?k=$key&path=" + [uri]::EscapeDataString($dat)) -OutFile got.dat -PassThru
        Check ((Get-FileHash got.dat).Hash -eq (Get-FileHash "$sel.dat").Hash) 'the record''s .dat, byte for byte'
        Check ((Get "$base/api/manifest").code -eq 403) 'no key: 403'
        Check ((Get "$base/api/file?k=$key&path=C:/Windows/win.ini").code -eq 404) 'a file outside the project: 404'
        Check ((Get "$base/nothing").code -eq 404) 'an unknown address: 404'
        # wait: answers when the project changes
        $stamp = [regex]::Match($man, '"stamp":"([0-9a-f]{16})"').Groups[1].Value
        $job = Start-Job -ScriptBlock { param($c, $d) Start-Sleep -Milliseconds 800; Set-Location $d; & $c select sel -a VAY | Out-Null } -ArgumentList $ct, (Get-Location).Path
        $now = (Get "$base/api/wait?k=$key&v=$stamp").body
        Wait-Job $job | Out-Null
        Check ($now -match '"stamp":"' -and -not ($now -match "`"stamp`":`"$stamp`"")) 'wait answers with a new stamp when the project changes' $now
        Check ((Get "$base/api/manifest?k=$key").body.Contains('VAY.f32')) 'the manifest has the channel selected meanwhile'
    }
} finally {
    if ($server -and -not $server.HasExited) { Stop-Process -Id $server.Id -Force }
    Pop-Location
    Start-Sleep -Milliseconds 300
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}
if ($failed -eq 0) { Write-Output 'all passed'; exit 0 }
Write-Output "$failed FAILED"
exit 1
