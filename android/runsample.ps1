[CmdletBinding()]
param(
    [Parameter(Mandatory, Position = 0)]
    [ValidateNotNullOrEmpty()]
    [string]$Sample
)

$ErrorActionPreference = 'Stop'
$packageName = 'com.knight.cookbook'
$activityName = '.KnightActivity'
$gradleProperties = Join-Path $PSScriptRoot 'gradle.properties'
$gradleWrapper = Join-Path $PSScriptRoot 'gradlew.bat'
$apkPath = Join-Path $PSScriptRoot 'app\build\outputs\apk\debug\app-debug.apk'
$sampleRegistry = Join-Path (Split-Path $PSScriptRoot -Parent) 'Knight\CMakeLists.txt'
$localProperties = Join-Path $PSScriptRoot 'local.properties'

function Get-AndroidStudioSdk {
    if (-not (Test-Path -LiteralPath $localProperties)) {
        throw "Android Studio SDK configuration was not found: $localProperties"
    }

    $line = Get-Content -LiteralPath $localProperties |
        Where-Object { $_ -match '^\s*sdk\.dir\s*=' } |
        Select-Object -First 1
    if (-not $line) {
        throw "sdk.dir was not found in $localProperties"
    }

    $sdk = ($line -replace '^\s*sdk\.dir\s*=\s*', '').Trim()
    $sdk = $sdk -replace '\\:', ':' -replace '\\\\', '\'
    if (-not (Test-Path -LiteralPath $sdk -PathType Container)) {
        throw "Android Studio SDK directory does not exist: $sdk"
    }
    return $sdk
}

function Get-AndroidStudioCandidates {
    # 1. Where the installer recorded it: its own registry key, then its Uninstall entry.
    foreach ($key in 'HKLM:\SOFTWARE\Android Studio', 'HKCU:\SOFTWARE\Android Studio',
                     'HKLM:\SOFTWARE\WOW6432Node\Android Studio') {
        $path = (Get-ItemProperty -LiteralPath $key -Name Path -ErrorAction SilentlyContinue).Path
        if ($path) { $path }
    }
    foreach ($uninstall in 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall',
                           'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall',
                           'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall') {
        Get-ChildItem -LiteralPath $uninstall -ErrorAction SilentlyContinue | ForEach-Object {
            $entry = Get-ItemProperty -LiteralPath $_.PSPath -ErrorAction SilentlyContinue
            if ($entry.DisplayName -like 'Android Studio*') {
                if ($entry.InstallLocation) { $entry.InstallLocation }
                # DisplayIcon is ...\bin\studio64.exe (sometimes with ",0" appended).
                if ($entry.DisplayIcon) { Split-Path (Split-Path ($entry.DisplayIcon -replace ',\d+$', '').Trim('"') -Parent) -Parent }
            }
        }
    }

    # 2. The usual install folders, including JetBrains Toolbox's.
    if ($env:ProgramFiles) { Join-Path $env:ProgramFiles 'Android\Android Studio' }
    if ($env:LOCALAPPDATA) {
        Join-Path $env:LOCALAPPDATA 'Programs\Android Studio'
        $toolbox = Join-Path $env:LOCALAPPDATA 'JetBrains\Toolbox\apps\AndroidStudio'
        if (Test-Path -LiteralPath $toolbox) {
            Get-ChildItem -LiteralPath $toolbox -Directory -Recurse -Depth 2 -ErrorAction SilentlyContinue |
                Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'jbr\bin\java.exe') } |
                Sort-Object LastWriteTime -Descending | ForEach-Object { $_.FullName }
        }
    }
}

# Returns Android Studio's bundled Java runtime (its jbr folder). Set ANDROID_STUDIO_HOME to the
# Android Studio folder to choose one; otherwise the installed copy is looked up.
function Get-AndroidStudioJbr {
    if ($env:ANDROID_STUDIO_HOME) {
        $jbr = Join-Path $env:ANDROID_STUDIO_HOME 'jbr'
        if (Test-Path -LiteralPath (Join-Path $jbr 'bin\java.exe') -PathType Leaf) { return $jbr }
        throw "ANDROID_STUDIO_HOME is $env:ANDROID_STUDIO_HOME, but it has no jbr\bin\java.exe."
    }
    $checked = @()
    foreach ($studio in Get-AndroidStudioCandidates) {
        if (-not $studio -or $checked -contains $studio) { continue }
        $checked += $studio
        $jbr = Join-Path $studio 'jbr'
        if (Test-Path -LiteralPath (Join-Path $jbr 'bin\java.exe') -PathType Leaf) { return $jbr }
    }
    throw ("Android Studio's Java runtime (jbr\bin\java.exe) was not found. Checked:`n  " +
        (($checked | ForEach-Object { $_ }) -join "`n  ") +
        "`nSet ANDROID_STUDIO_HOME to the Android Studio installation folder.")
}

