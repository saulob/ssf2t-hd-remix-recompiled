# tools\worker.ps1 against stand-in wrangler and npx commands: the configuration it checks, the folder and arguments it
# runs Wrangler with, -DryRun, exit codes and its messages. The script is copied into a temporary tree beside a fake
# server\ssf2t-lobby, and PATH holds only the stand-ins, so no real Wrangler, npm, network or Worker is ever reached.
[CmdletBinding()]
param()

$root = Split-Path -Parent $PSScriptRoot
$script:checks = 0
$script:failures = 0
function Check([bool]$Passed, [string]$Name) {
    $script:checks++
    if (-not $Passed) {
        $script:failures++
        Write-Host "FAIL: $Name" -ForegroundColor Red
    }
}

if ($PSVersionTable.PSEdition -eq 'Core' -and -not $IsWindows) {
    Write-Host 'skipped: the stand-in commands are Windows .cmd files'
    Write-Host 'worker script tests passed (0 checks)'
    exit 0
}

$shell = (Get-Process -Id $PID).Path
$work = Join-Path ([IO.Path]::GetTempPath()) ('ssf2t-worker-script-' + [guid]::NewGuid().ToString('N'))
$binding = "[[durable_objects.bindings]]`nname = `"LOBBY`"`nclass_name = `"SSF2TLobby`"`n"
$goodConfig = "name = `"ssf2t-lobby`"`nmain = `"src/worker.js`"`n$binding"

