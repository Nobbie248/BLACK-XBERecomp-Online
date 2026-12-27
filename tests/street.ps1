param([string]$Prefix="$(Split-Path $PSScriptRoot)/out/street")
$ErrorActionPreference='Stop'
$h=Get-Content "$Prefix-host.log"
$g=Get-Content "$Prefix-guest.log"
if(($h+$g) -match '^fixture '){throw 'Injected combat fixture detected'}
if(!($h -match '^eyes ') -or ($h -match '^eyes ' -notmatch ' -4.34 1.12 52.96 health 1200.00')){throw 'P1 left the starting room or took damage'}
if(!($g -match '^sent gun 0 -16\.') -or !($g -match '^guest hit 5039c59a ') -or !($h -match '^host hit 5039c59a ')){throw 'No P2 pistol hit from the parking area'}
if(@($h -eq 'host death 5039c59a').Count -ne 1 -or @($g -match '^remote death 5039c59a state [12]$').Count -ne 1){throw 'Parking enemy death mismatch'}
$hp=$g -match '^eyes .* -16.00 .* 67.30 health ' | ForEach-Object {[double]($_ -split ' ')[-1]} | Measure-Object -Minimum
if(!$hp.Count -or $hp.Minimum -ge 1200 -or !($h -match '^shooting P2 5039c59a ') -or !($g -match '^remote shot 5039c59a ')){throw 'No return fire or P2 damage'}
"PASS P2 took damage to $($hp.Minimum) and killed the parking soldier while P1 remained at spawn"
$removed=@($h -match '^host retire .* state 4')
if(!$removed.Count){throw 'No script exits'}
foreach($row in $removed){
    if(@($g -eq $row.Replace('host ','guest ')).Count -ne 1){throw "Unmatched exit $row"}
}
"PASS $($removed.Count) native releases matched"
$clips=foreach($line in ($g -match '^mob ')){
    $fields=$line.Split(' ')
    if($fields[1] -eq '5039c59a' -and ($h -match "^mob 5039c59a .* clip $($fields[-1])$")){$fields[-1]}
}
$distinct=@($clips|Sort-Object -Unique)
if($distinct.Count -lt 2 -or !($g -match 'clip SH_AR_S_MOV')){throw 'Missing animation changes'}
"PASS guest observed movement and $($distinct.Count) distinct shared clips on the parking soldier"
