@echo off
setlocal
cd /d "%~dp0"
set "OUT=out\build\release"
set "D3DCOMPILER=%ProgramFiles(x86)%\Windows Kits\10\Redist\D3D\x64\d3dcompiler_47.dll"
if not exist "%D3DCOMPILER%" (echo d3dcompiler_47.dll not found: install the Windows SDK from the Visual Studio Installer & exit /b 1)
rem the Visual C++ runtime beside the executable, so a fresh Windows install needs nothing more
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
for /d %%v in ("%VSDIR%\VC\Redist\MSVC\1*") do for /d %%c in ("%%v\x64\Microsoft.VC*.CRT") do set "VCRUNTIME=%%c"
if not exist "%VCRUNTIME%\vcruntime140.dll" (echo Visual C++ runtime not found: install Visual Studio with the C++ workload & exit /b 1)
set "CI=1"
set "BLACK_EMBED_IMPORTS="
call "%VSDIR%\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64 >nul || exit /b 1
if not exist "%OUT%\CMakeCache.txt" goto firstbuild
cmake --build "%OUT%" || exit /b 1
goto package
:firstbuild
call build.bat || exit /b 1
:package
rem The first link produces BLACK.lib. Keep a snapshot for the resource
rem compiler so the second link can safely rewrite its own import library.
set "BLACK_EMBED_IMPORTS=1"
cmake --build "%OUT%" || exit /b 1
python tools\package_release.py "%OUT%" "%D3DCOMPILER%" "%VCRUNTIME%" "BLACK-XBERecomp.zip" || exit /b 1
