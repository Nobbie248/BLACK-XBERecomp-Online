# Run in a separate PowerShell process with the game already compiled.
param([ValidateRange(1,8)][int]$First=1,[ValidateRange(1,8)][int]$Last=8)
Set-Location "$PSScriptRoot/.."
$ErrorActionPreference='Stop'
$build=(Resolve-Path out/build/release).Path
$env:BLACK_LOCAL_PAIR='1';$env:BLACK_STANDIN='1';$env:BLACK_COMBAT_TRACE='1';$env:BLACK_TEST_LATE_ORBIT='1'
foreach($m in $first..$last){
    $d=(New-Item -ItemType Directory -Force "out/break$m").FullName
    $env:BLACK_ROOM="$(82831+$m)";$env:BLACK_TEST_BREAKS="$m";$games=@()
    try{
        foreach($i in 1..2){
            $env:BLACK_OPEN_LOBBY=if($i -eq 2){'1'}else{$null}
            $env:BLACK_HOST=if($i -eq 1){'1'}else{$null}
            $env:BLACK_SLOT='2'
            $env:BLACK_TEST_PAD="$d/pad$i";$env:BLACK_TRACE="$d/trace$i";$env:BLACK_TEST_COMBAT_LOG="$d/c$i"
            foreach($f in 'pad','trace','c'){Set-Content "$d/$f$i" ' ' -Encoding ascii}
            $g=Start-Process "$build/BLACK.exe" -WorkingDirectory $build -PassThru
            $games+=$g
            "$m P$i $($g.Id)"
            Start-Sleep 5
            if($i -eq 2){& ./tests/layout.ps1 -Games $games}
            foreach($j in 0..120){
                if($g.HasExited){throw "exited $($g.ExitCode)"}
                if(([string](Get-Content "$d/trace$i" -Tail 1)).Trim()){break}
                Set-Content "$d/pad$i" $(if(!$j){'S'}else{'A'}) -Encoding ascii
                Start-Sleep -Milliseconds 190;Set-Content "$d/pad$i" ' ' -Encoding ascii;Start-Sleep -Milliseconds 610
            }
            if($j -ge 120){throw 'load timeout'}
            foreach($k in 1..55){
                Start-Sleep 1
                if($i -eq 1 -and (Select-String -Path "$d/c1" -Pattern '^observer fixture' -Quiet)){Start-Sleep 1;break}
                $ready=if($env:BLACK_TEST_DENSE){'^dense tick 60 '}else{'^placement '}
                if($i -eq 2 -and (Select-String -Path "$d/c2" -Pattern $ready -Quiet)){Start-Sleep 2;break}
            }
            if($g.HasExited -or $k -eq 55){throw "Mission $m P$i failed to reach destruction sample"}
        }
        & "$PSScriptRoot/verify-breaks.ps1" -First $m -Last $m
    }finally{
        foreach($g in $games){
            if(!$g.HasExited){$g.Kill();$g.WaitForExit()}
        }
    }
}
