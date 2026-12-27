param([Diagnostics.Process[]]$Games)
$ErrorActionPreference='Stop'
if(!('BlackTestLayout' -as [type])){
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class BlackTestLayout {
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int left,top,right,bottom; }
    [DllImport("user32.dll")] static extern bool SystemParametersInfo(int action,int param,out Rect r,int flags);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr w,out Rect r);
    [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr w,int attr,out Rect r,int size);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr w,IntPtr after,int x,int y,int width,int height,uint flags);
    public static void Place(IntPtr w,int i,int rows){
        Rect area,outer,visible;
        if(!SystemParametersInfo(48,0,out area,0) || !GetWindowRect(w,out outer)) throw new Exception("Cannot read window layout");
        if(DwmGetWindowAttribute(w,9,out visible,16)!=0) visible=outer;
        int cell=(area.right-area.left)/2, band=(area.bottom-area.top)/rows;
        int width=Math.Min(cell,visible.right-visible.left),height=Math.Min(band,visible.bottom-visible.top);
        int x=area.left+(i%2)*cell+(cell-width)/2;
        int y=area.top+(i/2)*band+(band-height)/2;
        if(!SetWindowPos(w,IntPtr.Zero,x+outer.left-visible.left,y+outer.top-visible.top,
            width+outer.right-outer.left-visible.right+visible.left,
            height+outer.bottom-outer.top-visible.bottom+visible.top,0x50)) throw new Exception("Cannot position game");
    }
    public static string Bounds(IntPtr w){
        Rect r; DwmGetWindowAttribute(w,9,out r,16);
        return r.left+","+r.top+" to "+r.right+","+r.bottom;
    }
}
"@
}
$deadline=[DateTime]::UtcNow.AddSeconds(15)
for($i=0;$i -lt $Games.Count;$i++){
    $game=$Games[$i]
    do {
        $game.Refresh()
        if($game.HasExited -or [DateTime]::UtcNow -gt $deadline){throw "Game window unavailable for player $($i+1)"}
        if($game.MainWindowHandle -and $game.MainWindowTitle -match 'Black'){break}
        Start-Sleep -Milliseconds 100
    } while($true)
    [BlackTestLayout]::Place($game.MainWindowHandle,$i,[int][Math]::Ceiling($Games.Count/2))
}
