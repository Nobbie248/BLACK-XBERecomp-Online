# Run in a separate PowerShell process. Uses the main build and test pads.
param([ValidateSet(2,3,4)][int]$First=4,[switch]$LateJoin,[switch]$ClearedWave)
if($ClearedWave){$LateJoin=$true}
Set-Location (Split-Path $PSScriptRoot)
$ErrorActionPreference='Stop'
$build=(Resolve-Path out/build/release).Path
$lastSeat=if($LateJoin){2}else{4}
$folder=if($ClearedWave){'out/waveRegression'}elseif($LateJoin){'out/lateDamage'}else{'out/damage4'}
$d=(New-Item -ItemType Directory -Force $folder).FullName
$env:BLACK_TEST_LATE_ORBIT=if($LateJoin){'1'}else{$null}
$env:BLACK_LOCAL_PAIR='1';$env:BLACK_ROOM='82823';$env:BLACK_STANDIN='1';$env:BLACK_COMBAT_TRACE='1';$env:BLACK_TEST_LAG='1'
$games=@();$proxies=@()

try{

foreach($i in 2..$lastSeat){$proxies+=Start-Process python -ArgumentList "tests/lag_proxy.py --seat $i --rtt 150 --jitter 25" -PassThru -WindowStyle Hidden -RedirectStandardOutput "$d/lag$i.log" -RedirectStandardError "$d/err$i.log"}
foreach($i in 1..$lastSeat){
$env:BLACK_TEST_VEBLENSK='1'
$env:BLACK_TEST_WAYPOINT="$d/point$i"
Set-Content "$d/point$i" " " -Encoding ascii
$env:BLACK_HOST=if($i -eq 1){'1'}else{$null}
$env:BLACK_SLOT=[math]::Max(2,$i)
$env:BLACK_TEST_PAD="$d/pad$i";$env:BLACK_TRACE="$d/trace$i";$env:BLACK_TEST_COMBAT_LOG="$d/c$i"
$env:BLACK_TEST_INVINCIBLE=if($ClearedWave){'1'}else{$null}
$env:BLACK_TEST_CLEARED_WAVE=if($ClearedWave -and $i -eq 1){'1'}else{$null}
$env:BLACK_TEST_STREET=if($ClearedWave -or $i -gt 1){'1'}else{$null}
foreach($f in 'pad','trace','c'){Set-Content "$d/$f$i" ' ' -Encoding ascii}
$games+=Start-Process "$build/BLACK.exe" -WorkingDirectory $build -PassThru
Start-Sleep 9
if($games[-1].HasExited){throw "P$i exited $($games[-1].ExitCode)"}
}
& ./tests/layout.ps1 -Games $games
Start-Sleep 4
if($ClearedWave){
    foreach($j in 0..40){
        if(([string](Get-Content "$d/trace1" -Tail 1)).Trim()){break}
        Set-Content "$d/pad1" $(if(!$j){'S'}else{'A'}) -Encoding ascii
        Start-Sleep -Milliseconds 190
        Set-Content "$d/pad1" ' ' -Encoding ascii
        Start-Sleep -Milliseconds 610
    }
    Start-Sleep 9
    foreach($point in '1 -16 -2.13 67.30','2 -27 -2.13 68','3 -16 -2.13 67.30'){
        Set-Content "$d/point1" $point -Encoding ascii
        Start-Sleep 6
        if(Select-String -Quiet -Path "$d/c1" -Pattern '^host death 5039c59a'){break}
    }
    foreach($event in '^fixture clear 5039c59a remaining 0','^host death 5039c59a'){
        if(!(Select-String -Quiet -Path "$d/c1" -Pattern $event)){throw "Missing $event before late join"}
    }
    Set-Content "$d/point1" '6 -4.23 1.12 52.6' -Encoding ascii
    Start-Sleep 3
}
foreach($j in 0..40){
$files=foreach($i in 1..$lastSeat){if(!([string](Get-Content "$d/trace$i" -Tail 1)).Trim()){"$d/pad$i"}}
if(!$files){break}
Set-Content $files $(if(!$j){'S'}else{'A'}) -Encoding ascii
Start-Sleep -Milliseconds 190;Set-Content $files ' ' -Encoding ascii;Start-Sleep -Milliseconds 610
}
if($LateJoin){
    foreach($j in 1..30){
        if(Select-String -Quiet -Path "$d/c2" -Pattern "respawn P"){break}
        Set-Content "$d/pad2" A -Encoding ascii
        Start-Sleep -Milliseconds 230
        Set-Content "$d/pad2" " " -Encoding ascii
        Start-Sleep -Milliseconds 410
    }
    foreach($event in 'in orbit on P1','respawn P1'){
        if(!(Select-String -Quiet -Path "$d/c2" -Pattern $event)){throw "Missing $event"}
    }
    Start-Sleep 6
    $order=@(2)
}else{
    Start-Sleep 14
    $order=@($First)+@(2..4 | Where-Object {$_ -ne $First})
}
foreach($i in $order){
Set-Content "$d/point$i" "$i -16 -2.13 67.30" -Encoding ascii
Start-Sleep 4
Set-Content "$d/point$i" "$($i+10) -27 -2.13 68.0" -Encoding ascii
Start-Sleep -Seconds $(if($LateJoin){14}else{9})
Set-Content "$d/point$i" "$($i+20) -4.23 1.12 52.6" -Encoding ascii
}
Start-Sleep 2
foreach($game in $games+$proxies){if($game.HasExited){throw "Process $($game.Id) exited during combat"}}
$hostLog=Get-Content "$d/c1"
if($ClearedWave){
    if(!(Select-String -Quiet -Path "$d/trace2" -Pattern ' -27.000 -2.130 68.000 ')){throw "P2 missed street"}
    if(@($hostLog -match '^spawn 5039c59a ').Count -ne 1 -or
        (Select-String -Quiet -Path "$d/c2" -Pattern '^spawn 5039c59a ')){throw "Cleared parking enemy spawned again"}
    "PASS Late join crossed parking trigger without respawning the cleared enemy"
    return
}
foreach($i in 2..$lastSeat){
    $hits=@($hostLog -match "^enemy impact P$i ")
    $received=@(Get-Content "$d/c$i" | Where-Object {$_ -match "^enemy received P$i "})
    if(!$hits.Count){throw "No confirmed enemy impacts on P$i this run"}
    if(!$received.Count){throw "No damage received by P$i"}
    $total=[int]($hits[-1].Split(' ')[5])
    $last=$received[-1].Split(' ')
    if([int]$last[5] -ne $total -or [math]::Abs([double]$last[7]-(1200-$total/256)) -gt 0.05){
        throw "P$i damage mismatch, authority total $total, client $($received[-1])"
    }
    "PASS P$i $($hits.Count) hits, $($last[7]) HP"
}
}finally{foreach($game in ($games+$proxies)){if(!$game.HasExited){Stop-Process -InputObject $game}}}
