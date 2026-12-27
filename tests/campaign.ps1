$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot
function Set-TestPad([string]$side,[string]$key,[int]$ms=180){
    $files=foreach($s in $side.Split(',')){"$root/out/smoke-$s/pad.txt"}
    Set-Content -Path $files -Value $key -Encoding ascii
    Start-Sleep -Milliseconds $ms
    Set-Content -Path $files -Value ' ' -Encoding ascii
    Start-Sleep -Milliseconds 600
}
function Read-Pose([string]$side){
    $row=Get-Content "$root/out/smoke-$side/trace.txt" -Tail 1
    if($row){return $row.Split(' ')}
}
$running=@()
$combat=$env:BLACK_STANDIN
$oldTrace=$env:BLACK_COMBAT_TRACE
try{
    if($combat){
        $env:BLACK_COMBAT_TRACE='1'
        foreach($s in 'host','guest'){
            $dir=New-Item -ItemType Directory -Force "$root/out/smoke-$s"
            Set-Content "$dir/combat.log" '' -Encoding ascii
        }
    }
    foreach($s in 'host','guest'){$running+= & "$root/coop.ps1" -Role $s -TestPad}
    & "$PSScriptRoot/layout.ps1" -Games $running
    Start-Sleep 5
    Set-TestPad 'host,guest' S
    for($i=0;$i -lt 45;$i++){
        if((Read-Pose host) -and (Read-Pose guest)){break}
        Set-TestPad 'host,guest' A
    }
    if($i -ge 45){throw 'Mission did not load'}
    Start-Sleep 19
    if($combat){
        Set-TestPad host U 1250
        Set-TestPad host J 2000
    }
    Set-TestPad host W 850
    if($combat){
        Start-Sleep 3
        $idle=@(Get-Content "$root/out/smoke-guest/combat.log" | Where-Object {$_ -match '^drive speed '} | Select-Object -Last 4)
        if($idle.Count -ne 4 -or ($idle -notmatch '^drive speed 0[.]00 .*clip .*_S_001$')){
            throw "Remote soldier did not settle into standing idle after walking. $idle"
        }
        Write-Output 'guest PASS standing idle after movement'
    }
    Set-TestPad guest R 650
    Set-TestPad host F 1050
    Set-TestPad guest F 520
    Start-Sleep 1
    $a=Read-Pose host
    $b=Read-Pose guest
    if($a.Count -ne 25 -or $b.Count -ne 25 -or $a[2] -eq $b[2] -or $a[5] -eq $b[5]){throw 'Pose test failed'}
    foreach($s in 'host','guest'){
        if($s -eq 'guest'){$a,$b=$b,$a}
        if($a[23] -ne '80' -or $a[23] -ne $b[24]){throw 'Pistol animation family mismatch'}
        if([int]$a[16] -lt 1 -or ([int]$a[16]+[int]$a[17]) -ne 15){throw 'Shot count failed'}
        foreach($j in 0..2){
            if($a[2+$j] -ne $b[11+$j] -or $a[5+$j] -ne $b[20+$j]){throw 'Remote pose mismatch'}
        }
        if($a[16] -ne $b[18] -or $a[17] -ne $b[19] -or $a[10] -ne $b[15]){throw 'Remote firing mismatch'}
        Write-Output "$s PASS sent=$($a[0]) received=$($a[1]) shots=$($a[16]) ammo=$($a[17])"
    }
    if($combat){
        foreach($s in 'host','guest'){
            $other=if($s -eq 'host'){'guest'}else{'host'}
            $log=Get-Content "$root/out/smoke-$s/combat.log"
            $sent=@($log -match '^sent gun')
            $remote=Get-Content "$root/out/smoke-$other/combat.log"
            $replayed=@($remote -match '^replay ')
            if(!($remote -match '^muzzle ') -or !($remote -match '^tracer ')){throw "$s missing remote gun effects"}
            if(!($log -match '^new actor') -or !$sent.Count -or $sent.Count -ne $replayed.Count){throw "$s soldier or replay failed"}
            if($s -eq 'guest'){
                foreach($pattern in '^sync ', 'pitch -[1-9]', 'pitch [1-9]', '^drive speed [1-9].*clip .*_MOV'){
                    if(!($log -match $pattern)){throw "Missing guest observation $pattern"}
                }
            }
            Write-Output "$s PASS soldier and $($sent.Count) projectile replays"
        }
        foreach($side in 'host','guest'){
            $events=Get-Content "$root/out/smoke-$side/combat.log"
            $ids=@($events | Where-Object {$_ -match '^remote blast '} | ForEach-Object {($_ -split ' ')[2]})
            if($ids.Count -ne @($ids | Sort-Object -Unique).Count){throw "$side duplicated a blast"}
            if($events -match '^unsupported blast|^missing blast effect'){throw "$side unsupported blast"}
            if($env:BLACK_TEST_SCRIPT){
                if(!($events -match '^omit native ') -or !($events -match '^remote blast .*kind 13 .*damage 150.0 radius 1.5')){
                    throw "$side missed a scripted blast"
                }
                Write-Output "$side PASS one-sided scripted blast recovery"
            }
        }
        Set-TestPad host A 250
        Start-Sleep 3
        $grip=Get-Content "$root/out/smoke-guest/combat.log" | Where-Object {$_ -match '^grip '}
        if(!($grip -match '^grip 0[.].*upper SH_AR_U_101 frame [56][0-9][.]')){
            throw 'Missing support-hand blend during pistol reload'
        }
        if(!($grip -match '^grip 1[.]000 error 0[.]00[0-4].*upper SH_AR_U_101 frame (7[4-9]|8[0-2])[.]')){
            throw 'Support hand missed the pistol grip before reload finished'
        }
        # Freeze the host sample first. Allow in-flight events to reach the guest.
        $expected=@{}
        foreach($line in Get-Content "$root/out/smoke-host/combat.log") {
            if($line -match '^enemy shot ([0-9a-f]+) id ([0-9]+)$'){
                if($expected.ContainsKey($Matches[2])){throw "Duplicate host shot $line"}
                $expected[$Matches[2]]=$Matches[1]
            }
        }
        if(!$expected.Count){throw 'No enemy fire to verify'}
        Start-Sleep -Milliseconds 950
        $received=@{}
        foreach($line in Get-Content "$root/out/smoke-guest/combat.log") {
            if($line -match '^remote shot ([0-9a-f]+) id ([0-9]+)$'){
                if($received.ContainsKey($Matches[2])){throw "Duplicate guest shot $line"}
                $received[$Matches[2]]=$Matches[1]
            }
        }
        $failed=@($expected.Keys | Where-Object {$received[$_] -ne $expected[$_]})
        if($failed.Count){throw "Missing or wrong shooter for $($failed.Count) of $($expected.Count) shots. IDs $failed"}
        Write-Output "PASS $($expected.Count) enemy shots replayed exactly once by matching shooter"
        Write-Output 'guest PASS pistol grip recovered before upper-body reload ended'
    }
}finally{
    $env:BLACK_COMBAT_TRACE=$oldTrace
    foreach($p in $running){if(!$p.HasExited){Stop-Process -InputObject $p}}
}
