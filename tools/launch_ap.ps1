param([switch]$UseSteamInstall, [int]$RestartProcessId, [long]$RestartCreated,
      [switch]$RestartFromDesktop, [switch]$TransferPassword)

$ErrorActionPreference = 'Stop'

function Get-APGameExecutable([string]$LauncherDirectory, [switch]$UseSteamInstall) {
    if ($UseSteamInstall) {
        foreach ($registry in @('HKLM:\SOFTWARE', 'HKLM:\SOFTWARE\WOW6432Node')) {
            $key = "$registry\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 2395210"
            $install = Get-ItemPropertyValue -LiteralPath $key -Name InstallLocation -ErrorAction SilentlyContinue
            if ($install) {
                $game = Get-Item -LiteralPath (Join-Path $install 'Base\Binaries\Win64\THPS12.exe') -ErrorAction SilentlyContinue
                if ($game -and -not $game.PSIsContainer) { return $game.FullName }
            }
        }
        throw 'Steam did not report a THPS1+2 install for the local review launcher.'
    }

    $game = Get-Item -LiteralPath (Join-Path $LauncherDirectory 'THPS12.exe') -ErrorAction SilentlyContinue
    if ($game -and -not $game.PSIsContainer) { return $game.FullName }
    throw "THPS12.exe was not found in $LauncherDirectory. Run Launch Archipelago.cmd from the installed game folder."
}

function Get-APSteamExecutable {
    $steamExe = Get-ItemPropertyValue -LiteralPath 'HKCU:\Software\Valve\Steam' -Name SteamExe -ErrorAction SilentlyContinue
    if ($steamExe -and (Test-Path -LiteralPath $steamExe -PathType Leaf)) {
        return (Get-Item -LiteralPath $steamExe).FullName
    }

    foreach ($key in @('HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam')) {
        $install = Get-ItemPropertyValue -LiteralPath $key -Name InstallPath -ErrorAction SilentlyContinue
        if ($install) {
            $steam = Get-Item -LiteralPath (Join-Path $install 'steam.exe') -ErrorAction SilentlyContinue
            if ($steam -and -not $steam.PSIsContainer) { return $steam.FullName }
        }
    }
    throw 'Steam was not found in the Windows registry. Open Steam or repair its installation and try again.'
}

function Get-APFileHash([string]$Path) {
    $taskStream = [IO.File]::OpenRead($Path)
    $taskAlgorithm = [Security.Cryptography.SHA256]::Create()
    try { return ([BitConverter]::ToString($taskAlgorithm.ComputeHash($taskStream))).Replace('-', '').ToLowerInvariant() }
    finally { $taskAlgorithm.Dispose(); $taskStream.Dispose() }
}

function Get-APStartupStatus($TaskGame, [string]$TraceFile, [datetime]$StartedUtc) {
    if (-not (Test-Path -LiteralPath $TraceFile) -or (Get-Item -LiteralPath $TraceFile).LastWriteTimeUtc -lt $StartedUtc) { return $null }
    try { $taskStatus = Get-Content -LiteralPath $TraceFile -Raw -Encoding UTF8 | ConvertFrom-Json }
    catch { return $null }
    if ($taskStatus.pid -ne $TaskGame.Id -or $taskStatus.phase -notin @('initializing', 'ready', 'failed')) { return $null }
    return $taskStatus
}

function Wait-APStartup($TaskGame, [string]$TraceFile, [datetime]$StartedUtc, [int]$TimeoutSeconds = 90) {
    $taskDeadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    $taskFailure = 'The AP client did not initialize within the startup timeout.'
    do {
        $TaskGame.Refresh()
        if ($TaskGame.HasExited) { throw 'THPS1+2 exited before AP initialized.' }
        $taskStatus = Get-APStartupStatus $TaskGame $TraceFile $StartedUtc
        if ($taskStatus -and $taskStatus.phase -eq 'ready') { return }
        if ($taskStatus -and $taskStatus.phase -eq 'failed') { $taskFailure = [string]$taskStatus.message; break }
        if ([DateTime]::UtcNow -ge $taskDeadline) { break }
        Start-Sleep -Milliseconds 100
    } while ($true)
    $taskWindowDeadline = [DateTime]::UtcNow.AddSeconds(10)
    while (-not $TaskGame.HasExited -and $TaskGame.MainWindowHandle -eq 0 -and [DateTime]::UtcNow -lt $taskWindowDeadline) {
        Start-Sleep -Milliseconds 100
        $TaskGame.Refresh()
    }
    if (-not $TaskGame.HasExited -and (-not $TaskGame.CloseMainWindow() -or -not $TaskGame.WaitForExit(10000))) {
        throw "AP startup failed: $taskFailure Close THPS1+2 manually. No process was force-killed."
    }
    throw "AP startup failed: $taskFailure THPS1+2 was closed normally."
}

