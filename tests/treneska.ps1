param([string]$Root="$PSScriptRoot/../out")
$ErrorActionPreference='Stop'
foreach($role in 'host','guest'){
    $trace=Get-Content "$Root/$role/combat.log" -Raw
    if(!$trace -or $trace -notmatch 'mission reset 1\b' -or $trace -match 'mission reset 2\b' -or
       [regex]::Match($trace,'goal 0 id .*').Value -notlike 'goal 0 id f11c000 8c6cc975 *'){
        throw "$role did not start directly in Treneska"
    }
    if($trace -notmatch 'Veblensk skin 8[0-9a-f]{7} mesh 8[0-9a-f]{7}' -or
       $trace -notmatch 'standalone ' -or [regex]::Matches($trace,'peer pose ').Count -lt 5){
        throw "$role missing physical ally mesh or active pose updates"
    }
    Write-Output "PASS $role direct Treneska load and ally pose updates"
}
