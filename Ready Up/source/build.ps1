param(
    [string]$Zig = "zig"
)

$ErrorActionPreference = "Stop"

$srcDir  = Split-Path -Parent $MyInvocation.MyCommand.Path
$modRoot = Split-Path -Parent $srcDir
$outDir  = Join-Path $modRoot "native"
$outDll  = Join-Path $outDir "high_ready_stance.dll"
$srcFile = Join-Path $srcDir "high_ready_stance.c"

if (-not (Test-Path $outDir)) {
    New-Item -ItemType Directory -Path $outDir -Force | Out-Null
}

$argsList = @(
    "cc",
    "-target", "x86_64-windows-gnu",
    "-shared",
    "-O2",
    "-s",
    "-ffunction-sections",
    "-fdata-sections",
    "-Wl,--gc-sections",
    "-DNDEBUG",
    "-Wall", "-Wextra", "-Werror",
    "-I$srcDir",
    "-o", $outDll,
    $srcFile,
    "-luser32", "-lkernel32"
)

Write-Host "[build] $Zig $($argsList -join ' ')"
& $Zig @argsList
if ($LASTEXITCODE -ne 0) {
    throw "zig cc failed with exit code $LASTEXITCODE"
}

foreach ($ext in @(".lib", ".pdb")) {
    $artifact = [System.IO.Path]::ChangeExtension($outDll, $ext)
    if (Test-Path $artifact) {
        Remove-Item -Force $artifact
    }
}

Write-Host "[build] Built $outDll"
