param(
    [switch]$Clean,
    [switch]$NoTls,
    [switch]$RequireTls,
    [switch]$RequireCuda,
    [switch]$WithGui,
    [switch]$NoGui
)

$ErrorActionPreference = "Stop"
if ($WithGui -and $NoGui) { throw "-WithGui and -NoGui cannot be used together." }
$buildGui = -not $NoGui
$root = $PSScriptRoot
$buildDir = Join-Path $root "build_release"
$releaseDir = Join-Path $buildDir "Release"
$outDir = Join-Path $root "out\release"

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

function Invoke-Configure {
    param([string]$TlsSetting)
    $ErrorActionPreference = "Continue"
    $guiSetting = if ($buildGui) { "ON" } else { "OFF" }
    $out = & cmake -S $root -B $buildDir "-DFLOPPA_ENABLE_TLS=$TlsSetting" "-DFLOPPA_BUILD_TESTS=OFF" "-DFLOPPA_BUILD_GUI=$guiSetting" 2>&1 | Out-String
    return [pscustomobject]@{ ExitCode = $LASTEXITCODE; Output = $out }
}

$tlsEnabled = $true
if ($NoTls) {
    $tlsEnabled = $false
    Write-Warning "-NoTls given: building a package with no TLS support at all."
} else {
    $configure = Invoke-Configure "ON"
    if ($configure.ExitCode -ne 0) {
        $looksLikeMissingOpenSsl = $configure.Output -match "FLOPPA_ENABLE_TLS" -or $configure.Output -match "OpenSSL"
        if (-not $looksLikeMissingOpenSsl) {
            Write-Host $configure.Output
            throw "CMake configure failed (exit $($configure.ExitCode)) -- see the CMake output above."
        }
        if ($RequireTls) {
            Write-Host $configure.Output
            throw ("-RequireTls given and OpenSSL was not found. Install OpenSSL's *development* package " +
                   "(headers + import libraries -- Git's bundled openssl.exe is not enough), or drop -RequireTls " +
                   "to get a clearly-labelled no-TLS package instead.")
        }
        $tlsEnabled = $false
        Write-Host ""
        Write-Warning ("OpenSSL was not found, so this package will be built WITHOUT TLS.")
        Write-Host @"
  What that means:
    * --tls and stratum+ssl:// URLs will fail at runtime with a clear error.
    * A stratum+ssl:// pool, in the GUI or on the command line, cannot be
      reached, and failover cannot reach it.
    * Wallet address and job data travel in clear text on every pool it can
      still reach.

  The packaged executable is named FloppaMiner-no-tls.exe so the limitation is
  visible in the file itself. Do not publish it as a plain release.

  To build a real release with TLS, install an OpenSSL *development* package
  (headers + .lib import libraries -- the openssl.exe that ships with Git is
  not enough), then run this script again. Use -RequireTls to make a missing
  OpenSSL a hard failure instead of this fallback.

"@
    }
}

if (-not $tlsEnabled) {
    $cachePath = Join-Path $buildDir "CMakeCache.txt"
    if (Test-Path $cachePath) { Remove-Item $cachePath -Force }
    $configure = Invoke-Configure "OFF"
    if ($configure.ExitCode -ne 0) {
        Write-Host $configure.Output
        throw "CMake configure failed (exit $($configure.ExitCode)) -- see the CMake output above."
    }
}

if ($Clean) {
    cmake --build $buildDir --config Release --target floppaminer --clean-first
} else {
    cmake --build $buildDir --config Release --target floppaminer
}
if ($LASTEXITCODE -eq 0 -and $buildGui) {
    cmake --build $buildDir --config Release --target floppaminer_gui
}
if ($LASTEXITCODE -ne 0) {
    throw ("Build failed (exit $LASTEXITCODE) -- see the output above. If it mentions a CUDA Toolkit directory " +
            "that does not exist, the Toolkit is installed but no CUDA_PATH_V<major>_<minor> variable could be " +
            "found for it: open a new terminal, or reconfigure with -DFLOPPA_ENABLE_CUDA=OFF to package an " +
            "OpenCL-only build.")
}

$buildInfoPath = Join-Path $buildDir "BUILD-INFO.txt"
$cudaEnabled = $false
if (Test-Path $buildInfoPath) {
    $cudaEnabled = (Select-String -Path $buildInfoPath -Pattern "CUDA backend .* yes" -Quiet) -eq $true
}
if (-not $cudaEnabled) {
    if ($RequireCuda) {
        throw ("-RequireCuda given but this build has no CUDA backend. Install the CUDA Toolkit " +
               "(nvcc must be findable at configure time) and run this again.")
    }
    Write-Host ""
    Write-Warning "No CUDA backend in this build: it CANNOT MINE on any Nvidia GPU."
    Write-Host @"
  An Nvidia card will be claimed by OpenCL instead, and Nvidia's OpenCL driver
  caps a single allocation at about a quarter of VRAM -- well under the
  multi-gigabyte DAG KawPow and Etchash need. The failure is a hard error at
  the DAG build step, on every current epoch, on every Nvidia card. There is
  no runtime workaround.

  This is fine if the package is only for AMD or Intel GPUs. If it is going to
  anyone with an Nvidia card, install the CUDA Toolkit on this machine and
  re-run. Use -RequireCuda to make a missing toolkit a hard failure instead of
  this warning.

"@
}

