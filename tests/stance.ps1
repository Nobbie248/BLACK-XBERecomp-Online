param([string]$Prefix='out/stance')
$ErrorActionPreference='Stop'
foreach($role in 'host','guest'){
    $lines=Get-Content "$Prefix-$role.log"
    $feet=$null
    $crouch=$false
    $low=$false
    $high=$false
    foreach($line in $lines){
        if($line -match '^peer pose crouch 0 feet (\S+) lower \w+_S_001 '){
            if(!$crouch){$feet=[double]$Matches[1]}
        }
        if($line -match '^peer pose crouch 1 feet (\S+) lower \w+_C_001 '){
            if($null -ne $feet -and [math]::Abs([double]$Matches[1]-$feet) -lt .02){$crouch=$true}
        }
        if($line -match '^peer pose crouch 1 feet \S+ lower \w+_C_520 '){$low=$true}
        if($line -match '^peer pose crouch 0 feet \S+ lower \w+_S_469 '){$high=$true}
    }
    if(!$crouch -or !$low -or !$high){throw "$role missing grounded crouch or reaction ($crouch $low $high)"}
    Write-Output "PASS $role grounded crouch and both hit animations"
}
$motion=Get-Content "$Prefix-host.log"
$steps=0
foreach($line in $motion){
    if($line -match '^rig 1 (\S+) \w+_C_16[01]$' -and [double]$Matches[1] -lt 1.25){$steps++}
}
if($steps -lt 2){throw 'Missing low stepping poses during movement'}
Write-Output "PASS $steps low stepping poses on host"
