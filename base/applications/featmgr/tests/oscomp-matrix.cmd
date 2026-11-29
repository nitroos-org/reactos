@echo off
rem Operating system components, one by one on a system whose setup recorded its component choice (or on a default install): remove
rem and add every component of a list, with a restart after each step, and write what changed on the disk and in the registry.
rem   oscomp-matrix.cmd [MEDIUM]       one step per boot; the caller restarts the guest after each run until C:\harness\mx\done exists
rem MEDIUM: the folder or drive of the installation disc (default D:\). C:\harness\mx\list.txt: one line per component, "id dependents"
rem (dependents: the components that need it, comma separated, or - for none), in the order they are tried.
rem Per component two boots. Boot A: listing and registry before; if it has installed dependents, "/disable" without "/cascade" (must be
rem refused: listing and registry again); then the first operation (installed: "/disable" or "/disable /cascade"; left out: "/enable");
rem listing and registry after. Boot B (after the restart that ends a pending removal): listing, the second operation (installed:
rem "/enable" of it and of the dependents it took with it; left out: "/disable"), listing after. The files C:\harness\out\mx-<n>-<A|B>-*
rem hold the listings (dir /s of the system volume: sizes) and "reg query /s" of HKLM\SOFTWARE and HKLM\SYSTEM\CurrentControlSet\Services;
rem mx-<n>-*.rc the exit codes. The host compares them (what changed must be what the component's section of components.inf names).
setlocal enabledelayedexpansion
set X=%1
if "%X%"=="" set X=D:\
set F=featmgr.exe
set MX=C:\harness\mx
set O=C:\harness\out
mkdir %O% 2>nul
if exist %MX%\done goto :eof
if not exist %MX%\step.txt echo 1 A> %MX%\step.txt
set I=
set P=
for /f "tokens=1,2" %%a in (%MX%\step.txt) do set I=%%a& set P=%%b
set ID=
set DEP=
set K=0
set CAS=-
for /f "tokens=1,2,3" %%a in (%MX%\list.txt) do call :pick %%a %%b %%c
if "%ID%"=="" goto finish
goto phase%P%

:pick
set /a K=K+1
if "%K%"=="%I%" set ID=%1& set DEP=%2& set CAS=%3
goto :eof

rem :snap TAG : the disk listing (name and size of every file of the system volume) and the registry
:snap
dir /s /-c /a-d C:\ > %O%\mx-%I%-%1.lst 2>&1
reg query HKLM\SOFTWARE /s > %O%\mx-%I%-%1.reg1 2>&1
reg query HKLM\SYSTEM\CurrentControlSet\Services /s > %O%\mx-%I%-%1.reg2 2>&1
goto :eof

rem :depchk ID : a dependent that is installed (a system without a record reports "Unknown" for it: installed)
:depchk
%F% /state %1 > %O%\mx-%I%-dstate.txt 2>&1
find "NotInstalled" %O%\mx-%I%-dstate.txt > nul
if not errorlevel 1 goto :eof
set HASDEP=1
echo %1 >> %O%\mx-%I%-deps.txt
goto :eof

:phaseA
echo %ID% %DEP% > %O%\mx-%I%-id.txt
%F% /state %ID% > %O%\mx-%I%-state0.txt 2>&1
find "NotInstalled" %O%\mx-%I%-state0.txt > nul
if errorlevel 1 (set INST=1) else (set INST=0)
echo !INST!> %O%\mx-%I%-inst.txt
call :snap A-before
if "!INST!"=="0" goto a_enable
set HASDEP=0
if exist %O%\mx-%I%-deps.txt del %O%\mx-%I%-deps.txt
if not "%DEP%"=="-" for %%d in (%DEP:,= %) do call :depchk %%d
rem a component that is the installed form of a feature (powershell7) is refused without /cascade, too
if "%CAS%"=="cascade" set HASDEP=1
if "!HASDEP!"=="0" goto a_plain
rem installed with dependents: first without /cascade: refused, nothing changes
%F% /disable %ID% /source:%X% > %O%\mx-%I%-refuse.txt 2>&1
set RC=!errorlevel!
echo !RC!> %O%\mx-%I%-refuse.rc
call :snap A-refused
%F% /disable %ID% /cascade /source:%X% > %O%\mx-%I%-op1.txt 2>&1
set RC=!errorlevel!
goto a_done
:a_plain
%F% /disable %ID% /source:%X% > %O%\mx-%I%-op1.txt 2>&1
set RC=!errorlevel!
goto a_done
:a_enable
%F% /enable %ID% /source:%X% > %O%\mx-%I%-op1.txt 2>&1
set RC=!errorlevel!
:a_done
echo !RC!> %O%\mx-%I%-op1.rc
call :snap A-after
echo %I% B> %MX%\step.txt
goto :eof

:phaseB
set /p INST=<%O%\mx-%I%-inst.txt
call :snap B-before
if "!INST!"=="0" goto b_disable
%F% /enable %ID% /source:%X% > %O%\mx-%I%-op2.txt 2>&1
set RC=!errorlevel!
if not exist %O%\mx-%I%-deps.txt goto b_done
for /f %%d in (%O%\mx-%I%-deps.txt) do %F% /enable %%d /source:%X% >> %O%\mx-%I%-op2.txt 2>&1
goto b_done
:b_disable
%F% /disable %ID% /source:%X% > %O%\mx-%I%-op2.txt 2>&1
set RC=!errorlevel!
:b_done
echo !RC!> %O%\mx-%I%-op2.rc
call :snap B-after
set /a N=%I%+1
echo !N! A> %MX%\step.txt
goto :eof

:finish
call :snap Z-final
echo done> %MX%\done
goto :eof