$mainExe = Join-Path $releaseDir "floppaminer.exe"
if (-not (Test-Path $mainExe)) {
    $msg = "floppaminer.exe not found in $releaseDir after a successful build. If it disappeared right after a previous run, Windows Defender may have quarantined it as a false positive -- check your quarantine list rather than assuming the build is broken."
    throw $msg
}

function Remove-OutputDirectory {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path -ErrorAction SilentlyContinue)) { return }
    for ($attempt = 1; $attempt -le 5; $attempt++) {
        try {
            Remove-Item -LiteralPath $Path -Recurse -Force -ErrorAction Stop
            return
        } catch {
            if ($attempt -eq 5) {
                throw ("Could not clear $Path (still locked after $attempt attempts): $($_.Exception.Message)`n" +
                       "  This is very likely Windows Defender holding the previously-packaged .exe while it " +
                       "scans it -- mining software is flagged on behaviour, and this project has hit that " +
                       "false positive before. Close anything running from that folder, wait a few seconds, or " +
                       "add an exclusion for it, then run this again.")
            }
            Start-Sleep -Seconds 2
        }
    }
}
Remove-OutputDirectory $outDir
New-Item -ItemType Directory -Path $outDir -Force | Out-Null

$packagedExeName = "FloppaMiner.exe"
Copy-Item $mainExe -Destination (Join-Path $outDir $packagedExeName)
if ($buildGui) {
    $guiExe = Join-Path $releaseDir "floppaminer-gui.exe"
    if (-not (Test-Path $guiExe)) { throw "floppaminer-gui.exe not found in $releaseDir after a successful build." }
    Copy-Item $guiExe -Destination (Join-Path $outDir "FloppaMiner-GUI.exe")
    Copy-Item (Join-Path $root "docs\GUI.md") -Destination (Join-Path $outDir "GUI.md")
}

if (Test-Path $buildInfoPath) { Copy-Item $buildInfoPath -Destination (Join-Path $outDir "BUILD-INFO.txt") }

if ($cudaEnabled) {
    $cudaBin = $null
    if ($env:CUDA_PATH -and (Test-Path "$env:CUDA_PATH")) { $cudaBin = $env:CUDA_PATH }
    if (-not $cudaBin) {
        $cudaBin = (Get-ChildItem "C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA" -Directory -ErrorAction SilentlyContinue |
                    Sort-Object Name -Descending | Select-Object -First 1).FullName
    }
    $copied = @()
    $linkedNvrtcList = Join-Path $buildDir "nvrtc_runtime_dlls.txt"
    if (Test-Path $linkedNvrtcList) {
        foreach ($name in @(Get-Content $linkedNvrtcList | Where-Object { $_.Trim() -ne "" })) {
            $dll = Join-Path $releaseDir $name.Trim()
            if (-not (Test-Path $dll)) {
                throw "The build delay-loads $($name.Trim()), but it is missing next to floppaminer.exe in $releaseDir."
            }
            Copy-Item $dll -Destination $outDir
            $copied += $name.Trim()
        }
    } else {
        foreach ($pattern in @("nvrtc64_*_0.dll", "nvrtc-builtins64_*.dll")) {
            $dll = Get-ChildItem -Path $releaseDir -Filter $pattern -ErrorAction SilentlyContinue | Select-Object -First 1
            if (-not $dll -and $cudaBin) {
                $dll = Get-ChildItem -Path (Join-Path $cudaBin "bin") -Filter $pattern -Recurse -ErrorAction SilentlyContinue |
                       Select-Object -First 1
            }
            if ($dll) {
                Copy-Item $dll.FullName -Destination $outDir
                $copied += $dll.Name
            }
        }
    }
    if ($copied.Count -eq 2) {
        Write-Host "  (bundled CUDA runtime compiler: $($copied -join ', '))"
    } else {
        Write-Warning ("Could not find both NVRTC DLLs to bundle (found: $($copied -join ', ')). " +
                       "Nvidia users of this package will need the CUDA Toolkit installed, or KawPow will fail at " +
                       "its first period change. Looked under: $cudaBin")
    }
}

