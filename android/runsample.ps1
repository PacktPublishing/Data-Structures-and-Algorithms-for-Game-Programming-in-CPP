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

function Find-Adb {
    $command = Get-Command adb -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }

    foreach ($sdk in @($env:ANDROID_HOME, $env:ANDROID_SDK_ROOT)) {
        if (-not $sdk) { continue }
        $candidate = Join-Path $sdk 'platform-tools\adb.exe'
        if (Test-Path -LiteralPath $candidate) { return $candidate }
    }

    $localProperties = Join-Path $PSScriptRoot 'local.properties'
    if (Test-Path -LiteralPath $localProperties) {
        $line = Get-Content -LiteralPath $localProperties |
            Where-Object { $_ -match '^\s*sdk\.dir\s*=' } |
            Select-Object -First 1
        if ($line) {
            $sdk = ($line -replace '^\s*sdk\.dir\s*=\s*', '').Trim()
            $sdk = $sdk -replace '\\:', ':' -replace '\\\\', '\'
            $candidate = Join-Path $sdk 'platform-tools\adb.exe'
            if (Test-Path -LiteralPath $candidate) { return $candidate }
        }
    }

    throw 'adb.exe was not found. Add Android SDK platform-tools to PATH or configure android/local.properties.'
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

$adb = Find-Adb
$devices = @(& $adb devices | Select-Object -Skip 1 | Where-Object { $_ -match '\sdevice\s*$' })
if ($devices.Count -ne 1) {
    throw "Expected exactly one authorized Android device, found $($devices.Count)."
}
$deviceSerial = ($devices[0] -split '\s+')[0]
Write-Host "Device: $deviceSerial"

Write-Host "Building $Sample..." -ForegroundColor Cyan
& $gradleWrapper ':app:assembleDebug' "-PknightGame=$Sample" '--no-parallel'
if ($LASTEXITCODE -ne 0) { throw "Gradle build failed with exit code $LASTEXITCODE." }
if (-not (Test-Path -LiteralPath $apkPath)) { throw "Built APK was not found: $apkPath" }

Write-Host 'Installing...' -ForegroundColor Cyan
& $adb -s $deviceSerial install -r -t $apkPath
if ($LASTEXITCODE -ne 0) { throw "APK install failed with exit code $LASTEXITCODE." }

Write-Host 'Launching...' -ForegroundColor Cyan
& $adb -s $deviceSerial shell am force-stop $packageName
& $adb -s $deviceSerial shell am start -W -n "$packageName/$activityName"
if ($LASTEXITCODE -ne 0) { throw "App launch failed with exit code $LASTEXITCODE." }

Write-Host "$Sample is running." -ForegroundColor Green
