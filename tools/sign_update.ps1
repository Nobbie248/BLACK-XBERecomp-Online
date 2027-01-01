# Run under PowerShell 7 after building and packaging. Increment version in
# updates.cpp before each public release. Never publish a local DLL or receipt.
param([string]$BuildDir = "$PSScriptRoot/../out/build/release")
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot
$source=Get-Content "$root/src/common/updates.cpp" -Raw
if($source -notmatch 'constexpr unsigned version = (\d+);'){throw 'Missing release version'}
$version=[uint32]$Matches[1]
$exe=Join-Path $BuildDir 'BLACK.exe'
$sha=[Convert]::FromHexString((Get-FileHash $exe -Algorithm SHA256).Hash)
$key=[Security.Cryptography.CngKey]::Open('BLACK-sillywilly-release-v1')
$signer=[Security.Cryptography.ECDsaCng]::new($key)
try {
    [byte[]]$data=[BitConverter]::GetBytes($version)+$sha
    $sig=$signer.SignData($data,[Security.Cryptography.HashAlgorithmName]::SHA256)
    if($sig.Length -ne 64){throw 'Invalid signature length'}
    $temp=Join-Path "$root/out" ([IO.Path]::GetRandomFileName())
    try {
        [IO.File]::WriteAllBytes($temp,[byte[]]($data+$sig))
        python "$PSScriptRoot/verify_update.py" $version "$root/out/BLACK.zip" $temp --exe $exe --embed
        if($LASTEXITCODE -ne 0){throw 'Release audit failed. Existing manifest unchanged.'}
        [IO.File]::Move($temp,"$root/out/update.bin",$true)
    } finally {
        [IO.File]::Delete($temp)
    }
} finally {
    $signer.Dispose()
    $key.Dispose()
}
