param([ValidateRange(1,8)][int]$First=1,[ValidateRange(1,8)][int]$Last=8)
$ErrorActionPreference='Stop'
$missions=1,2,6,4,5,7,8,9
foreach($m in $First..$Last){
    $dir="$PSScriptRoot/../out/break$m"
    $source=Get-Content "$dir/c1"
    $client=Get-Content "$dir/c2"
    $expected=$missions[$m-1]
    if(!($client -match "^joined mission $expected in orbit")){throw "Mission $m failed to join in orbit"}
    $fixtures=@($source -match '^prop fixture ')
    $bypassed=@($source -match '^observer fixture ')
    if(!$fixtures.Count -or !$bypassed.Count){throw "Mission $m has insufficient destruction samples"}
    foreach($line in $fixtures){
        if($line -notmatch '^prop fixture (\w+) type (\d+) part (\d+) destroyed$'){throw $line}
        $key=$Matches[1]
        $type=$Matches[2]
        $part=$Matches[3]
        if(!($client -match "^prop applied $key type $type part $part stage \d+ -> ffffffff ")){
            throw "Mission $m missing $key part $part"
        }
    }
    if($env:BLACK_TEST_BARRIER -and $m -eq 1){
        if(!($client -contains 'barrier restored 574587e8 action 4 active 1 protected 0')){
            throw "Native damage-unlock action missing on late join"
        }
        $hostPose=@($source -match '^door xyz ')[-1]
        $poses=@($client -match '^door xyz ')
        if(!($source -contains 'barrier fixture moved') -or !($client -match '^settled restored 574587e8 rev .* body 1') -or
           $poses.Count -lt 2 -or $hostPose -notmatch '^door xyz -4[.]42 '){
            throw "Door fixture or native body missing"
        }
        foreach($pose in $poses[-2..-1]){
            if(($pose -split ' hp ')[0] -ne ($hostPose -split ' hp ')[0]){throw "Late door mismatch $pose"}
        }
        Write-Output "PASS late door position and orientation across two native physics samples"
    }
    if($env:BLACK_TEST_GLASS -and $m -eq 1){
        $shots=@($source -match '^window shot ' | Sort-Object -Unique)
        if($shots.Count -lt 3){throw "Not enough starting-room panes hit by native rays"}
        foreach($shot in $shots){
            $pane=$shot.Substring('window shot '.Length)
            # Restoration can occur between the ten-tick audit samples.
            # Verify persistent native state on both sides instead.
            if(!($source -contains "window absent $pane") -or @($client -eq "window absent $pane").Count -lt 2){
                throw "Late join failed to restore window $pane"
            }
        }
        Write-Output "PASS mission 1 restored $($shots.Count) starting-room panes"
    }
    if($env:BLACK_TEST_DENSE){
        function Read-PartSnapshot($lines,$first){
            $snapshot=@{}
            $started=$false
            foreach($line in $lines){
                if($line -match '^dense tick '){
                    if($started -and $first){break}
                    $started=$true
                    $snapshot=@{}
                }elseif($started -and $line -match '^dense (\w+) \d+ (\w+) (\S+)$' -and $Matches[2] -ne 'ffffffff'){
                    $snapshot[$Matches[1]]+=@("$($Matches[2])/$($Matches[3])")
                }
            }
            foreach($key in @($snapshot.Keys)){
                $snapshot[$key]=($snapshot[$key] | Sort-Object) -join ','
            }
            return $snapshot
        }
        $initial=Read-PartSnapshot $source $true
        $final=Read-PartSnapshot $source $false
        $late=Read-PartSnapshot $client $false
        $changed=@($initial.Keys | Where-Object {$initial[$_] -ne $final[$_]})
        $missing=@($changed | Where-Object {$late[$_] -ne $final[$_]})
        if(!$late.Count -or $changed.Count -lt 10 -or $missing.Count){
            throw "Mission $m late state mismatches $($missing.Count)/$($changed.Count) $($missing -join ' ')"
        }
        Write-Output "PASS mission $m matched final stages and health for $($changed.Count) changed objects"
    }
    Write-Output "PASS mission $m restored $($fixtures.Count) parts including $($bypassed.Count) bypassing damage hooks"
}
