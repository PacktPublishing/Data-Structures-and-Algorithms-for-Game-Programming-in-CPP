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

function Set-AndroidStudioEnvironment {
    $sdk = Get-AndroidStudioSdk
    $adb = Join-Path $sdk 'platform-tools\adb.exe'
    if (-not (Test-Path -LiteralPath $adb -PathType Leaf)) {
        throw "Android Studio adb.exe was not found: $adb"
    }

    $studioJbr = Join-Path $env:ProgramFiles 'Android\Android Studio\jbr'
    $studioJava = Join-Path $studioJbr 'bin\java.exe'
    if (-not (Test-Path -LiteralPath $studioJava -PathType Leaf)) {
        throw "Android Studio Java runtime was not found: $studioJava"
    }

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
