@echo off
rem A registry value that others set too (REG_SZ_IF_ABSENT): one that exists is left alone by install and removal, one that was written
rem is removed only while it is still exactly what was written. In-guest, offline fixture, a few seconds.
rem Result: %O%\shared-value.txt, last line DONE shared-value fails=N
rem Usage: shared-value.cmd [fixture-dir]   (default: directory of this script)
setlocal
set FX=%~dp0fixtures
if not "%1"=="" set FX=%1
set FM=%SystemRoot%\system32\featmgr.exe
set R=%SystemRoot%\Featmgr
set K=HKLM\SOFTWARE\ReactOS\Nitro\FmTest\Shared
set OURS=%SystemRoot%\fmt-shared.exe
set O=%~dp0out
mkdir %O% 2>nul
set LOG=%O%\shared-value.txt
set FAILS=0
echo FEATMGMT shared-value> %LOG%
mkdir %R%\Catalog 2>nul
mkdir %R%\Payload\fmt-shared 2>nul
copy /y %FX%\fmt-shared.ini %R%\Catalog\ >nul
copy /y %FX%\fmt-shared-setup.cmd %R%\Payload\fmt-shared\ >nul
copy /y %FX%\fmt-shared-uninst.cmd %R%\Payload\fmt-shared\ >nul
reg delete %K% /f >nul 2>&1

rem A: nobody's value: written, and gone with the key at removal
call :on A
call :is REG_SZ "%OURS%" "A1 the value is written"
call :off A
call :nokey "A2 value and key are gone"

rem B: a value of another owner
reg add %K% /ve /t REG_SZ /d "C:\mine\other.exe" /f >nul
call :keep B

rem C: the same as a REG_EXPAND_SZ
reg add %K% /ve /t REG_EXPAND_SZ /d "%%SystemRoot%%\other.exe" /f >nul
call :keep C

rem D: longer than the engine's own buffers
set L=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
set L=%L%%L%%L%%L%
set L=%L%%L%%L%%L%%L%%L%
reg add %K% /ve /t REG_SZ /d "C:\%L%\other.exe" /f >nul
call :keep D

rem E: changed after the install
call :on E
reg add %K% /ve /t REG_SZ /d "C:\mine\later.exe" /f >nul
call :off E
call :is REG_SZ "C:\mine\later.exe" "E1 a value changed after the install stays"
reg delete %K% /f >nul

rem F: the same text with another type after the install
call :on F
reg add %K% /ve /t REG_EXPAND_SZ /d "%OURS%" /f >nul
call :off F
call :is REG_EXPAND_SZ "%OURS%" "F1 a value whose type was changed stays"
reg delete %K% /f >nul

rem G: the program was removed behind the manager's back, then installed again: the value is still ours
call :on G
del /q %R%\fmt-shared.installed
call :on G2
call :is REG_SZ "%OURS%" "G1 the value is there after the second install"
call :off G
call :nokey "G2 value and key are gone after removal"

rem H: the key is another owner's and has no default value: ours is added and taken out, theirs stays
reg add %K% /v Path /t REG_SZ /d "C:\mine" /f >nul
call :on H
call :is REG_SZ "%OURS%" "H1 the value is written"
call :off H
reg query %K% /v Path 2>nul | find "C:\mine" >nul
call :rc0 "H2 the other value stays"
reg query %K% 2>nul | find "fmt-shared.exe" >nul
call :rc1 "H3 ours is gone"

%FM% /uninstall fmt-shared >nul 2>&1
del %R%\Catalog\fmt-shared.ini %R%\fmt-shared.installed 2>nul
rmdir /s /q %R%\Payload\fmt-shared 2>nul
reg delete %K% /f >nul 2>&1
echo DONE shared-value fails=%FAILS% >> %LOG%
exit /b %FAILS%

:keep
reg query %K% /ve > %O%\before.txt 2>&1
call :on %1
reg query %K% /ve > %O%\after.txt 2>&1
fc %O%\before.txt %O%\after.txt >nul
call :rc0 "%1 1 install leaves the value"
call :off %1
reg query %K% /ve > %O%\after.txt 2>&1
fc %O%\before.txt %O%\after.txt >nul
call :rc0 "%1 2 removal leaves the value"
reg delete %K% /f >nul
goto :eof
:on
%FM% /enable fmt-shared >> %LOG% 2>&1
call :rc0 "%1 enable"
goto :eof
:off
%FM% /disable fmt-shared >> %LOG% 2>&1
call :rc0 "%1 disable"
goto :eof
:is
reg query %K% /ve > %O%\v.txt 2>&1
find "%1" %O%\v.txt >nul
if errorlevel 1 (call :fail %3 "type is not %1" & goto :eof)
find /i %2 %O%\v.txt >nul
call :rc0 %3
goto :eof
:nokey
reg query %K% >nul 2>&1
call :rc1 %1
goto :eof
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
