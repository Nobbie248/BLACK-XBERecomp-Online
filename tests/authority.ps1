param([string]$Prefix="out/authority",[switch]$Faults)
$ErrorActionPreference="Stop"
$server=Get-Content "$Prefix-host.log"
$client=Get-Content "$Prefix-guest.log"
function Get-SpawnKeys($lines){
    foreach($line in $lines){
        if($line -match '^spawn \w+ wave \d+ key (\w+) actor '){$Matches[1]}
    }
}
$issued=@(Get-SpawnKeys $server)
$seen=@(Get-SpawnKeys $client)
if($issued.Count -lt 5){throw "Too few host encounters"}
if(($issued|Sort-Object -Unique).Count -ne $issued.Count){throw "Duplicate server wave"}
$diff=Compare-Object ($issued|Sort-Object -Unique) ($seen|Sort-Object -Unique)
if($diff){throw "Spawn mismatch $($diff|Out-String)"}
foreach($key in $issued){
    if(($server -match "^host death $key$") -and @($client -match "^remote death $key ").Count -ne 1){throw "Death mismatch $key"}
    if(($server -match "^host retire $key ") -and @($client -match "^guest retire $key ").Count -ne 1){throw "Release mismatch $key"}
}
if(!($server -match '^host accepts trigger 5039c59a wave 0$')){throw "Missing client trigger"}
if($Faults){
    foreach($pattern in '^guest accepted 5039d1eb wave 0 active 0$','^fixture local release 5039c59a','^roster release 5039cbd3'){
        if(!($client -match $pattern)){throw "Missing $pattern"}
    }
    $released=($client|Select-String '^fixture local release 5039c59a state 4').LineNumber
    $copies=($client|Select-String '^spawn 5039c59a wave 0 ').LineNumber
    if($copies.Count -ne 2 -or $copies[0] -ge $released -or $copies[1] -le $released){throw "No ordered replacement"}
    if($seen.Count -ne $issued.Count+1){throw "Expected one replacement"}
}elseif($seen.Count -ne $issued.Count){throw "Unexpected extra client spawn"}
Write-Output "PASS $($issued.Count) host waves matched, $(@($server -match '^host death ').Count) deaths, $(@($server -match '^host retire ').Count) releases"
