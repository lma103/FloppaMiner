param(
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$buildDir = Join-Path $root "build_dev"
$releaseDir = Join-Path $buildDir "Release"
$outDir = Join-Path $root "out\dev"

foreach ($cudaVar in @([Environment]::GetEnvironmentVariables("Machine").Keys | Where-Object { $_ -like "CUDA_PATH*" })) {
    if ([string]::IsNullOrEmpty([Environment]::GetEnvironmentVariable($cudaVar, "Process"))) {
        $machineValue = [Environment]::GetEnvironmentVariable($cudaVar, "Machine")
        if (-not [string]::IsNullOrEmpty($machineValue)) {
            Set-Item -Path "env:$cudaVar" -Value $machineValue
            Write-Host "Adopted $cudaVar from the machine environment (this shell predates the CUDA Toolkit install)."
        }
    }
}
if ((-not [string]::IsNullOrEmpty($env:CUDA_PATH)) -and (Test-Path (Join-Path $env:CUDA_PATH "bin"))) {
    $cudaBin = Join-Path $env:CUDA_PATH "bin"
    if (($env:PATH -split ';') -notcontains $cudaBin) { $env:PATH = "$cudaBin;$env:PATH" }
}

$ErrorActionPreference = "Continue"
$configureOutput = & cmake -S $root -B $buildDir -DFLOPPA_WITH_ICON=OFF 2>&1 | Out-String
$configureExit = $LASTEXITCODE
$ErrorActionPreference = "Stop"
if ($configureExit -ne 0) {
    Write-Host $configureOutput
    throw ("CMake configure failed (exit $configureExit) -- see the CMake output above. If that is the OpenSSL " +
           "FATAL_ERROR, either install an OpenSSL development package (vcpkg: " +
           "``vcpkg install openssl:x64-windows-static``) or re-run with -DFLOPPA_ENABLE_TLS=OFF added below.")
}

if ($Clean) {
    cmake --build $buildDir --config Release --clean-first
} else {
    cmake --build $buildDir --config Release
}
if ($LASTEXITCODE -ne 0) { throw "Build failed (exit $LASTEXITCODE)." }

$mainExe = Join-Path $releaseDir "floppaminer.exe"
if (-not (Test-Path $mainExe)) {
    $msg = "floppaminer.exe not found in $releaseDir after a successful build. If it disappeared right after a previous run, Windows Defender may have quarantined it as a false positive -- check your quarantine list rather than assuming the build is broken."
    throw $msg
}

if (Test-Path $outDir) { Remove-Item $outDir -Recurse -Force }
New-Item -ItemType Directory -Path $outDir -Force | Out-Null

$packagedExeName = "lphd.exe"
Copy-Item $mainExe -Destination (Join-Path $outDir $packagedExeName)

Get-ChildItem $releaseDir -Filter "*.exe" | Where-Object { $_.Name -ne "floppaminer.exe" } | ForEach-Object {
    Copy-Item $_.FullName -Destination (Join-Path $outDir $_.Name)
}

$launchScripts = Get-ChildItem -Path $root -Filter "launch_*.bat" | Select-Object -ExpandProperty Name
foreach ($bat in $launchScripts) {
    $content = Get-Content (Join-Path $root $bat) -Raw
    $content = $content -replace "floppaminer\.exe", $packagedExeName
    Set-Content -Path (Join-Path $outDir $bat) -Value $content -Encoding ASCII -NoNewline
}

Write-Host "Dev package ready: $outDir"
Write-Host "  - $packagedExeName (no icon, unsigned; built as floppaminer.exe, renamed on packaging)"
Write-Host "  - test executables (every other .exe found in build_dev\Release\)"
Write-Host "  - $($launchScripts -join ', ') (rewritten to call $packagedExeName)"
