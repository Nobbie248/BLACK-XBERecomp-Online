param([string]$Prefix='out/finalfirst')
$ErrorActionPreference='Stop'
$server=Get-Content "$Prefix-host.log"
$client=Get-Content "$Prefix-guest.log"
function Assert-Event($lines,$pattern){
    if(!($lines -match $pattern)){throw "Missing $pattern"}
}
Assert-Event $client '^film 02_\S+ local 1 '
Assert-Event $server '^film 02_\S+ local 0 shared 1'
if($server -match '^film 02_\S+ local 1 '){throw 'Both games requested a skip'}
foreach($id in 3,4,0){
    $goal=if($id -eq 0){9}else{8}
    Assert-Event $client "^fixture action $id goal $goal$"
    Assert-Event $server "^collect remote $id goal $goal$"
}
Assert-Event $server '^fixture action 5 goal 8$'
Assert-Event $client '^collect remote 5 goal 8$'
Assert-Event $client '^goal advance 0 state 3 step 1$'
foreach($step in 2,3){
    Assert-Event $client "^fixture goal 10 state 2 step $step$"
    Assert-Event $server "^goal advance 10 state 2 step $step$"
}
Assert-Event $client '^fixture goal 5 state 3 step 1$'
Assert-Event $server '^goal advance 5 state 3 step 1$'
Write-Output 'PASS guest film skip, shared objectives, collectible actions, repeat counter and final objective'
