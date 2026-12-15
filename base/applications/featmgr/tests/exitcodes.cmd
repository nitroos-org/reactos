@echo off
rem featmgr exit codes: a feature whose payload is not staged cannot be turned on (exit code 3, nothing changed); /disable and
rem /uninstall of a name that is not a feature are errors, a known feature that is simply not on is not. In-guest, offline fixture.
rem Result: %O%\exitcodes.txt
rem Usage: exitcodes.cmd [fixture-dir]   (default: directory of this script)
setlocal
set FX=%~dp0fixtures
if not "%1"=="" set FX=%1
set FM=%SystemRoot%\system32\featmgr.exe
set R=%SystemRoot%\Featmgr
set O=%~dp0out
mkdir %O% 2>nul
set LOG=%O%\exitcodes.txt
set FAILS=0
echo FEATMGMT exit codes> %LOG%
mkdir %R%\Catalog 2>nul
copy /y %FX%\fmt-nopayload.ini %R%\Catalog\ >nul

rem --- the payload is not staged: the exit code says so (the message alone is not enough for a script)
%FM% /enable fmt-nopayload > %O%\e1.txt 2>&1
set RC=%ERRORLEVEL%
type %O%\e1.txt >> %LOG%
if "%RC%"=="3" (echo PASS X1 enable of a feature with no staged payload exits 3 >> %LOG%) else (call :fail X1 "exit code %RC%, wanted 3")
find "not staged" %O%\e1.txt >nul
call :rc0 "X2 and says why"
%FM% /state fmt-nopayload > %O%\s.txt 2>&1
find "NotInstalled" %O%\s.txt >nul
call :rc0 "X3 nothing was changed: the feature is still NotInstalled"

rem --- a name that is not a feature
%FM% /disable fmt-nosuch-feature > %O%\e4.txt 2>&1
set RC=%ERRORLEVEL%
type %O%\e4.txt >> %LOG%
if "%RC%"=="3" (echo PASS X4 disable of an unknown name exits 3 >> %LOG%) else (call :fail X4 "exit code %RC%, wanted 3")
find "unknown feature" %O%\e4.txt >nul
call :rc0 "X5 and says so"
%FM% /uninstall fmt-nosuch-feature > %O%\e6.txt 2>&1
set RC=%ERRORLEVEL%
type %O%\e6.txt >> %LOG%
if "%RC%"=="3" (echo PASS X6 uninstall of an unknown name exits 3 >> %LOG%) else (call :fail X6 "exit code %RC%, wanted 3")

rem --- a known feature that is not on: still success, nothing to do
%FM% /disable fmt-nopayload >> %LOG% 2>&1
call :rc0 "X7 disable of a known feature that is not enabled exits 0"
%FM% /uninstall fmt-nopayload >> %LOG% 2>&1
call :rc0 "X8 uninstall of a known feature that is not installed exits 0"

rem cleanup
del %R%\Catalog\fmt-nopayload.ini 2>nul
echo DONE exitcodes fails=%FAILS% >> %LOG%
exit /b %FAILS%
:rc0
if errorlevel 1 (call :fail %1 "rc nonzero") else (echo PASS %~1 >> %LOG%)
goto :eof
:fail
echo FAIL %~1 -- %~2 >> %LOG%
set /a FAILS=%FAILS%+1
goto :eof
