param([string]$Prefix="out/duo")
$ErrorActionPreference='Stop'
$server=Get-Content "$Prefix-host.log"
$client=Get-Content "$Prefix-guest.log"
$both=@{}
$shots=@{}
foreach($line in $server){
    if($line -match '^spectating '){break}
    if($line -match '^choices (\w+) filter \d+ p1 (\S+) (\d) p2 (\S+) (\d) selected '){
        $both[$Matches[1]]=($Matches[3] -eq '1' -and $Matches[5] -eq '1')
    }
    if($line -match '^duel (\w+) id (\d+) seat 2 hp (\S+) down 0$'){
        if($both[$Matches[1]] -and [double]$Matches[3] -gt 0){
            $shots["remote shot $($Matches[1]) id $($Matches[2])"]=$true
        }
    }
}
if(!$shots.Count){throw 'No P2 shots with both players visible and host alive'}
$confirmed=0
foreach($line in $client){
    if($line -match '^spectating '){break}
    if($shots.ContainsKey($line)){$confirmed++}
    if($confirmed -and $line -match '^eyes .* health (\S+)$' -and [double]$Matches[1] -lt 1200){
        Write-Output "PASS P2 took damage with P1 alive. Matched $confirmed shared-sight shots before this health sample."
        exit 0
    }
}
throw 'Missing matched P2 shots and damage before first death'
