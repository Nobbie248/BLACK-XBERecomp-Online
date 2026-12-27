param([switch]$Target)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot
$running=@()
$original=@{}
foreach($name in 'BLACK_COMBAT_TRACE','BLACK_STANDIN','BLACK_TEST_FIGHT','BLACK_TEST_P2','BLACK_TEST_TARGET'){
    $original[$name]=[Environment]::GetEnvironmentVariable($name)
}
try {
    $env:BLACK_COMBAT_TRACE='1'
    $env:BLACK_STANDIN='1'
    foreach($key in 'BLACK_TEST_P2','BLACK_TEST_TARGET','BLACK_TEST_FIGHT'){
        Remove-Item -LiteralPath "Env:$key" -ErrorAction SilentlyContinue
    }
    if($Target){
        $env:BLACK_TEST_TARGET='1'
        $env:BLACK_TEST_FIGHT='1'
    }else{
        $env:BLACK_TEST_P2='1'
    }
    foreach($side in 'host','guest'){
        $dir=New-Item -ItemType Directory -Force "$root/out/smoke-$side"
        Set-Content "$dir/combat.log" '' -Encoding ascii
        $running+= & "$root/coop.ps1" -Role $side -TestPad
    }
    & "$PSScriptRoot/layout.ps1" -Games $running
    Start-Sleep 5
    $pads=foreach($s in 'host','guest'){"$root/out/smoke-$s/pad.txt"}
    foreach($key in @('S')+@('A')*45){
        Set-Content $pads $key -Encoding ascii
        Start-Sleep -Milliseconds 180
        Set-Content $pads ' ' -Encoding ascii
        Start-Sleep -Milliseconds 600
        if((Get-Content "$root/out/smoke-guest/combat.log" -Tail 50) -match '^drive speed'){break}
    }
    Start-Sleep 23
    if($running.HasExited -contains $true){throw 'Game exited during test'}
    $h=Get-Content "$root/out/smoke-host/combat.log"
    $g=Get-Content "$root/out/smoke-guest/combat.log"
    if(!(($h+$g) -match '^full pose ')){throw 'No deferred pose intercepted'}
    if($Target){
        if($g -match "^fixture shot "){throw "Guest hit fixture active"}
        $shots=@($h -match '^shooting P2 ')
        if(!$shots.Count){throw 'No enemy fired while targeting P2'}
        foreach($shot in $shots){
            $event=$shot.Replace('shooting P2','remote shot')
            if(@($g -eq $event).Count -ne 1){throw "Replay failed for $shot"}
        }
        "PASS $($shots.Count) shots with P2 targeted replayed once"
    }else{
        if($h -match "^fixture "){throw "Host kill fixture active"}
        $kills=foreach($line in $h){
            if($line -match '^host hit (\w+) damage ([\d.]+) hp ([\d.]+)' -and [double]$Matches[2] -ge [double]$Matches[3]){
                $id=$Matches[1]
                if(!($g -match "^guest hit $id ") -or @($h -eq "host death $id").Count -ne 1 -or @($g -match "^remote death $id state [12]$").Count -ne 1){throw "Unmatched P2 kill $id"}
                $id
            }
        }
        if(@($kills).Count -lt 2){throw 'Expected two lethal guest hits'}
        "PASS $(@($kills).Count) P2 kills confirmed by host and guest"
    }
}finally{
    foreach($p in $running){if(!$p.HasExited){Stop-Process -InputObject $p; $p.WaitForExit()}}
    foreach($name in $original.Keys){[Environment]::SetEnvironmentVariable($name,$original[$name])}
}
