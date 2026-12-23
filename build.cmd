@echo off
rem Run cmake / ctest / a program inside the MSVC developer environment (vcvars64).
rem   build.cmd --preset windows-msvc
rem   build.cmd --build --preset windows-msvc-debug
rem   build.cmd ctest --preset windows-msvc-debug
rem   build.cmd run <program> [args]
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
  for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -products * -property installationPath`) do set "VSROOT=%%i"
)
if not defined VSROOT (
  for %%e in (Enterprise Professional Community BuildTools) do (
    if not defined VSROOT if exist "%ProgramFiles%\Microsoft Visual Studio\2022\%%e\VC\Auxiliary\Build\vcvars64.bat" set "VSROOT=%ProgramFiles%\Microsoft Visual Studio\2022\%%e"
  )
)
if not defined VSROOT (
  echo MSVC not found
  exit /b 1
)
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set VSLANG=1033
if /i "%~1"=="ctest" goto ctest
if /i "%~1"=="run" goto run
cmake %*
exit /b %ERRORLEVEL%
:ctest
shift
ctest %1 %2 %3 %4 %5 %6 %7 %8 %9
exit /b %ERRORLEVEL%
:run
shift
%1 %2 %3 %4 %5 %6 %7 %8 %9
exit /b %ERRORLEVEL%
