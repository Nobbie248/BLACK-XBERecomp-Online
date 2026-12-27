param(
    [Parameter(Mandatory)][ValidateSet('host','guest')][string]$Role,
    [ValidateRange(1,4294967295)][uint32]$Room=789121,
    [ValidateRange(2,4)][int]$Slot=2,
    [switch]$TestPad
)
$ErrorActionPreference='Stop'
$build=Join-Path $PSScriptRoot 'out/build/release'
$name=if ($TestPad){"smoke-$Role"}else{"coop-$Role-$Slot"}
$folder=(New-Item -ItemType Directory -Force -Path "$PSScriptRoot/out/$name").FullName
Copy-Item "$build/BLACK.exe","$build/Black.dll" $folder
if ($TestPad -or !(Test-Path "$folder/black.toml")) {
 @("display_mode = 'windowed'","width = 960","height = 540","fps_cap = 60","pause_on_focus_loss = false","skip_intros = true") | Set-Content "$folder/black.toml" -Encoding ascii
}
$start=New-Object System.Diagnostics.ProcessStartInfo
$start.FileName="$folder/BLACK.exe"
$start.WorkingDirectory=$folder
$start.UseShellExecute=$false
$vars=$start.EnvironmentVariables
foreach($key in 'BLACK_TEST_PAD','BLACK_TRACE','BLACK_HOST'){$vars.Remove($key)}
$vars['BLACK_SLOT']="$Slot"
$vars['BLACK_LOCAL_PAIR']='1'
$vars['BLACK_ROOM']="$Room"
if($Role -eq 'host'){$vars['BLACK_HOST']='1'}
if(!$TestPad){$vars['BLACK_OPEN_LOBBY']='1'}
if($TestPad){
 $vars['BLACK_TEST_PAD']="$folder/pad.txt"
 $vars['BLACK_TRACE']="$folder/trace.txt"
 Set-Content "$folder/pad.txt" ' ' -Encoding ascii
 Set-Content "$folder/trace.txt" '' -Encoding ascii
}
[Diagnostics.Process]::Start($start)
