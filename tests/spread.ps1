$ErrorActionPreference='Stop'
$previous=@{}
foreach($key in 'BLACK_TEST_SPREAD','BLACK_TEST_TRENESKA','BLACK_TEST_STREET','BLACK_TEST_MOTION','BLACK_COMBAT_TRACE','BLACK_LOCAL_PAIR','BLACK_ROOM','BLACK_STANDIN','BLACK_SLOT','BLACK_HOST','BLACK_TEST_PAD','BLACK_TRACE'){
 $previous[$key]=[Environment]::GetEnvironmentVariable($key)
}
try {
$env:BLACK_TEST_SPREAD='1'
$env:BLACK_TEST_TRENESKA='1'
$env:BLACK_TEST_STREET='1'
$env:BLACK_TEST_MOTION='1'
$env:BLACK_COMBAT_TRACE='1'
$games=@()
$base=Split-Path $PSScriptRoot
$env:BLACK_LOCAL_PAIR='1'
$env:BLACK_ROOM='83432'
$env:BLACK_STANDIN='1'
foreach($i in 1..4){
 $d=(New-Item -Force -ItemType Directory "$base/out/p$i").FullName
 Copy-Item "$base/out/build/release/BLACK.exe","$base/out/build/release/Black.dll" $d
 $env:BLACK_SLOT=if($i -eq 1){'2'}else{"$i"}
 $env:BLACK_HOST=if($i -eq 1){'1'}else{$null}
 $env:BLACK_TEST_PAD="$d/pad.txt"
 $env:BLACK_TRACE="$d/trace.txt"
 foreach($f in 'pad','trace','roster','street'){Set-Content "$d/$f.txt" '' -Encoding ascii}
 @("display_mode = 'windowed'","width = 800","height = 450","fps_cap = 60","pause_on_focus_loss = false","skip_intros = true") | Set-Content "$d/black.toml" -Encoding ascii
 Set-Content "$d/combat.log" "" -Encoding ascii
 $proc=Start-Process "$d/BLACK.exe" -WorkingDirectory $d -PassThru
 $games+=$proc
 $proc.Id | Set-Content "$d/test.pid"
}
& "$base/tests/layout.ps1" -Games $games
Start-Sleep 6
for($j=0;$j -lt 40;$j++){
 $files=foreach($i in 1..4){if(!(Get-Content "$base/out/p$i/trace.txt" -Tail 1)){"$base/out/p$i/pad.txt"}}
 if(!$files){break}
 Set-Content $files $(if(!$j){'S'}else{'A'}) -Encoding ascii
 Start-Sleep -Milliseconds 180
 Set-Content $files ' ' -Encoding ascii
 Start-Sleep -Milliseconds 610
}

Start-Sleep 12
python "$PSScriptRoot/spread.py" 7
if($LASTEXITCODE){throw "Incomplete baseline"}
Set-Content "$base/out/p2/street.txt" '1 82.85 1.6 107.56' -Encoding ascii
Set-Content "$base/out/p3/street.txt" '1 -150.48 10.2 83.02' -Encoding ascii
Set-Content "$base/out/p4/street.txt" '1 54.56 15 -53.23' -Encoding ascii
Start-Sleep 12
python "$PSScriptRoot/spread.py" 10
if($LASTEXITCODE){throw "Incomplete distant sample"}
Start-Sleep 40
if($games.Where({$_.HasExited}).Count){throw "Game exited early"}
python "$PSScriptRoot/spread.py" 15
if($LASTEXITCODE){throw "Incomplete stress sample"}
python "$PSScriptRoot/spread_enemies.py"
if($LASTEXITCODE){throw "Missing encounter data"}
} finally {
 foreach($key in $previous.Keys){[Environment]::SetEnvironmentVariable($key,$previous[$key])}
 foreach($game in $games){if(!$game.HasExited){Stop-Process -InputObject $game}}
}
