$ErrorActionPreference='Stop'
$base=Split-Path $PSScriptRoot
$games=@()
$keys='BLACK_LOCAL_PAIR','BLACK_ROOM','BLACK_STANDIN','BLACK_SLOT','BLACK_HOST','BLACK_TEST_PAD','BLACK_TRACE'
$old=@{}
foreach($name in $keys){$old[$name]=[Environment]::GetEnvironmentVariable($name)}
try {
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
 foreach($f in 'pad','trace','roster'){Set-Content "$d/$f.txt" '' -Encoding ascii}
 @("display_mode = 'windowed'","width = 800","height = 600","fps_cap = 60","pause_on_focus_loss = false","skip_intros = true") | Set-Content "$d/black.toml" -Encoding ascii
 $proc=Start-Process "$d/BLACK.exe" -WorkingDirectory $d -PassThru
 $games+=$proc
 $proc.Id | Set-Content "$d/test.pid"
}
& "$PSScriptRoot/layout.ps1" -Games $games
    Start-Sleep 6
for($j=0;$j -lt 40;$j++){
 $files=foreach($i in 1..4){if(!(Get-Content "$base/out/p$i/trace.txt" -Tail 1)){"$base/out/p$i/pad.txt"}}
 if(!$files){break}
 Set-Content $files $(if(!$j){'S'}else{'A'}) -Encoding ascii
 Start-Sleep -Milliseconds 180
 Set-Content $files ' ' -Encoding ascii
 Start-Sleep -Milliseconds 610
}

Start-Sleep 20
python "$PSScriptRoot/formation.py"
if($LASTEXITCODE){throw "Formation check failed"}
} finally {
 foreach($name in $keys){[Environment]::SetEnvironmentVariable($name,$old[$name])}
 foreach($game in $games){if(!$game.HasExited){Stop-Process -InputObject $game}}
}
