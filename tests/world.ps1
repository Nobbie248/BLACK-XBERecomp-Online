param([switch]$RequireProps,[switch]$RequireKills)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot
$logs=@{}
foreach($side in 'host','guest'){
    $logs[$side]=Get-Content "$root/out/smoke-$side/combat.log"
}
$kills=@($logs.host | Where-Object {$_ -match '^host death '} | ForEach-Object {($_ -split ' ')[2]})
$received=@($logs.guest | Where-Object {$_ -match '^remote death .* state [12]$'} | ForEach-Object {($_ -split ' ')[2]})
$actual=@($logs.guest | Where-Object {$_ -match '^guest kill '} | ForEach-Object {($_ -split ' ')[2]})
if($RequireKills -and $kills.Count -lt 2){throw 'Expected at least two host deaths'}
if($kills.Count -ne $received.Count -or $received.Count -ne $actual.Count){throw "Death counts diverged. Host $($kills.Count), replay $($received.Count), native $($actual.Count)"}
foreach($id in $kills){
    if(@($actual -eq $id).Count -ne 1 -or @($received -eq $id).Count -ne 1){throw "Unmatched death $id"}
}
Write-Output "PASS $($kills.Count) host deaths matched native guest kills by spawn and wave"
foreach($side in 'host','guest'){
    $other=if($side -eq 'host'){'guest'}else{'host'}
    $fixtures=@($logs[$side] -match '^prop fixture ')
    if($RequireProps -and $fixtures.Count -ne 2){throw "$side expected two breakable fixtures"}
    foreach($line in $fixtures){
        if($line -notmatch '^prop fixture (\w+) type (\d+) part (\d+) destroyed$'){throw "Unexpected fixture $line"}
        $pattern="^prop applied $($Matches[1]) type $($Matches[2]) part $($Matches[3]) stage [0-9]+ -> ffffffff "
        if(@($logs[$other] -match $pattern).Count -ne 1){throw "$other missing or duplicate destruction for $line"}
    }
    if($fixtures.Count){Write-Output "PASS $side destroyed $($fixtures.Count) parts confirmed removed once on $other"}
}
