[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$embeddedPath = Join-Path $root 'src\AgxShaderSource.inl'
$policyPath = Join-Path $root 'src\AgxPolicy.h'

$embeddedText = [IO.File]::ReadAllText($embeddedPath)
$match = [regex]::Match(
    $embeddedText,
    'R"SPATCH_HLSL\((?<hlsl>.*?)\)SPATCH_HLSL";',
    [Text.RegularExpressions.RegexOptions]::Singleline)
if (-not $match.Success) {
    throw 'The AgX raw shader string was not found in AgxShaderSource.inl.'
}
$hlsl = $match.Groups['hlsl'].Value
if ([string]::IsNullOrWhiteSpace($hlsl)) {
    throw 'The AgX raw shader string in AgxShaderSource.inl is empty.'
}

# The embedded source is the ground truth; the identity contract in AgxPolicy.h
# pins the exact stock shader this replacement may substitute for. Fail closed
# if either side of that contract drifts out of sync with the source.
$policyText = [IO.File]::ReadAllText($policyPath)
foreach ($marker in @(
        'kFinalPreHudPixelShaderHash = 0x67843125',
        'kFinalPreHudPixelShaderSize = 1852',
        'SPATCH_AGX_EXPOSURE',
        'SPATCH_AGX_STRENGTH',
        'SPATCH_AGX_FULL_STRENGTH',
        'SPATCH_AGX_LOOK',
        'SPATCH_AGX_DEBUG_BLOOM')) {
    if ($policyText -notlike "*$marker*") {
        throw "The AgX identity/compile contract is missing from AgxPolicy.h: $marker"
    }
    if ($marker -like 'SPATCH_AGX*' -and $hlsl -notlike "*$marker*") {
        throw "The AgX shader source no longer consumes the macro: $marker"
    }
}

function Find-Fxc {
    $kitsRoot = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
    if (-not (Test-Path -LiteralPath $kitsRoot)) {
        throw 'The Windows SDK shader compiler (fxc.exe) was not found.'
    }
    foreach ($version in Get-ChildItem -LiteralPath $kitsRoot -Directory |
        Where-Object { $_.Name -match '^\d+\.\d+' } |
        Sort-Object { [version]$_.Name } -Descending) {
        $candidate = Join-Path $version.FullName 'x64\fxc.exe'
        if (Test-Path -LiteralPath $candidate) {
            return $candidate
        }
    }
    throw 'The x64 Windows SDK shader compiler (fxc.exe) was not found.'
}

$fxc = Find-Fxc
$validationParent = [IO.Path]::GetFullPath(
    (Join-Path $root 'build\agx-shader-validation'))
$validationRoot = [IO.Path]::GetFullPath((Join-Path $validationParent (
            'run-{0}-{1}' -f $PID, [Guid]::NewGuid().ToString('N'))))
if (-not $validationRoot.StartsWith(
        $validationParent + [IO.Path]::DirectorySeparatorChar,
        [StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing unsafe AgX validation path: $validationRoot"
}
New-Item -ItemType Directory -Force -Path $validationRoot | Out-Null
try {
    $hlslPath = Join-Path $validationRoot 'SPatchTonemapping.hlsl'
    [IO.File]::WriteAllText(
        $hlslPath,
        $hlsl,
        [Text.UTF8Encoding]::new($false))

    # SPATCH_AGX_DEBUG_BLOOM=0 is the shipped image and must compile to the
    # same object as before the diagnostic existed; the other three modes
    # replace the frame with a bloom visualisation and are compiled here so no
    # mode can ship broken.
    foreach ($mode in 0, 1, 2, 3) {
        $modeOutput = & $fxc /nologo /T ps_4_0 /E main /O3 /WX `
            /D SPATCH_AGX_EXPOSURE=1 /D SPATCH_AGX_STRENGTH=1 `
            /D SPATCH_AGX_FULL_STRENGTH=1 /D SPATCH_AGX_LOOK=1 `
            /D "SPATCH_AGX_DEBUG_BLOOM=$mode" `
            /Fo (Join-Path $validationRoot "agx$mode.cso") $hlslPath 2>&1
        if ($LASTEXITCODE -ne 0) {
            throw ("The embedded AgX shader failed fxc validation at " +
                "SPATCH_AGX_DEBUG_BLOOM=$mode :`n$modeOutput")
        }
    }
    # The runtime compiles exactly one variant at startup: full-strength,
    # neutral-exposure, MediumHigh, and the diagnostic off. Compiling that
    # variant here proves the embedded source is valid ps_4_0 with the
    # documented macro contract.
    $output = & $fxc /nologo /T ps_4_0 /E main /O3 /WX `
        /D SPATCH_AGX_EXPOSURE=1 /D SPATCH_AGX_STRENGTH=1 `
        /D SPATCH_AGX_FULL_STRENGTH=1 /D SPATCH_AGX_LOOK=1 `
        /D SPATCH_AGX_DEBUG_BLOOM=0 `
        /Fo (Join-Path $validationRoot 'agx.cso') $hlslPath 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "The embedded AgX shader failed fxc validation:`n$output"
    }
    Write-Host ("AGX-SHADER-VALIDATED bytes=" +
        (Get-Item -LiteralPath (Join-Path $validationRoot 'agx.cso')).Length)
} finally {
    Remove-Item -LiteralPath $validationRoot -Recurse -Force -ErrorAction SilentlyContinue
}
