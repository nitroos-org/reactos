@echo off
rem [Path] machine PATH entry + [Session] program (in-guest, offline fixture). Result: %O%\pathsess.txt
rem Usage: pathsess.cmd [fixture-dir]   (default: directory of this script)
setlocal
set FX=%~dp0fixtures
if not "%1"=="" set FX=%1
set FM=%SystemRoot%\system32\featmgr.exe
set R=%SystemRoot%\Featmgr
set O=%~dp0out
mkdir %O% 2>nul
set LOG=%O%\pathsess.txt
set FAILS=0
echo FEATMGMT path and session> %LOG%
mkdir %R%\Catalog 2>nul
mkdir %R%\Payload\fmt-pathsess 2>nul
copy /y %FX%\fmt-pathsess.ini %R%\Catalog\ >nul
copy /y %FX%\fmt-hook.cmd %R%\Payload\fmt-pathsess\ >nul
del %R%\fmt-pathsess.log 2>nul
reg query "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment" /v Path > %O%\path-before.txt 2>&1

%FM% /enable fmt-pathsess >> %LOG% 2>&1
set RC=%errorlevel%
ping -n 3 127.0.0.1 >nul
if %RC%==0 (echo PASS P1 enable fmt-pathsess>> %LOG%) else (call :fail "P1 enable fmt-pathsess" "rc %RC%")
reg query "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment" /v Path > %O%\path-on.txt 2>&1
find /i "FmtPathSess" %O%\path-on.txt >nul
call :rc0 "P2 the machine PATH holds the feature folder after enable"
if exist %R%\fmt-pathsess.log (echo PASS P3 the session program ran>> %LOG%) else (call :fail "P3 the session program ran" "no trace file")

%FM% /disable fmt-pathsess >> %LOG% 2>&1
call :rc0 "P4 disable fmt-pathsess"
reg query "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment" /v Path > %O%\path-off.txt 2>&1
find /i "FmtPathSess" %O%\path-off.txt >nul
call :rc1 "P5 the feature folder is gone from the machine PATH after disable"
fc %O%\path-before.txt %O%\path-off.txt >nul
call :rc0 "P6 the machine PATH is exactly as before, nothing else was removed"

rem cleanup
del %R%\Catalog\fmt-pathsess.ini %R%\fmt-pathsess.log 2>nul
rmdir /s /q %R%\Payload\fmt-pathsess 2>nul
echo DONE pathsess fails=%FAILS% >> %LOG%
exit /b %FAILS%

:rc0
if errorlevel 1 (call :fail %1 "rc nonzero") else (echo PASS %~1 >> %LOG%)
goto :eof
:rc1
if errorlevel 1 (echo PASS %~1 >> %LOG%) else (call :fail %1 "rc zero, wanted failure")
goto :eof
:fail
echo FAIL %~1 -- %~2>> %LOG%
set /a FAILS=%FAILS%+1
goto :eof
