@echo off
rem Usage: build.cmd <existing output folder>. Builds T2SmcBoot.sys and smcboot.exe; signing is separate.
rem Needs VS 2022 (C++ tools) and WDK 10.0.26100; does not need the WDK Visual Studio extension.
setlocal
set "SRC=%~dp0."
set "OUT=%~f1"
if "%~1"=="" (echo usage: build.cmd ^<output folder^> & exit /b 1)
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -products * -version [17^,18^) -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (echo Visual Studio 2022 C++ tools not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
set "K=%ProgramFiles(x86)%\Windows Kits\10"
set "V=10.0.26100.0"
set "W=1.31"
cd /d "%OUT%" || exit /b 1
cl /nologo /c /W4 /WX /O1 /GS /Gy /kernel /guard:cf /Zi /D_AMD64_ /DAMD64 /D_WIN64 /DNTDDI_VERSION=0x0A000005 /D_WIN32_WINNT=0x0A00 /DKMDF_VERSION_MAJOR=1 /DKMDF_VERSION_MINOR=31 /external:W0 /external:I "%K%\Include\%V%\km" /external:I "%K%\Include\%V%\shared" /external:I "%K%\Include\wdf\kmdf\%W%" "%SRC%\T2SmcBoot.c" || exit /b 1
link /nologo /driver /subsystem:native,10.00 /machine:x64 /entry:FxDriverEntry /nodefaultlib /guard:cf /release /debug /opt:ref /out:T2SmcBoot.sys T2SmcBoot.obj "%K%\Lib\wdf\kmdf\x64\%W%\WdfLdr.lib" "%K%\Lib\wdf\kmdf\x64\%W%\WdfDriverEntry.lib" "%K%\Lib\%V%\km\x64\ntoskrnl.lib" "%K%\Lib\%V%\km\x64\hal.lib" "%K%\Lib\%V%\km\x64\wdmsec.lib" "%K%\Lib\%V%\km\x64\BufferOverflowFastFailK.lib" || exit /b 1
cl /nologo /W4 /WX /O1 "%SRC%\..\..\tools\smcboot\smcboot.c" advapi32.lib || exit /b 1
copy /y "%SRC%\T2SmcBoot.inf" . >nul
