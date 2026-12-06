[CmdletBinding()]
param(
    [string]$Configuration = "Release",
    [string]$WebView2Version = "1.0.2903.40",
    [string]$WebView2SdkDir = "",
    [string]$OutputDir = "",
    [switch]$SkipInstaller
)

$ErrorActionPreference = "Stop"

$DesktopWinDir = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $DesktopWinDir "build"
if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $OutputDir = Join-Path $DesktopWinDir "dist"
}

if ([string]::IsNullOrWhiteSpace($WebView2SdkDir)) {
    $WebView2SdkDir = Join-Path $DesktopWinDir "third_party\webview2"
    $HeaderCheck = Join-Path $WebView2SdkDir "build\native\include\WebView2.h"
    if (-not (Test-Path $HeaderCheck)) {
        Write-Host "[build-windows] Downloading Microsoft.Web.WebView2 $WebView2Version..."
        New-Item -ItemType Directory -Force -Path $WebView2SdkDir | Out-Null
        $ZipPath = Join-Path $DesktopWinDir "third_party\webview2.zip"
        $PkgUrl = "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/$WebView2Version"
        Invoke-WebRequest -Uri $PkgUrl -OutFile $ZipPath -UseBasicParsing
        Expand-Archive -Path $ZipPath -DestinationPath $WebView2SdkDir -Force
        Remove-Item -Force $ZipPath
    }
}

Write-Host "[build-windows] Configuring CMake..."
cmake -S $DesktopWinDir -B $BuildDir -A x64 "-DWEBVIEW2_SDK_DIR=$WebView2SdkDir"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "[build-windows] Building ($Configuration)..."
cmake --build $BuildDir --config $Configuration
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "[build-windows] Running unit tests..."
ctest --test-dir $BuildDir -C $Configuration --output-on-failure
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$BinDir = Join-Path $BuildDir $Configuration
$ExePath = Join-Path $BinDir "minefolio-desktop.exe"
$DllPath = Join-Path $BinDir "WebView2Loader.dll"
if (-not (Test-Path $ExePath)) { throw "Missing binary: $ExePath" }
if (-not (Test-Path $DllPath)) { throw "Missing loader DLL: $DllPath" }

Write-Host "[build-windows] Smoke-testing CLI flags..."
$VerOut = (& $ExePath --version | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or -not $VerOut.Contains("minefolio-desktop")) {
    throw "Unexpected --version output: $VerOut (exit=$LASTEXITCODE)"
}
Write-Host "  $VerOut"
$HelpOut = (& $ExePath --help | Out-String)
if ($LASTEXITCODE -ne 0 -or -not $HelpOut.Contains("--url")) {
    throw "Unexpected --help output (exit=$LASTEXITCODE)"
}

New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null

$StageDir = Join-Path $BuildDir "portable-stage"
if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
New-Item -ItemType Directory -Force -Path $StageDir | Out-Null
Copy-Item $ExePath $StageDir
Copy-Item $DllPath $StageDir
Copy-Item (Join-Path $DesktopWinDir "README.md") (Join-Path $StageDir "README.md")

$PortableZip = Join-Path $OutputDir "minefolio-desktop-windows-x86_64-portable.zip"
if (Test-Path $PortableZip) { Remove-Item -Force $PortableZip }
Compress-Archive -Path (Join-Path $StageDir "*") -DestinationPath $PortableZip

$ZipHash = (Get-FileHash -Path $PortableZip -Algorithm SHA256).Hash.ToLowerInvariant()
"$ZipHash  $(Split-Path -Leaf $PortableZip)" | Set-Content -Path "$PortableZip.sha256" -Encoding Ascii
Write-Host "[build-windows] Portable ZIP: $PortableZip"

if (-not $SkipInstaller) {
    $IsccCmd = Get-Command iscc -ErrorAction SilentlyContinue
    if (-not $IsccCmd) {
        $Candidate = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
        if (Test-Path $Candidate) { $IsccCmd = Get-Item $Candidate }
    }
    if ($IsccCmd) {
        Write-Host "[build-windows] Building Inno Setup installer..."
        $IssPath = Join-Path $DesktopWinDir "packaging\minefolio.iss"
        $AbsBinDir = (Resolve-Path $BinDir).Path
        $AbsOutDir = (Resolve-Path $OutputDir).Path
        & $IsccCmd "/DSourceDir=$AbsBinDir" "/DOutDir=$AbsOutDir" $IssPath
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

        $SetupExe = Join-Path $OutputDir "minefolio-desktop-windows-x86_64-setup.exe"
        $SetupHash = (Get-FileHash -Path $SetupExe -Algorithm SHA256).Hash.ToLowerInvariant()
        "$SetupHash  $(Split-Path -Leaf $SetupExe)" | Set-Content -Path "$SetupExe.sha256" -Encoding Ascii
        Write-Host "[build-windows] Installer EXE: $SetupExe"
    } else {
        Write-Warning "Inno Setup (iscc) not found; skipping installer .exe."
    }
}
