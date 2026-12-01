#
# Release gate for the Windows build: every baked shader must carry DirectX BYTECODE, not HLSL
# source. Run it on the build tree, after `cmake --build build` and before packaging.
#
# WHY this gate exists at all: qsb reports a failed fxc compile and then silently stores the HLSL
# SOURCE instead of DXBC, and exits 0. The build succeeds, the installer is valid, the app launches,
# and the DirectX backend fails the same compile at run time - so the widget using that shader draws
# nothing. A blank panadapter waterfall shipped that way for three weeks on `development` with every
# CI job green (issue #210, fixed in #206).
#
# WHY the build tree and not the packaged artifact, unlike scripts/macos-verify-bundle.sh:
# qt6_add_shaders bakes these exact .qsb bytes into the executable's Qt resources. No packaging step
# can alter them, so the build tree is the artifact for this check.
#
# WHY Windows only: Qt adds qsb's -c (precompile) flag ONLY when the HOST is Windows -
# `if (arg_PRECOMPILE) / if (WIN32 AND NOT arg_NOHLSL)` in Qt6ShaderToolsMacros.cmake. On macOS and
# Linux nothing is precompiled and "HLSL 50" source in a .qsb is correct and harmless. Do not
# "generalise" this check to those hosts: it would fail a perfectly good build.
#
# Usage:
#   scripts/check-shader-precompile.ps1 [-BuildDir build] [-Model 50]
#
# Exit 0 when every shader is precompiled, 1 when any is not (all are reported), 2 when the check
# cannot run. Exit 2 is a failure on purpose: a gate that cannot run must not report success, which
# is the whole defect it is here to prevent.

[CmdletBinding()]
param(
    [string]$BuildDir = "build",
    [int]$Model = 50
)

$ErrorActionPreference = "Stop"

function Cannot-Check($message) {
    Write-Host "CANNOT CHECK: $message"
    exit 2
}

# qsb ships in Qt's bin directory with the qtshadertools module.
$qsb = $null
if ($env:QT_ROOT_DIR) {
    $candidate = Join-Path $env:QT_ROOT_DIR "bin\qsb.exe"
    if (Test-Path $candidate) { $qsb = $candidate }
}
if (-not $qsb) {
    $onPath = Get-Command qsb -ErrorAction SilentlyContinue
    if ($onPath) { $qsb = $onPath.Source }
}
if (-not $qsb) {
    Cannot-Check "qsb not found. Looked in `$env:QT_ROOT_DIR\bin and on PATH. Is the qtshadertools module installed?"
}

$qsbDir = Join-Path $BuildDir ".qsb"
if (-not (Test-Path $qsbDir)) {
    Cannot-Check "$qsbDir does not exist. Build first: cmake --build $BuildDir"
}

$packs = @(Get-ChildItem -Path $qsbDir -Filter *.qsb -Recurse -File)
if ($packs.Count -eq 0) {
    Cannot-Check "no .qsb files under $qsbDir. Did qt6_add_shaders run?"
}

# qsb --dump names each variant by its source type: "DXBC 50" once fxc has run, "HLSL 50" when only
# the source is stored. See qsb --help: -c "invokes fxc ... to store DXBC or DXIL instead of HLSL".
$wantBytecode = "DXBC $Model"
$wantSource = "HLSL $Model"
$failed = @()

foreach ($pack in $packs) {
    $dump = & $qsb --dump $pack.FullName 2>&1
    if ($LASTEXITCODE -ne 0) {
        Cannot-Check "qsb --dump failed on $($pack.FullName)"
    }
    $variants = $dump | Select-String -Pattern '^\s*Shader \d+:' | ForEach-Object { $_.Line.Trim() }
    $hasBytecode = $variants | Where-Object { $_ -match [regex]::Escape($wantBytecode) }
    $hasSource = $variants | Where-Object { $_ -match [regex]::Escape($wantSource) }

    $relative = Resolve-Path -Relative $pack.FullName
    if ($hasSource) {
        Write-Host "FAIL $relative - stores $wantSource source; fxc rejected this shader"
        $failed += $relative
    } elseif (-not $hasBytecode) {
        Write-Host "FAIL $relative - no $wantBytecode variant; shader models present: $($variants -join ', ')"
        $failed += $relative
    } else {
        Write-Host "ok   $relative"
    }
}

if ($failed.Count -gt 0) {
    Write-Host ""
    Write-Host "ERROR: $($failed.Count) of $($packs.Count) shader pack(s) are not precompiled to $wantBytecode."
    Write-Host "The app will fail to compile them at run time and the widgets using them will draw nothing."
    Write-Host "Look earlier in the BUILD log for the fxc error (e.g. 'error X3511') naming the shader."
    exit 1
}

Write-Host ""
Write-Host "All $($packs.Count) shader pack(s) precompiled to $wantBytecode."
exit 0