Copy-Item (Join-Path $root "README.md") -Destination $outDir
Copy-Item (Join-Path $root "THIRD_PARTY_NOTICES.md") -Destination $outDir
Copy-Item (Join-Path $root "docs\CONFIGURATION.md") -Destination $outDir
$licenseDir = Join-Path $outDir "LICENSES"
New-Item -ItemType Directory -Path $licenseDir -Force | Out-Null
$licenseFiles = [ordered]@{
    "RandomX-BSD-3-Clause.txt"         = "third_party\RandomX\LICENSE"
    "nlohmann-json-MIT.txt"            = "third_party\nlohmann\LICENSE.MIT"
    "OpenCL-ICD-Loader-Apache-2.0.txt" = "third_party\OpenCL-ICD-Loader\LICENSE"
    "OpenCL-Headers-Apache-2.0.txt"    = "third_party\OpenCL-Headers\LICENSE"
}
foreach ($name in $licenseFiles.Keys) {
    $source = Join-Path $root $licenseFiles[$name]
    if (-not (Test-Path $source)) { throw "License file missing, the package would violate its terms: $source" }
    Copy-Item $source -Destination (Join-Path $licenseDir $name)
}
if ($buildGui) {
    $fltkLicense = Join-Path $root "third_party\FLTK\COPYING"
    if (-not (Test-Path $fltkLicense)) { throw "License file missing, the package would violate its terms: $fltkLicense" }
    Copy-Item $fltkLicense -Destination (Join-Path $licenseDir "FLTK-LGPL-2.0-with-exception.txt")
}
$adlNotice = Get-Content (Join-Path $root "third_party\AMD-ADL-SDK\include\adl_sdk.h") -TotalCount 21 |
             ForEach-Object { $_ -replace '^//\s?', '' }
Set-Content -Path (Join-Path $licenseDir "AMD-ADL-SDK-MIT.txt") -Value $adlNotice -Encoding ASCII
if ($cudaEnabled) {
    $cudaEula = if ($cudaBin) { Join-Path $cudaBin "EULA.txt" } else { $null }
    if ($cudaEula -and (Test-Path $cudaEula)) {
        Copy-Item $cudaEula -Destination (Join-Path $licenseDir "NVIDIA-CUDA-Toolkit-EULA.txt")
    } else {
        Write-Warning "CUDA build, but the CUDA Toolkit EULA.txt was not found: add it to LICENSES before distributing the NVRTC DLLs."
    }
}
if ($tlsEnabled) {
    $opensslLicense = $null
    $cacheFile = Join-Path $buildDir "CMakeCache.txt"
    $includeLine = Select-String -Path $cacheFile -Pattern "^OPENSSL_INCLUDE_DIR:PATH=(.+)$" | Select-Object -First 1
    if ($includeLine) {
        $opensslRoot = Split-Path -Parent $includeLine.Matches[0].Groups[1].Value
        foreach ($candidate in @("share\openssl\copyright", "LICENSE.txt", "LICENSE")) {
            $path = Join-Path $opensslRoot $candidate
            if (Test-Path $path) { $opensslLicense = $path; break }
        }
    }
    if (-not $opensslLicense) {
        throw ("TLS build, but the OpenSSL license text was not found next to the OpenSSL CMake used " +
               "(looked for share\openssl\copyright, LICENSE.txt, LICENSE under the parent of OPENSSL_INCLUDE_DIR). " +
               "The package would ship a statically linked OpenSSL without its license.")
    }
    Copy-Item $opensslLicense -Destination (Join-Path $licenseDir "OpenSSL-Apache-2.0.txt")
}

if (-not $tlsEnabled) {
    Rename-Item -Path (Join-Path $outDir $packagedExeName) -NewName "FloppaMiner-no-tls.exe"
    $packagedExeName = "FloppaMiner-no-tls.exe"
}

Write-Host ""
Write-Host "Release package ready: $outDir"
Write-Host "  - $packagedExeName (no test executables; built as floppaminer.exe, renamed on packaging)"
Write-Host "  - BUILD-INFO.txt (what this binary actually supports)"
Write-Host "  - README.md, CONFIGURATION.md, THIRD_PARTY_NOTICES.md, LICENSES\"
if ($buildGui) { Write-Host "  - FloppaMiner-GUI.exe + GUI.md (desktop interface; starts the engine in the same folder)" } else { Write-Warning "  - No GUI in this package (-NoGui): the engine is started from the command line only." }
Write-Host "  - No .bat launchers"
if ($cudaEnabled) { Write-Host "  - nvrtc64_*.dll + nvrtc-builtins64_*.dll (CUDA runtime compiler, needed on Nvidia)" }
Write-Host "  - Test-only seams (FLOPPA_TESTING): not compiled in"
if ($cudaEnabled) {
    Write-Host "  - CUDA backend (Nvidia): yes"
} else {
    Write-Warning "  - CUDA backend (Nvidia): NO -- this package cannot mine on Nvidia GPUs."
}
if ($tlsEnabled) {
    Write-Host "  - TLS: yes (--tls and stratum+ssl:// work)"
} else {
    Write-Warning "  - TLS: NO. --tls and stratum+ssl:// will fail at runtime in this package."
}
