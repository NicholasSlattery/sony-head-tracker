@echo off
rem Build sony-head-tracker.exe from the modular sources under src\ + include\.
rem Run this from any normal Command Prompt -- it finds Visual Studio's C++ tools
rem automatically. (Or run it from a "x64 Native Tools Command Prompt for VS".)
setlocal

where cl >nul 2>nul && goto build

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
  echo Could not find Visual Studio. Install "Desktop development with C++",
  echo or open a "x64 Native Tools Command Prompt for VS" and run this script there.
  exit /b 1
)

rem Put the Installer dir on PATH so vswhere can be called without a quoted path
rem (a leading quote confuses "for /f").
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
set "VSPATH="
for /f "usebackq tokens=*" %%i in (`vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH (
  echo Visual Studio with the C++ toolset was not found.
  exit /b 1
)
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul

:build
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\webview.ps1
if errorlevel 1 exit /b 1
rc /nologo app.rc
if not %errorlevel%==0 (
  echo.
  echo Resource compile failed.
  exit /b 1
)
if not exist build md build
cl /MP4 /nologo /std:c++latest /EHsc /permissive- /utf-8 /O2 /W4 /DUNICODE /D_UNICODE /I include /Fobuild\ ^
   /I build\webview\build\native\include src\*.cpp app.res build\webview\build\native\x64\WebView2LoaderStatic.lib /Fe:sony-head-tracker.exe
if %errorlevel%==0 (
  del /q app.res >nul 2>nul
  echo.
  echo Built sony-head-tracker.exe
) else (
  echo.
  echo Build failed.
  exit /b 1
)
endlocal
