param([string]$Prefix="out/first",[string]$Guard="5039c59a")
$ErrorActionPreference='Stop'
$shots=@{}
$alone=$false
foreach($line in Get-Content "$Prefix-host.log"){
    if($line -match '^spectating |^(target|duel) .* seat 1\b'){throw 'P1 entered combat'}
    if($line -match "^choices $Guard "){
        if($line -notmatch ' p1 -1.000 0 '){throw 'Guard had P1 in memory'}
        if($line -match ' p2 \S+ 1 selected 2$'){$alone=$true}
    }
    if($line -match "^duel $Guard id (\d+) seat 2 hp 1200.0 down 0$"){
        $shots["remote shot $Guard id $($Matches[1])"]=$true
    }
}
if(!$alone -or !$shots.Count){throw 'No guest-only engagement'}
$full=$false
$matched=$false
foreach($line in Get-Content "$Prefix-guest.log"){
    if($line -match '^spectating '){break}
    if($full -and $shots.ContainsKey($line)){$matched=$true}
    if($line -match '^eyes .* health (\S+)$'){
        $hp=[double]$Matches[1]
        if($hp -eq 1200){$full=$true}
        elseif($full -and $hp -lt 1200){
            if(!$matched){throw 'Damage preceded guard shot'}
            Write-Output "PASS guest first, guard $Guard, P2 health $hp"
            return
        }
    }
}
throw 'No confirmed shot followed by P2 damage'
