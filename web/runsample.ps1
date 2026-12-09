# Run from web/: ./runsample.ps1 Demo1
[CmdletBinding()]
param(
    [Parameter(Mandatory, Position = 0)]
    [ValidatePattern('^[A-Za-z][A-Za-z0-9_]*$')]
    [string]$Sample
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent
$preset = 'web-debug'
$toolchain = 'upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake'

function Test-EmscriptenEnvironment {
    return ($env:EMSDK -and
        (Test-Path -LiteralPath (Join-Path $env:EMSDK $toolchain) -PathType Leaf) -and
        (Get-Command emcc -ErrorAction SilentlyContinue) -and
        (Get-Command emrun -ErrorAction SilentlyContinue))
}

if (-not (Test-EmscriptenEnvironment)) {
    $sdkRoots = @(
        $env:EMSDK
        (Join-Path $repoRoot 'emsdk')
        (Join-Path (Split-Path $repoRoot -Parent) 'emsdk')
    )
    if ($env:USERPROFILE) { $sdkRoots += Join-Path $env:USERPROFILE 'emsdk' }
    $sdkCommand = Get-Command emsdk -CommandType Application, ExternalScript -ErrorAction SilentlyContinue
    if ($sdkCommand) { $sdkRoots += Split-Path $sdkCommand.Source -Parent }

    $activationScript = foreach ($sdkRoot in $sdkRoots) {
        if (-not $sdkRoot) { continue }
        $candidate = Join-Path $sdkRoot 'emsdk_env.ps1'
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            $candidate
            break
        }
    }
    if (-not $activationScript) {
        throw 'emsdk_env.ps1 was not found. Set EMSDK to the SDK installation directory and retry.'
    }

    Write-Host "Activating Emscripten from $activationScript"
    Push-Location -LiteralPath (Split-Path $activationScript -Parent)
    try {
        & $activationScript
    }
    finally {
        Pop-Location
    }
    if (-not (Test-EmscriptenEnvironment)) {
        throw 'Emscripten activation did not provide the toolchain, emcc, and emrun. Check that an SDK version is installed and activated.'
    }
}

Push-Location -LiteralPath $PSScriptRoot
try {
    & cmake -S $repoRoot --preset $preset "-DKNIGHT_GAME=$Sample"
    if ($LASTEXITCODE -ne 0) { throw "CMake configuration failed for '$Sample' (exit code $LASTEXITCODE)." }

    & cmake --build (Join-Path $repoRoot "out/build/$preset") --target $Sample
    if ($LASTEXITCODE -ne 0) { throw "Build failed for '$Sample' (exit code $LASTEXITCODE)." }

    $htmlPath = Join-Path $repoRoot "out/build/$preset/bin/$Sample.html"
    if (-not (Test-Path -LiteralPath $htmlPath -PathType Leaf)) { throw "HTML was not produced at $htmlPath" }

    Write-Host 'Opening the sample in your browser. Press Ctrl+C to stop the server.'
    & emrun $htmlPath
    if ($LASTEXITCODE -ne 0) { throw "emrun failed (exit code $LASTEXITCODE)." }
}
finally {
    Pop-Location
}