function Set-AndroidStudioEnvironment {
    $sdk = Get-AndroidStudioSdk
    $adb = Join-Path $sdk 'platform-tools\adb.exe'
    if (-not (Test-Path -LiteralPath $adb -PathType Leaf)) {
        throw "Android Studio adb.exe was not found: $adb"
    }

    $studioJbr = Get-AndroidStudioJbr

    # Gradle and adb must use Android Studio's toolchain, even when the caller's
    # environment points at another engine's bundled Android SDK or Java.
    $env:ANDROID_HOME = $sdk
    $env:ANDROID_SDK_ROOT = $sdk
    $env:JAVA_HOME = $studioJbr
    Write-Host "Android SDK: $sdk"
    Write-Host "Java runtime: $studioJbr"
    return $adb
}

function Invoke-NativeCommand {
    param(
        [Parameter(Mandatory)]
        [string]$FilePath,
        [string[]]$ArgumentList
    )

    # Windows PowerShell converts native stderr into error records. Android and
    # Gradle tools use stderr for normal diagnostics, so rely on their exit code.
    $previousErrorActionPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $FilePath @ArgumentList
    }
    finally {
        $ErrorActionPreference = $previousErrorActionPreference
    }
}

if (-not (Test-Path -LiteralPath $sampleRegistry)) {
    throw "Sample registry was not found: $sampleRegistry"
}
$registryText = Get-Content -LiteralPath $sampleRegistry -Raw
$sampleBlock = [regex]::Match($registryText, 'set\s*\(KNIGHT_SAMPLE_DIRS(?<samples>.*?)\)', 'Singleline')
$knownSamples = @([regex]::Matches($sampleBlock.Groups['samples'].Value, '[A-Za-z][A-Za-z0-9]*') |
    ForEach-Object { $_.Value })
if (-not $sampleBlock.Success -or $Sample -notin $knownSamples) {
    throw "Unknown sample '$Sample'. Available samples: $($knownSamples -join ', ')"
}

$propertiesText = Get-Content -LiteralPath $gradleProperties -Raw
if ($propertiesText -notmatch '(?m)^knightGame=') {
    throw "knightGame setting was not found in $gradleProperties"
}
$updatedProperties = $propertiesText -replace '(?m)^knightGame=.*$', "knightGame=$Sample"
$updatedProperties = $updatedProperties.TrimEnd("`r", "`n") + [Environment]::NewLine
[System.IO.File]::WriteAllText($gradleProperties, $updatedProperties, [System.Text.UTF8Encoding]::new($false))
Write-Host "Active Android sample: $Sample" -ForegroundColor Cyan

$adb = Set-AndroidStudioEnvironment
$deviceOutput = Invoke-NativeCommand $adb @('devices')
if ($LASTEXITCODE -ne 0) { throw "adb devices failed with exit code $LASTEXITCODE. See the ADB output above." }
$devices = @($deviceOutput | Where-Object { $_ -match '^\S+\s+device\s*$' })
if ($devices.Count -ne 1) {
    throw "Expected exactly one authorized Android device, found $($devices.Count)."
}
$deviceSerial = ($devices[0] -split '\s+')[0]
Write-Host "Device: $deviceSerial"

Write-Host "Building $Sample..." -ForegroundColor Cyan
Invoke-NativeCommand $gradleWrapper @('--project-dir', $PSScriptRoot, ':app:assembleDebug', "-PknightGame=$Sample", '--no-parallel')
if ($LASTEXITCODE -ne 0) { throw "Gradle build failed with exit code $LASTEXITCODE." }
if (-not (Test-Path -LiteralPath $apkPath)) { throw "Built APK was not found: $apkPath" }

Write-Host 'Installing...' -ForegroundColor Cyan
Invoke-NativeCommand $adb @('-s', $deviceSerial, 'install', '-r', '-t', $apkPath)
if ($LASTEXITCODE -ne 0) { throw "APK install failed with exit code $LASTEXITCODE." }

Write-Host 'Launching...' -ForegroundColor Cyan
Invoke-NativeCommand $adb @('-s', $deviceSerial, 'shell', 'am', 'force-stop', $packageName)
Invoke-NativeCommand $adb @('-s', $deviceSerial, 'shell', 'am', 'start', '-W', '-n', "$packageName/$activityName")
if ($LASTEXITCODE -ne 0) { throw "App launch failed with exit code $LASTEXITCODE." }

Write-Host "$Sample is running." -ForegroundColor Green