function Wait-APGame([string]$GameExe, [datetime]$StartedUtc) {
    $taskDeadline = [DateTime]::UtcNow.AddSeconds(30)
    do {
        $taskGame = Get-Process -Name THPS12 -ErrorAction SilentlyContinue | Where-Object {
            $_.StartTime.ToUniversalTime() -ge $StartedUtc -and $_.Path -ieq $GameExe
        } | Select-Object -First 1
        if ($taskGame) { return $taskGame }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $taskDeadline)
    throw "Steam did not start $GameExe within 30 seconds."
}

if ($MyInvocation.InvocationName -eq '.') { return }
if ($RestartProcessId) {
    $taskHandoff = $null
    try {
        if (-not $RestartFromDesktop) {
            # let the desktop shell own the restart helper so Steam can finish tracking the game
            $taskShell = New-Object -ComObject Shell.Application
            $taskDesktopWindow = 0
            $taskDesktop = $taskShell.Windows().FindWindowSW(0, 0, 8, [ref]$taskDesktopWindow, 1)
            if (-not $taskDesktop) { throw 'The Windows desktop is unavailable for an automatic restart.' }
            $taskArguments = "-NoProfile -NonInteractive -WindowStyle Hidden -ExecutionPolicy Bypass -File `"$PSCommandPath`" -RestartProcessId $RestartProcessId -RestartCreated $RestartCreated -RestartFromDesktop"
            if ($TransferPassword) { $taskArguments += ' -TransferPassword' }
            $taskDesktop.Document.Application.ShellExecute((Join-Path $PSHOME 'powershell.exe'), $taskArguments,
                                                             $PSScriptRoot, 'open', 0)
            return
        }
        $taskGameExe = Get-APGameExecutable $PSScriptRoot
        $taskSteamExe = Get-APSteamExecutable
        $taskLaunchArguments = @('-applaunch', '2395210')
        if ($TransferPassword) {
            $taskToken = "$RestartProcessId-$RestartCreated"
            try {
                $taskHandoff = [IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting(
                    "Local\THPS12APRestart-$taskToken", [IO.MemoryMappedFiles.MemoryMappedFileRights]::Read)
                $taskLaunchArguments += "-ap-restart=$taskToken"
            } catch [IO.IOException], [UnauthorizedAccessException] {
                # F10 can recover the connection if the handoff is unavailable.
            }
        }
        $taskPrevious = Get-Process -Id $RestartProcessId -ErrorAction SilentlyContinue
        if ($taskPrevious) {
            if ($taskPrevious.Path -ine $taskGameExe -or $taskPrevious.StartTime.ToFileTimeUtc() -ne $RestartCreated) {
                throw 'The game process changed before restart.'
            }
            if (-not $taskPrevious.CloseMainWindow() -or -not $taskPrevious.WaitForExit(15000)) {
                throw 'The game did not close during the automatic restart.'
            }
        }
        $taskRunningKey = 'HKCU:\Software\Valve\Steam\Apps\2395210'
        $taskDeadline = [DateTime]::UtcNow.AddSeconds(20)
        while ((Get-ItemPropertyValue -LiteralPath $taskRunningKey -Name Running -ErrorAction SilentlyContinue) -eq 1) {
            if (Get-Process -Name THPS12 -ErrorAction SilentlyContinue) { return }
            if ([DateTime]::UtcNow -ge $taskDeadline) { throw 'Steam still reports THPS1+2 as running.' }
            Start-Sleep -Milliseconds 200
        }
        if (Get-Process -Name THPS12 -ErrorAction SilentlyContinue) { return }
        $taskStartedUtc = [DateTime]::UtcNow
        Start-Process -FilePath $taskSteamExe -ArgumentList $taskLaunchArguments -WindowStyle Hidden
        $taskGame = Wait-APGame $taskGameExe $taskStartedUtc
        $taskGameRoot = Split-Path -Parent $taskGameExe
        Wait-APStartup $taskGame (Join-Path $taskGameRoot "thps12-ap-startup-$($taskGame.Id).json") $taskStartedUtc
    } catch {
        Add-Type -AssemblyName System.Windows.Forms
        [void][Windows.Forms.MessageBox]::Show("$($_.Exception.Message)`n`nClose THPS1+2 if it is open, then press Play in Steam.",
                                             'THPS1+2 Archipelago')
        exit 1
    } finally {
        if ($taskHandoff) { $taskHandoff.Dispose() }
    }
    return
}
$taskSaveParent = Join-Path $env:LOCALAPPDATA 'VicariousVisions\THPS'
$taskSession = Join-Path $taskSaveParent 'Saved_ArchipelagoTest\Archipelago\native-session.json'
$taskSuffix = 'ArchipelagoTest'
if (Test-Path -LiteralPath $taskSession) {
    $taskConfig = Get-Content -LiteralPath $taskSession -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($taskConfig.schema -ne 1 -or $taskConfig.suffix -cnotmatch '^Archipelago_[0-9a-f]{64}$') { throw 'Invalid AP save-profile selection' }
    $taskHash = [System.Security.Cryptography.SHA256]::Create()
    try { $taskDigest = ([BitConverter]::ToString($taskHash.ComputeHash([Text.Encoding]::UTF8.GetBytes([string]$taskConfig.identity)))).Replace('-', '').ToLowerInvariant() }
    finally { $taskHash.Dispose() }
    if ($taskConfig.suffix -cne "Archipelago_$taskDigest") { throw 'AP save-profile identity does not match its hash' }
    $taskSuffix = $taskConfig.suffix
}
$taskGameExe = Get-APGameExecutable $PSScriptRoot -UseSteamInstall:$UseSteamInstall
$taskGameRoot = Split-Path -Parent $taskGameExe
if (Get-Process -Name THPS12 -ErrorAction SilentlyContinue) { throw 'THPS1+2 is already running. Close it before starting a verified AP session.' }
$taskManifest = Get-Content -LiteralPath (Join-Path $taskGameRoot 'thps12-ap-install.json') -Raw -Encoding UTF8 | ConvertFrom-Json
foreach ($taskFile in @('dwmapi.dll', 'ue4ss/UE4SS.dll', 'ue4ss/Mods/THPS12AP/dlls/main.dll', 'thps12_ap.dll', 'APCpp.dll')) {
    $taskExpected = $taskManifest.files.PSObject.Properties[$taskFile].Value
    if (-not $taskExpected -or (Get-APFileHash (Join-Path $taskGameRoot $taskFile)) -ine $taskExpected) {
        throw "AP installation is missing or changed: $taskFile. Reinstall the client before launching."
    }
}
if (-not (Test-Path -LiteralPath (Join-Path $taskGameRoot 'ue4ss/Mods/THPS12AP/enabled.txt'))) { throw 'The AP UE4SS mod is disabled.' }
$taskSteamExe = Get-APSteamExecutable
$taskStartedUtc = [DateTime]::UtcNow
Start-Process -FilePath $taskSteamExe -ArgumentList @('-applaunch', '2395210', "-saveddirsuffix=$taskSuffix") -WindowStyle Hidden

$taskGame = Wait-APGame $taskGameExe $taskStartedUtc
$taskLaunchInfo = Get-CimInstance Win32_Process -Filter "ProcessId=$($taskGame.Id)"
if ($taskLaunchInfo.CommandLine -notmatch [regex]::Escape("-saveddirsuffix=$taskSuffix")) {
    throw 'The new THPS1+2 process is using a different profile. It was left untouched.'
}
Wait-APStartup $taskGame (Join-Path $taskGameRoot "thps12-ap-startup-$($taskGame.Id).json") $taskStartedUtc
Write-Host 'AP client initialized. The intro screen stays locked until the AP connection is synchronized.'
