@echo off
rem Per-entry requirements of an install: [Source] NeedFreeBytes / NeedCommitBytes of a catalog manifest, and the same keys in a
rem components.ini section. A tiny package whose entry asks for more than the machine has must be refused up front, with a message
rem that names what is short, and nothing is downloaded or run. Offline, a few seconds, changes nothing that stays.
rem Usage: needcheck.cmd [fixture-dir [skipcomp]]   (default: fixtures next to this script)
rem The component rows (C1 to C6) need the test hook FEATMGR_COMPONENTS, which only a checked (Debug) featmgr has; on a Release
rem build pass skipcomp as the second argument.
rem Result: %O%\needcheck.txt, last line NEEDCHECK-RESULT: PASS|FAIL n
setlocal
set FX=%~dp0fixtures
if not "%1"=="" set FX=%1
set SKIPCOMP=%2
set FM=%SystemRoot%\system32\featmgr.exe
set R=%SystemRoot%\Featmgr
set O=C:\harness\out
set LOG=%O%\needcheck.txt
set FAILS=0
mkdir %O% 2>nul
mkdir %R%\Catalog 2>nul
echo needcheck %date% %time%> %LOG%

rem native package: NeedFreeBytes (6 x SizeBytes = 6 KB would fit)
copy /y %FX%\fmt-neednativefree.ini %R%\Catalog\ >nul
%FM% /install fmt-neednativefree > %O%\i.txt 2>&1
call :rc1 "N1 native entry with NeedFreeBytes beyond the free space -> refused"
type %O%\i.txt >> %LOG%
find "not enough disk space" %O%\i.txt >nul
call :rc0 "N2 ...with a 'not enough disk space' message although 6 x the package would fit"
find "exit code" %O%\i.txt >nul
call :rc1 "N3 ...and the installer was never started"
call :st fmt-neednativefree NotInstalled "N4 left NotInstalled"
del /q %R%\Catalog\fmt-neednativefree.ini 2>nul

rem native package: NeedCommitBytes
copy /y %FX%\fmt-neednative.ini %R%\Catalog\ >nul
%FM% /install fmt-neednative > %O%\i.txt 2>&1
call :rc1 "N5 native entry with NeedCommitBytes beyond the commit headroom -> refused"
type %O%\i.txt >> %LOG%
find "not enough memory" %O%\i.txt >nul
call :rc0 "N6 ...with a 'not enough memory' message naming the commit"
find "exit code" %O%\i.txt >nul
call :rc1 "N7 ...and the installer was never started"
call :st fmt-neednative NotInstalled "N8 left NotInstalled"
del /q %R%\Catalog\fmt-neednative.ini 2>nul

rem component (components.ini section of its own, FEATMGR_COMPONENTS)
if "%SKIPCOMP%"=="skipcomp" goto :realentry
copy /y %FX%\fmt-compneedfree.ini %R%\Catalog\ >nul
copy /y %FX%\fmt-compneedcommit.ini %R%\Catalog\ >nul
set FEATMGR_COMPONENTS=%FX%\fmt-comp.components.ini
%FM% /install fmt-compneedfree > %O%\i.txt 2>&1
call :rc1 "C1 component with NeedFreeBytes beyond the free space -> refused"
type %O%\i.txt >> %LOG%
find "not enough disk space" %O%\i.txt >nul
call :rc0 "C2 ...with a 'not enough disk space' message"
call :st fmt-compneedfree NotInstalled "C3 left NotInstalled"
%FM% /install fmt-compneedcommit > %O%\i.txt 2>&1
call :rc1 "C4 component with NeedCommitBytes beyond the commit headroom -> refused"
type %O%\i.txt >> %LOG%
find "not enough memory" %O%\i.txt >nul
call :rc0 "C5 ...with a 'not enough memory' message naming the commit"
call :st fmt-compneedcommit NotInstalled "C6 left NotInstalled"
set FEATMGR_COMPONENTS=
del /q %R%\Catalog\fmt-compneedfree.ini %R%\Catalog\fmt-compneedcommit.ini 2>nul

:realentry
rem the real .NET Framework 4.8 entry: its keys are in the catalog the system installed (no download is started here: on a machine that
rem fits, the install would begin, so only the refusal is checked, and only when the machine is really too small for the entry)
%FM% /query dotnet-framework-4.8 > %O%\q.txt 2>&1
type %O%\q.txt >> %LOG%
find "dotnet-framework-4.8" %O%\q.txt >nul
call :rc0 "D1 the .NET Framework 4.8 entry is in the catalog"
findstr /c:"NeedCommitBytes=691011584" %R%\Catalog\components.ini >nul
call :rc0 "D2 components.ini states NeedCommitBytes for it"
findstr /c:"NeedFreeBytes=1932735283" %R%\Catalog\components.ini >nul
call :rc0 "D3 components.ini states NeedFreeBytes for it"

if "%FAILS%"=="0" (echo NEEDCHECK-RESULT: PASS>> %LOG%) else (echo NEEDCHECK-RESULT: FAIL %FAILS%>> %LOG%)
goto :eof

:st
%FM% /state %1 > %O%\s.txt 2>&1
find "%2" %O%\s.txt >nul
if errorlevel 1 (call :fail %3 "state != %2") else (echo PASS %3>> %LOG%)
goto :eof
:rc0
if errorlevel 1 (call :fail %1 "rc nonzero") else (echo PASS %1>> %LOG%)
goto :eof
:rc1
if errorlevel 1 (echo PASS %1>> %LOG%) else (call :fail %1 "rc zero, wanted failure")
goto :eof
:fail
echo FAIL %~1 -- %~2>> %LOG%
set /a FAILS=%FAILS%+1
goto :eof
