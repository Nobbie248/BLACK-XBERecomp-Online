$ErrorActionPreference="Stop"
$sdk = if(Test-Path sdk/runtime/xdk/dsound.h){'sdk'} elseif(Test-Path ../XboxXBE-Recomp/runtime/xdk/dsound.h){'../XboxXBE-Recomp'} else {(Get-Content out/build/release/sdk_dir.txt -Raw).Trim()}
g++ -std=c++17 -Isrc "-I$sdk/runtime" tests/peer_audio.cpp src/sound/mixer.cpp -o out/peer_audio.exe -static
if($LASTEXITCODE){throw "audio compile failed"}
& ./out/peer_audio.exe
if($LASTEXITCODE){throw "audio test failed"}
g++ -std=c++20 -Isrc "-I$sdk/runtime" tests/coop_controls.cpp -o out/coop_controls.exe -luser32 -static
if($LASTEXITCODE){throw "co-op controls compile failed"}
& ./out/coop_controls.exe
if($LASTEXITCODE){throw "co-op controls test failed"}
g++ -std=c++17 tests/loopback.cpp -o out/loopback.exe -lws2_32 -static
if($LASTEXITCODE){throw "compile failed"}
& ./out/loopback.exe unit test
if($LASTEXITCODE){throw "unit failed"}
$hostProcess=Start-Process ./out/loopback.exe -ArgumentList host -WindowStyle Hidden -PassThru -RedirectStandardOutput out/host.log
& ./out/loopback.exe
$exit=$LASTEXITCODE
$hostProcess.WaitForExit()
Get-Content out/host.log
if($exit -or $hostProcess.ExitCode){throw "loopback failed"}

foreach($phase in 'save','map','props'){
 $hostProcess=Start-Process ./out/loopback.exe -ArgumentList "transition host $phase" -WindowStyle Hidden -PassThru -RedirectStandardOutput "out/transition-$phase.log" -RedirectStandardError "out/transition-$phase.err"
 Start-Sleep -Milliseconds 200
 & ./out/loopback.exe transition guest $phase
 $guestExit=$LASTEXITCODE
 $hostProcess.WaitForExit()
 Get-Content "out/transition-$phase.log"
 if($guestExit -or $hostProcess.ExitCode){Get-Content "out/transition-$phase.err";throw "transition $phase failed"}
}
