param([string]$Prefix="out/next")
$ErrorActionPreference="Stop"
$selection=@{}
$launch=@{}
foreach($role in "host","guest"){
    $log=Get-Content "$Prefix-$role-front.log"
    $saved=$false
    foreach($line in $log){
        if($line -match ' memcardmessage '){$saved=$true}
        if($saved -and !$selection[$role] -and $line -match '^(\d+) MissionModeSelect '){$selection[$role]=[long]$Matches[1]}
        if($selection[$role] -and $line -match '^(\d+) Difficulty '){$launch[$role]=[long]$Matches[1];break}
    }
    if(!$launch[$role]){throw "$role did not advance after save"}
    $trace=(Get-Content "$Prefix-$role-combat.log" -Raw) -split 'mission reset 2'
    if($trace.Count -ne 2 -or $trace[1] -notmatch 'Veblensk skin ' -or
       $trace[1] -notmatch 'new actor ' -or $trace[1] -notmatch 'peer pose '){
        throw "$role did not load and animate the original partner"
    }
}
$early=Get-Content "$Prefix-host-front.log" | Where-Object {
    $_ -match '^(\d+) MissionModeSelect input 5' -and [long]$Matches[1] -lt $selection.guest
}
if(!$early){throw 'No early host attempt'}
if([math]::Min($launch.host,$launch.guest) -le [math]::Max($selection.host,$selection.guest)){throw 'Started early'}
$delta=[math]::Abs($launch.host-$launch.guest)
if($delta -gt 1000){throw "Transitions separated by $delta ms"}
Write-Output "PASS early start blocked, transitions within $delta ms, original ally active on both sides"
