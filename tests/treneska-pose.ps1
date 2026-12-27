param([string]$Root="$PSScriptRoot/../out")
$ErrorActionPreference='Stop'
& "$PSScriptRoot/treneska.ps1" -Root $Root
foreach($role in 'host','guest'){
    $trace=Get-Content "$Root/$role/combat.log" -Raw
    if($trace -notmatch 'remote reload ee85dd38 .*SH_AR_U_101' -or
       $trace -notmatch 'grip 0\.\d+ .*upper SH_AR_U_101 frame [56]\d\.' -or
       $trace -notmatch 'grip 1\.000 error 0\.00[0-4]\d upper SH_AR_U_101 frame (7[4-9]|8[0-2])\.'){
        throw "$role missing suppressed pistol reload and grip recovery"
    }
    foreach($pattern in 'rig 0 1\.\d+ SH_AR_S_MOV','rig 1 1\.[01]\d+ SH_AR_C_16[01]','rig 1 1\.[01]\d+ SH_AR_C_001','rig 0 1\.\d+ SH_AR_S_001'){
        if([regex]::Matches($trace,$pattern).Count -lt 2){throw "$role missing pose samples for $pattern"}
    }
    Write-Output "PASS $role standing and crouched movement and idle"
    Write-Output "PASS $role suppressed pistol reload and support hand recovery"
}
