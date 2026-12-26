param(
    [switch]$TrustLocally
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$exePath = Join-Path $root "build\Release\floppaminer.exe"
$certSubject = "CN=FloppaMiner Dev Self-Signed Not Publicly Trusted"
$certStorePath = "Cert:\CurrentUser\My"

if (-not (Test-Path $exePath)) {
    throw "floppaminer.exe not found at $exePath -- build it first (cmake --build build --config Release)."
}

$cert = Get-ChildItem $certStorePath -CodeSigningCert | Where-Object { $_.Subject -eq $certSubject } | Select-Object -First 1
if (-not $cert) {
    Write-Host "No existing signing certificate found -- creating one (self-signed, local only)..."
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $certSubject -CertStoreLocation $certStorePath `
        -KeyUsage DigitalSignature -FriendlyName "FloppaMiner Dev Code Signing"
}

if ($TrustLocally) {
    $tempCer = Join-Path $env:TEMP "floppaminer_signing.cer"
    Export-Certificate -Cert $cert -FilePath $tempCer | Out-Null
    $anyFailed = $false
    foreach ($store in @("Cert:\CurrentUser\Root", "Cert:\CurrentUser\TrustedPublisher")) {
        if (Get-ChildItem $store | Where-Object { $_.Thumbprint -eq $cert.Thumbprint }) { continue }
        try {
            Import-Certificate -FilePath $tempCer -CertStoreLocation $store -ErrorAction Stop | Out-Null
            Write-Host "Trusted in $store."
        } catch {
            $anyFailed = $true
            Write-Host "Could not add to $store automatically: $($_.Exception.Message)"
        }
    }
    if ($anyFailed) {
        Write-Host "Windows requires an interactive prompt for Trusted Root/Publisher changes -- double-click this file yourself to finish: $tempCer"
    } else {
        Remove-Item $tempCer -ErrorAction SilentlyContinue
        Write-Host "Certificate trusted for your Windows account (CurrentUser only -- no effect on any other machine)."
    }
}

$signtool = Get-ChildItem "C:\Program Files (x86)\Windows Kits\10\bin\*\x64\signtool.exe" -ErrorAction SilentlyContinue |
    Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
if (-not $signtool) {
    throw "signtool.exe not found under Windows Kits -- install the Windows SDK (it's normally already present, since this project builds with MSVC)."
}

& $signtool sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 /sha1 $cert.Thumbprint $exePath
if ($LASTEXITCODE -ne 0) {
    Write-Host "Timestamped signing failed (exit $LASTEXITCODE) -- retrying without a timestamp server..."
    & $signtool sign /fd SHA256 /sha1 $cert.Thumbprint $exePath
    if ($LASTEXITCODE -ne 0) { throw "signtool failed (exit $LASTEXITCODE)." }
}

Write-Host "Signed: $exePath"
Write-Host "Reminder: self-signed, not a trusted CA. Only shows as trusted where the cert has been imported (-TrustLocally does that for this account); does not by itself stop AV heuristics aimed at mining software."
