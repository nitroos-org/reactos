@echo off
rem refreshenv - re-read PATH (registry machine + user) into THIS cmd window, e.g. after "featmgr /install scoop".
rem A program cannot change its parent shell's environment, but a batch file runs inside cmd.exe itself, so it can.
rem The value is the one line that "featmgr /print-path" prints. It is read straight from the program, with no file in
rem between, and is never run as a command, so a quote or another special character in it stays text.
set "FM_REFRESHENV="
for /f "delims=" %%i in ('"%SystemRoot%\system32\featmgr.exe" /print-path') do (
    if not defined FM_REFRESHENV set "PATH=%%i"
    set "FM_REFRESHENV=1"
)
if not defined FM_REFRESHENV (
    echo refreshenv: could not read the PATH from the registry.
    exit /b 1
)
set "FM_REFRESHENV="
