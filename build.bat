@echo off
rem Builds ddraw.dll and the launcher Hercules.exe (Visual Studio 2022 with C++ and its CMake) and copies them into game\.
setlocal
set CMAKE=cmake
where cmake >nul 2>nul || set CMAKE="C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
%CMAKE% -S "%~dp0wrapper" -B "%~dp0wrapper\build" -A Win32 || exit /b 1
%CMAKE% --build "%~dp0wrapper\build" --config Release -- /m /v:minimal || exit /b 1
for %%L in (it en) do (
    if exist "%~dp0game\%%L\HERCULES.EXE" copy /y "%~dp0wrapper\build\ddraw\Release\ddraw.dll" "%~dp0game\%%L\" >nul
)
if exist "%~dp0game\music" copy /y "%~dp0wrapper\build\launcher\Release\Hercules.exe" "%~dp0game\" >nul
if exist "%~dp0game\music" if not exist "%~dp0game\HerculesRevived.ini" copy "%~dp0wrapper\HerculesRevived.ini" "%~dp0game\" >nul
echo Copied ddraw.dll and Hercules.exe into game\
