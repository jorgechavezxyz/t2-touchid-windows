@echo off
"%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /warnaserror /optimize+ /platform:x64 /target:exe /out:"%~dp0T2TouchIdTool.exe" /r:System.Security.dll /r:System.Core.dll "%~dp0T2TouchIdTool.cs"
