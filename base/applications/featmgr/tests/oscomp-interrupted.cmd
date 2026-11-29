@echo off
rem Operating system components: the boot after a removal that was interrupted (the guest was killed in the middle of
rem "featmgr /disable <component>"). The host makes that happen; this script only looks and finishes.
rem   oscomp-interrupted.cmd snap TAG                          write the disk listing and the registry (C:\harness\out\ir-TAG.*)
rem   oscomp-interrupted.cmd again ID MEDIUM [DEPS]              after the next restart: "/enable" of the component and of DEPS, listing
rem   oscomp-interrupted.cmd after ID FIRST MEDIUM [DEPS]      state of the component, the component list, the listing; then FIRST
rem       (disable: "/disable ID /cascade", then "/enable ID" and "/enable" of each of DEPS (comma separated); enable: "/enable ID"),
rem       with the listing and the exit code after each step: C:\harness\out\ir-*
rem Needs an administrator and the medium (D:\ or a folder).
setlocal enabledelayedexpansion
set O=C:\harness\out
set F=featmgr.exe
mkdir %O% 2>nul
goto %1

:snap
dir /s /-c /a-d C:\ > %O%\ir-%2.lst 2>&1
reg query HKLM\SOFTWARE /s > %O%\ir-%2.reg1 2>&1
goto :eof

:after
set ID=%2
set FIRST=%3
set X=%4
set DEPS=%5
call :snap x interrupted
%F% /state %ID% > %O%\ir-state1.txt 2>&1
%F% /list /tier:os > %O%\ir-list1.txt 2>&1
%F% /query %ID% > %O%\ir-query1.txt 2>&1
if "%FIRST%"=="enable" goto a_enable
%F% /disable %ID% /cascade /source:%X% > %O%\ir-op1.txt 2>&1
set RC=!errorlevel!
echo !RC! > %O%\ir-op1.rc
call :snap x disabled
%F% /state %ID% > %O%\ir-state2.txt 2>&1
%F% /enable %ID% /source:%X% > %O%\ir-op2.txt 2>&1
set RC=!errorlevel!
echo !RC! > %O%\ir-op2.rc
if "%DEPS%"=="" goto a_end
for %%d in (%DEPS:,= %) do %F% /enable %%d /source:%X% >> %O%\ir-op2.txt 2>&1
goto a_end
:a_enable
%F% /enable %ID% /source:%X% > %O%\ir-op1.txt 2>&1
set RC=!errorlevel!
echo !RC! > %O%\ir-op1.rc
:a_end
%F% /state %ID% > %O%\ir-state3.txt 2>&1
%F% /list /tier:os > %O%\ir-list3.txt 2>&1
call :snap x final
echo done > %O%\ir-done.txt
goto :eof

rem oscomp-interrupted.cmd again ID MEDIUM [DEPS]: after the restart that ended the pending removal: add it again (and DEPS)
:again
set ID=%2
set X=%3
set DEPS=%4
%F% /state %ID% > %O%\ir-state4.txt 2>&1
%F% /enable %ID% /source:%X% > %O%\ir-op3.txt 2>&1
set RC=!errorlevel!
echo !RC! > %O%\ir-op3.rc
if "%DEPS%"=="" goto ag_end
for %%d in (%DEPS:,= %) do %F% /enable %%d /source:%X% >> %O%\ir-op3.txt 2>&1
:ag_end
%F% /state %ID% > %O%\ir-state5.txt 2>&1
%F% /list /tier:os > %O%\ir-list5.txt 2>&1
call :snap x final2
echo done > %O%\ir-done2.txt
goto :eof
