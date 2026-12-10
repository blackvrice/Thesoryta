@echo off
rem Runs cmake / ctest inside the MSVC developer environment (vcvars64).
rem   build.cmd --preset windows-msvc
rem   build.cmd --build --preset windows-msvc-debug
rem   build.cmd ctest --preset windows-msvc-debug
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT (
  echo MSVC not found
  exit /b 1
)
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if /i "%~1"=="ctest" goto ctest
cmake %*
exit /b %ERRORLEVEL%
:ctest
shift
ctest %1 %2 %3 %4 %5 %6 %7 %8 %9
exit /b %ERRORLEVEL%