function Reset-Tree([AllowNull()][object]$Config = $goodConfig, [bool]$Entry = $true, [string[]]$Tools = @('wrangler')) {
    $scenario = Join-Path $work ('scenario-' + [guid]::NewGuid().ToString('N'))
    $script:repo = Join-Path $scenario 'repo'
    $script:lobby = Join-Path $repo 'server\ssf2t-lobby'
    $script:bin = Join-Path $scenario 'bin'
    $script:calls = Join-Path $scenario 'calls.txt'
    New-Item -ItemType Directory -Force -Path (Join-Path $repo 'tools'), (Join-Path $lobby 'src'), $bin | Out-Null
    Copy-Item -LiteralPath (Join-Path $root 'tools\worker.ps1') -Destination (Join-Path $repo 'tools\worker.ps1')
    if ($null -ne $Config) { Set-Content -LiteralPath (Join-Path $lobby 'wrangler.toml') -Value $Config -NoNewline }
    if ($Entry) { Set-Content -LiteralPath (Join-Path $lobby 'src\worker.js') -Value 'export default {};' }
    # Each stand-in writes its name, its folder and its arguments, and exits with SSF2T_FAKE_EXIT.
    foreach ($tool in $Tools) {
        Set-Content -LiteralPath (Join-Path $bin "$tool.cmd") -Value "@echo $tool^|%CD%^|%*>>`"$calls`"`r`n@exit /b %SSF2T_FAKE_EXIT%`r`n"
    }
}

function Invoke-Worker([string[]]$Arguments = @(), [int]$FakeExit = 0) {
    $system = [Environment]::GetFolderPath('System')
    $saved = @{ PATH = $env:PATH; SSF2T_FAKE_EXIT = $env:SSF2T_FAKE_EXIT }
    $env:PATH = "$bin;$system"
    $env:SSF2T_FAKE_EXIT = "$FakeExit"
    try {
        $out = & $shell -NoProfile -NonInteractive -ExecutionPolicy Bypass -File (Join-Path $repo 'tools\worker.ps1') @Arguments 2>&1 | Out-String
        $code = $LASTEXITCODE
    } finally {
        $env:PATH = $saved.PATH
        $env:SSF2T_FAKE_EXIT = $saved.SSF2T_FAKE_EXIT
    }
    $recorded = @(if (Test-Path -LiteralPath $calls) { Get-Content -LiteralPath $calls | ForEach-Object { $_.TrimEnd() } })
    # Windows PowerShell wraps the error text it relays from the child; one line reads the same under both.
    return [pscustomobject]@{ Code = $code; Output = ($out -replace '\s+', ' '); Calls = $recorded }
}

try {
    Reset-Tree
    $deploy = Invoke-Worker
    Check ($deploy.Code -eq 0) "a deploy that succeeds exits 0 (got $($deploy.Code): $($deploy.Output))"
    Check ($deploy.Calls.Count -eq 1) 'the installed wrangler runs once'
    Check ($deploy.Calls[0] -eq "wrangler|$lobby|deploy") "it runs in server\ssf2t-lobby with exactly deploy (got $($deploy.Calls[0]))"
    Check ($deploy.Output -match 'Worker deployed\.') 'it says the Worker was deployed'

    Reset-Tree
    $dry = Invoke-Worker @('-DryRun')
    Check ($dry.Code -eq 0 -and $dry.Calls.Count -eq 1) 'a dry run runs wrangler once'
    Check ($dry.Calls[0] -eq "wrangler|$lobby|deploy --dry-run") "a dry run is deploy --dry-run (got $($dry.Calls[0]))"
    Check ($dry.Output -match 'dry run, nothing uploaded') 'a dry run says nothing was uploaded'

    Reset-Tree -Tools @('npx')
    $npx = Invoke-Worker @('-DryRun')
    Check ($npx.Code -eq 0 -and $npx.Calls.Count -eq 1) 'without wrangler on PATH npx stands in'
    Check ($npx.Calls[0] -eq "npx|$lobby|--no-install wrangler deploy --dry-run") "npx never installs Wrangler (got $($npx.Calls[0]))"

    Reset-Tree -Tools @()
    $none = Invoke-Worker
    Check ($none.Code -eq 1 -and $none.Calls.Count -eq 0) 'with neither wrangler nor npx nothing runs and the exit is 1'
    Check ($none.Output -match 'Wrangler was not found' -and $none.Output -match 'npm install -g wrangler') 'it says how to install Wrangler'

    Reset-Tree
    $failed = Invoke-Worker @() 7
    Check ($failed.Code -eq 7) "a failing wrangler's exit code is kept (got $($failed.Code))"
    Check ($failed.Output -match 'wrangler exited with code 7' -and $failed.Output -notmatch 'Worker deployed') 'a failed deploy is reported as failed'

    Reset-Tree -Config $null
    $missing = Invoke-Worker
    Check ($missing.Code -eq 1 -and $missing.Calls.Count -eq 0 -and $missing.Output -match 'the Wrangler configuration') "a missing wrangler.toml stops before Wrangler ($($missing.Output))"

    Reset-Tree -Config "name = `"another-worker`"`nmain = `"src/worker.js`"`n$binding"
    $other = Invoke-Worker
    Check ($other.Code -eq 1 -and $other.Calls.Count -eq 0 -and $other.Output -match 'does not name the ssf2t-lobby Worker') 'another Worker name is refused'

    Reset-Tree -Config "name = `"ssf2t-lobby`"`nmain = `"src/worker.js`"`n"
    $noClass = Invoke-Worker
    Check ($noClass.Code -eq 1 -and $noClass.Calls.Count -eq 0 -and $noClass.Output -match 'does not bind the SSF2TLobby class') 'a configuration without the data class is refused'

    Reset-Tree -Entry $false
    $noEntry = Invoke-Worker
    Check ($noEntry.Code -eq 1 -and $noEntry.Calls.Count -eq 0 -and $noEntry.Output -match 'the entry point named by wrangler.toml') 'a missing entry point stops before Wrangler'

    Reset-Tree -Config "name = `"ssf2t-lobby`"`n$binding" -Entry $false
    $noMain = Invoke-Worker @('-DryRun')
    Check ($noMain.Code -eq 0 -and $noMain.Calls.Count -eq 1) 'without main the configuration is left to Wrangler'

    $source = Get-Content -Raw -LiteralPath (Join-Path $root 'tools\worker.ps1')
    Check ($source -notmatch "'login'|secret put|DASHBOARD_TOKEN|npm install [^-]") 'worker.ps1 never logs in, sets no secret and installs nothing'
    Check ($source -match "'--no-install'") 'npx keeps --no-install'
    $real = Get-Content -Raw -LiteralPath (Join-Path $root 'server\ssf2t-lobby\wrangler.toml')
    Check ($real -match '(?m)^name = "ssf2t-lobby"' -and $real -match '(?m)^class_name = "SSF2TLobby"') 'the real configuration passes the same checks'
} finally {
    if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
}

if ($script:failures) {
    Write-Host "$script:failures of $script:checks worker script checks failed" -ForegroundColor Red
    exit 1
}
Write-Host "worker script tests passed ($script:checks checks)"
