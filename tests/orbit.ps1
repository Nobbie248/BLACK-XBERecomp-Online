param([string]$Prefix="out/orbit",[ValidateSet("host","guest")]$Dead="host")
$ErrorActionPreference="Stop"
foreach($side in "host","guest"){
    $lines=Get-Content "$Prefix-$side.log"
    # The first street runner is over 70 metres away from P1 at spawn.
    $poses=@()
    $last=""
    foreach($line in $lines){
        if($line -match '^pose 5039d1eb frame .* bone (\S+ \S+) flags'){ $last=$Matches[1] }
        if($line -match '^mob 5039d1eb \S+ (-\S+) .* clip SH_AR_S_MOV' -and [double]$Matches[1] -lt -78 -and $last){
            $poses+=$last
            $last=""
            if($poses.Count -eq 12){break}
        }
    }
    $unique=($poses|Sort-Object -Unique).Count
    if($unique -lt 8){throw "$side runner had only $unique distinct bone samples"}
    Write-Output "$side runner had $unique distinct pairs of bone values across $($poses.Count) samples"
    if($side -ne $Dead){continue}
    $target=if($side -eq 'host'){2}else{1}
    $down=[array]::IndexOf($lines,"spectating P$target hp 0.0")
    $back=($lines | Select-String "^respawn P$target .* hp 1200.0$"|Select-Object -First 1).LineNumber
    if($down -lt 0 -or $back -le $down){throw "Missing spectator or respawn event"}
    $ticks=($lines[$down..($back-1)] | Select-String "^eyes ").Count
    if($ticks -lt 8){throw "Insufficient spectator observations"}
    $respawn=$lines[$back-1] -split " "
    $frames=Get-Content "$Prefix-$side.txt"
    $ok=$false
    foreach($line in $frames){
        $row=$line -split ' '
        if($row.Length -lt 14){continue}
        $offset=0
        $error2=0
        foreach($i in 2..4){
            $offset+=[Math]::Pow([double]$row[$i]-[double]$row[$i+9],2)
            $error2+=[Math]::Pow([double]$row[$i]-[double]$respawn[$i],2)
        }
        if($error2 -lt .001 -and [Math]::Abs([Math]::Sqrt($offset)-.5) -lt .03){$ok=$true;break}
    }
    if(!$ok){throw "Missing 0.5 metre placement"}
    Write-Output "$side spectated P$target for $ticks observations and returned at full health 0.5 metres away"
}
