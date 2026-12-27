param([string]$Prefix="out/native")
$ErrorActionPreference="Stop"
$server=Get-Content "$Prefix-host.log"
$client=Get-Content "$Prefix-guest.log"
if(($server+$client) -match '^fixture |^p2 lock |^threat '){throw 'Unexpected forced combat or scoring'}
foreach($seat in 1,2) {
    if(!($server -match "^target .+ seat $seat$")){throw "Missing P$seat selection"}
    $log=if($seat -eq 1){$server}else{$client}
    $damaged=@($log|Where-Object {$_ -match '^eyes .* health (\S+)$' -and [double]$Matches[1] -lt 1200})
    if(!$damaged.Count){throw "No damage observed on P$seat"}
    Write-Output "PASS P$seat selected and took damage"
}
$shots=@($server -match '^shooting P2 ')
if(!$shots.Count){throw 'No native shots at P2'}
foreach($shot in $shots){
    if(@($client -eq $shot.Replace('shooting P2','remote shot')).Count -ne 1){throw "Unmatched $shot"}
}
Write-Output "PASS $($shots.Count) shots at P2 matched by shooter and event"
