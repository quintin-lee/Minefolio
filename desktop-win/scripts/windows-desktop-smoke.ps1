[CmdletBinding()]
param(
    [string]$DistDir = "desktop-win/dist",
    [string]$OutputDir = "desktop-win/smoke-artifacts",
    [int]$TimeoutSeconds = 45
)

$ErrorActionPreference = "Stop"

function Resolve-AbsPath {
    param([string]$PathValue)
    if ([System.IO.Path]::IsPathRooted($PathValue)) {
        return $PathValue
    }
    return Join-Path (Get-Location).Path $PathValue
}

function Verify-Sha256IfPresent {
    param([string]$ArtifactPath)
    $ShaPath = "$ArtifactPath.sha256"
    if (Test-Path $ShaPath) {
        $Expected = ((Get-Content -Path $ShaPath -Raw).Trim() -split '\s+')[0].ToLowerInvariant()
        $Actual = (Get-FileHash -Path $ArtifactPath -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($Expected -ne $Actual) {
            throw "SHA256 mismatch for ${ArtifactPath}: expected=$Expected actual=$Actual"
        }
        Write-Host "[win-smoke] SHA256 verified: $(Split-Path -Leaf $ArtifactPath)"
    }
}

function Assert-CliFlags {
    param([string]$ExePath, [string]$Label)
    $VerOut = (& $ExePath --version | Out-String).Trim()
    if ($LASTEXITCODE -ne 0 -or -not $VerOut.Contains("minefolio-desktop")) {
        throw "Unexpected --version output from ${Label}: '$VerOut' (exit=$LASTEXITCODE)"
    }
    $HelpOut = (& $ExePath --help | Out-String)
    if ($LASTEXITCODE -ne 0 -or -not $HelpOut.Contains("--url")) {
        throw "Unexpected --help output from ${Label} (exit=$LASTEXITCODE)"
    }
    Write-Host "[win-smoke] CLI check PASS ($Label): $VerOut"
}

function Find-WebView2RuntimeVersion {
    $Guid = "{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"
    $RegPaths = @(
        "HKLM:\SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\$Guid",
        "HKLM:\SOFTWARE\Microsoft\EdgeUpdate\Clients\$Guid",
        "HKCU:\Software\Microsoft\EdgeUpdate\Clients\$Guid"
    )
    foreach ($Path in $RegPaths) {
        if (Test-Path $Path) {
            $Pv = (Get-ItemProperty -Path $Path -Name "pv" -ErrorAction SilentlyContinue).pv
            if (-not [string]::IsNullOrWhiteSpace($Pv) -and $Pv -ne "0.0.0.0") {
                return "$Pv ($Path)"
            }
        }
    }
    return $null
}

$AbsDistDir = Resolve-AbsPath $DistDir
$AbsOutDir = Resolve-AbsPath $OutputDir
New-Item -ItemType Directory -Force -Path $AbsOutDir | Out-Null

$ZipFile = Get-ChildItem -Path $AbsDistDir -Filter "*-portable.zip" | Select-Object -First 1
$SetupFile = Get-ChildItem -Path $AbsDistDir -Filter "*-setup.exe" | Select-Object -First 1
if (-not $ZipFile) { throw "Portable ZIP not found under $AbsDistDir" }
if (-not $SetupFile) { throw "Installer EXE not found under $AbsDistDir" }

Verify-Sha256IfPresent $ZipFile.FullName
Verify-Sha256IfPresent $SetupFile.FullName

$Wv2Version = Find-WebView2RuntimeVersion
if (-not $Wv2Version) {
    throw "Microsoft Edge WebView2 Evergreen Runtime not found in Windows registry."
}
Write-Host "[win-smoke] Detected WebView2 Runtime: $Wv2Version"

$WorkDir = Join-Path ([System.IO.Path]::GetTempPath()) ("mf-win-smoke-" + [System.Guid]::NewGuid().ToString("N").Substring(0, 8))
New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null

$StubProc = $null
$AppProc = $null
$InstallDir = Join-Path $WorkDir "installed"
$UninstallRegKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{8F54A3E1-9F42-4B73-9C4D-1A8E3D2E5160}_is1"
$PrevNoDialogs = $env:MINEFOLIO_DESKTOP_NO_DIALOGS
$PrevDataDir = $env:MINEFOLIO_DESKTOP_DATA_DIR
$PrevMarker = $env:MINEFOLIO_DESKTOP_SMOKE_MARKER_FILE

try {
    # --- L1-a: Portable ZIP extraction & CLI verification ----------------------
    $PortableDir = Join-Path $WorkDir "portable"
    Expand-Archive -Path $ZipFile.FullName -DestinationPath $PortableDir -Force
    foreach ($Req in @("minefolio-desktop.exe", "WebView2Loader.dll", "README.md")) {
        $P = Join-Path $PortableDir $Req
        if (-not (Test-Path $P)) { throw "Missing file in portable ZIP: $P" }
    }
    Assert-CliFlags (Join-Path $PortableDir "minefolio-desktop.exe") "portable-zip"

    # --- L1-b: Inno Setup silent install verification ------------------------
    $InstallLog = Join-Path $AbsOutDir "install.log"
    Write-Host "[win-smoke] Running silent installer into $InstallDir..."
    $InstProc = Start-Process -FilePath $SetupFile.FullName -ArgumentList @(
        "/CURRENTUSER",
        "/VERYSILENT",
        "/SUPPRESSMSGBOXES",
        "/NORESTART",
        "/DIR=$InstallDir",
        "/LOG=$InstallLog"
    ) -Wait -PassThru
    if ($InstProc.ExitCode -ne 0) {
        throw "Installer exited with code $($InstProc.ExitCode)"
    }

    $InstalledExe = Join-Path $InstallDir "minefolio-desktop.exe"
    $InstalledDll = Join-Path $InstallDir "WebView2Loader.dll"
    $UninstallerExe = Join-Path $InstallDir "unins000.exe"
    foreach ($ReqPath in @($InstalledExe, $InstalledDll, $UninstallerExe)) {
        if (-not (Test-Path $ReqPath)) { throw "Missing installed file: $ReqPath" }
    }

    $StartMenuLnk = Join-Path ([Environment]::GetFolderPath("Programs")) "Minefolio\Minefolio.lnk"
    if (-not (Test-Path $StartMenuLnk)) {
        throw "Start Menu shortcut not created: $StartMenuLnk"
    }
    if (-not (Test-Path $UninstallRegKey)) {
        throw "Uninstall registry entry not found: $UninstallRegKey"
    }
    Assert-CliFlags $InstalledExe "installed-exe"
    Write-Host "[win-smoke] Silent install PASS"

    # --- L2: Win32 window + Edge WebView2 Runtime smoke ----------------------
    $Tcp = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
    $Tcp.Start()
    $Port = ([System.Net.IPEndPoint]$Tcp.LocalEndpoint).Port
    $Tcp.Stop()

    $ReqLogPath = Join-Path $AbsOutDir "http-requests.log"
    "" | Set-Content -Path $ReqLogPath -Encoding Ascii

    $StubScript = Join-Path $WorkDir "http-stub.ps1"
    @'
param([int]$Port, [string]$ReqLog)
$listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $Port)
$listener.Start()
$body = '<!doctype html><html><head><meta charset="utf-8"><title>Minefolio Smoke</title></head><body><div id="app">Minefolio Windows Smoke OK</div></body></html>'
$bodyBytes = [System.Text.Encoding]::UTF8.GetBytes($body)
while ($true) {
    $client = $listener.AcceptTcpClient()
    try {
        $stream = $client.GetStream()
        $reader = [System.IO.StreamReader]::new($stream, [System.Text.Encoding]::ASCII, $false, 4096, $true)
        $reqLine = $reader.ReadLine()
        while ($true) {
            $h = $reader.ReadLine()
            if ([string]::IsNullOrEmpty($h)) { break }
        }
        if (-not [string]::IsNullOrWhiteSpace($reqLine)) {
            Add-Content -Path $ReqLog -Value $reqLine -Encoding Ascii
        }
        $header = "HTTP/1.1 200 OK`r`nContent-Type: text/html; charset=utf-8`r`nContent-Length: $($bodyBytes.Length)`r`nConnection: close`r`n`r`n"
        $hdrBytes = [System.Text.Encoding]::ASCII.GetBytes($header)
        $stream.Write($hdrBytes, 0, $hdrBytes.Length)
        $stream.Write($bodyBytes, 0, $bodyBytes.Length)
        $stream.Flush()
    } finally {
        $client.Close()
    }
}
'@ | Set-Content -Path $StubScript -Encoding Ascii

    $StubStdout = Join-Path $AbsOutDir "stub-stdout.log"
    $StubStderr = Join-Path $AbsOutDir "stub-stderr.log"
    $StubProc = Start-Process -FilePath "pwsh" -ArgumentList @("-NoProfile", "-File", $StubScript, "$Port", $ReqLogPath) `
        -RedirectStandardOutput $StubStdout -RedirectStandardError $StubStderr -PassThru -WindowStyle Hidden

    # Wait briefly for stub listener readiness
    $StubReady = $false
    for ($i = 0; $i -lt 30; $i++) {
        try {
            $Probe = [System.Net.Sockets.TcpClient]::new()
            $Probe.Connect("127.0.0.1", $Port)
            $Probe.Close()
            $StubReady = $true
            break
        } catch {
            Start-Sleep -Milliseconds 100
        }
    }
    if (-not $StubReady) { throw "Local HTTP stub failed to bind port $Port" }

    $SmokeDataDir = Join-Path $WorkDir "appdata"
    $ConfigPath = Join-Path $WorkDir "desktop.ini"
    $MarkerFile = Join-Path $AbsOutDir "marker.txt"
    $StdoutLog = Join-Path $AbsOutDir "stdout.log"
    $StderrLog = Join-Path $AbsOutDir "stderr.log"

    $env:MINEFOLIO_DESKTOP_NO_DIALOGS = "1"
    $env:MINEFOLIO_DESKTOP_DATA_DIR = $SmokeDataDir
    $env:MINEFOLIO_DESKTOP_SMOKE_MARKER_FILE = $MarkerFile

    $TargetUrl = "http://127.0.0.1:$Port"
    Write-Host "[win-smoke] Launching installed client against $TargetUrl..."
    $AppProc = Start-Process -FilePath $InstalledExe -ArgumentList @("--url", $TargetUrl, "--config", $ConfigPath) `
        -RedirectStandardOutput $StdoutLog -RedirectStandardError $StderrLog -PassThru

    $WindowSeen = $false
    $HttpSeen = $false
    $MarkerSeen = $false
    $Deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)

    while ([DateTime]::UtcNow -lt $Deadline) {
        $AppProc.Refresh()
        if ($AppProc.HasExited) {
            $ErrText = if (Test-Path $StderrLog) { Get-Content $StderrLog -Raw } else { "" }
            throw "minefolio-desktop.exe exited prematurely (code=$($AppProc.ExitCode)). stderr: $ErrText"
        }

        if (-not $WindowSeen -and $AppProc.MainWindowHandle -ne [IntPtr]::Zero) {
            $WindowSeen = $true
            Write-Host "[win-smoke] Win32 MainWindowHandle created: $($AppProc.MainWindowHandle)"
        }

        if (-not $HttpSeen -and (Test-Path $ReqLogPath)) {
            $ReqContent = Get-Content -Path $ReqLogPath -Raw -ErrorAction SilentlyContinue
            if ($ReqContent -match 'GET\s+/') {
                $HttpSeen = $true
                Write-Host "[win-smoke] WebView2 HTTP GET / received by stub"
            }
        }

        if (-not $MarkerSeen -and (Test-Path $MarkerFile)) {
            $MarkerText = (Get-Content -Path $MarkerFile -Raw -ErrorAction SilentlyContinue).Trim()
            if ($MarkerText.StartsWith("FAILED")) {
                throw "WebView2 reported failure: $MarkerText"
            }
            if ($MarkerText -match '^OK\s+http://127\.0\.0\.1:') {
                $MarkerSeen = $true
                Write-Host "[win-smoke] WebView2 NavigationCompleted PASS: $MarkerText"
            }
        }

        if ($WindowSeen -and $HttpSeen -and $MarkerSeen) {
            break
        }
        Start-Sleep -Milliseconds 300
    }

    if (-not ($WindowSeen -and $HttpSeen -and $MarkerSeen)) {
        $ErrText = if (Test-Path $StderrLog) { Get-Content $StderrLog -Raw } else { "" }
        throw "Timed out waiting for WebView2 startup (window=$WindowSeen, http=$HttpSeen, marker=$MarkerSeen). stderr: $ErrText"
    }

    Start-Sleep -Milliseconds 500
    try {
        Add-Type -AssemblyName System.Windows.Forms, System.Drawing
        $Bounds = [System.Windows.Forms.SystemInformation]::VirtualScreen
        $Bmp = [System.Drawing.Bitmap]::new($Bounds.Width, $Bounds.Height)
        $Gfx = [System.Drawing.Graphics]::FromImage($Bmp)
        $Gfx.CopyFromScreen($Bounds.Left, $Bounds.Top, 0, 0, $Bmp.Size)
        $Bmp.Save((Join-Path $AbsOutDir "windows-launch.png"), [System.Drawing.Imaging.ImageFormat]::Png)
        $Gfx.Dispose()
        $Bmp.Dispose()
    } catch {
        Write-Warning "Screenshot capture skipped: $($_.Exception.Message)"
    }

    # Verify single-instance mutex
    $SecondProc = Start-Process -FilePath $InstalledExe -ArgumentList @("--config", $ConfigPath) -PassThru
    if (-not $SecondProc.WaitForExit(10000)) {
        try { $SecondProc.Kill() } catch {}
        throw "Second instance did not exit via single-instance handoff within 10s"
    }
    if ($SecondProc.ExitCode -ne 0) {
        throw "Second instance exited with non-zero code $($SecondProc.ExitCode)"
    }
    $AppProc.Refresh()
    if ($AppProc.HasExited) {
        throw "Primary instance exited unexpectedly during single-instance test"
    }
    Write-Host "[win-smoke] Single-instance mutex PASS"

    # Graceful WM_CLOSE shutdown
    [void]$AppProc.CloseMainWindow()
    if (-not $AppProc.WaitForExit(15000)) {
        throw "Primary instance did not close gracefully via WM_CLOSE within 15s"
    }
    if ($AppProc.ExitCode -ne 0) {
        throw "Primary instance exited with non-zero code $($AppProc.ExitCode) after WM_CLOSE"
    }
    $AppProc = $null
    Write-Host "[win-smoke] Graceful WM_CLOSE shutdown PASS"

    # Verify persisted desktop.ini and WebView2 user data dir
    if (-not (Test-Path $ConfigPath)) { throw "desktop.ini was not written: $ConfigPath" }
    $CfgRaw = Get-Content -Path $ConfigPath -Raw
    if ($CfgRaw -notmatch [regex]::Escape("server_url=$TargetUrl") -or
        $CfgRaw -notmatch "window_width=" -or
        $CfgRaw -notmatch "window_height=") {
        throw "desktop.ini missing expected keys: $CfgRaw"
    }
    Copy-Item -Path $ConfigPath -Destination (Join-Path $AbsOutDir "desktop.ini") -Force

    $Wv2DataDir = Join-Path $SmokeDataDir "webview2"
    if (-not (Test-Path $Wv2DataDir) -or ((Get-ChildItem -Path $Wv2DataDir -Force).Count -eq 0)) {
        throw "WebView2 user data dir was not populated: $Wv2DataDir"
    }
    Write-Host "[win-smoke] Persisted desktop.ini & WebView2 profile PASS"

    # --- L1-c: Inno Setup silent uninstall verification ----------------------
    Write-Host "[win-smoke] Running silent uninstaller..."
    $UninstProc = Start-Process -FilePath $UninstallerExe -ArgumentList @(
        "/VERYSILENT",
        "/SUPPRESSMSGBOXES",
        "/NORESTART"
    ) -Wait -PassThru
    if ($UninstProc.ExitCode -ne 0) {
        throw "Uninstaller exited with code $($UninstProc.ExitCode)"
    }

    $UninstDeadline = [DateTime]::UtcNow.AddSeconds(30)
    $CleanedUp = $false
    while ([DateTime]::UtcNow -lt $UninstDeadline) {
        if (-not (Test-Path $InstalledExe) -and -not (Test-Path $UninstallRegKey)) {
            $CleanedUp = $true
            break
        }
        Start-Sleep -Milliseconds 300
    }
    if (-not $CleanedUp) {
        throw "Silent uninstall did not cleanly remove executable ($InstalledExe) or registry key ($UninstallRegKey)"
    }
    Write-Host "[win-smoke] Silent uninstall PASS"
    Write-Host "[win-smoke] ALL CHECKS PASSED (artifacts in $AbsOutDir)"
}
finally {
    $env:MINEFOLIO_DESKTOP_NO_DIALOGS = $PrevNoDialogs
    $env:MINEFOLIO_DESKTOP_DATA_DIR = $PrevDataDir
    $env:MINEFOLIO_DESKTOP_SMOKE_MARKER_FILE = $PrevMarker

    if ($AppProc -and -not $AppProc.HasExited) {
        try { $AppProc.Kill() } catch {}
    }
    if ($StubProc -and -not $StubProc.HasExited) {
        try { $StubProc.Kill() } catch {}
    }
    if (Test-Path $WorkDir) {
        Remove-Item -Recurse -Force $WorkDir -ErrorAction SilentlyContinue
    }
}
