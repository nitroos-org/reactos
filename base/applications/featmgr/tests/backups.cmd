@echo off
rem A pack that replaces a file: the original is kept while the pack is on and is back, with the registry values and the PATH, when the
rem pack is off; twice in a row. In-guest, offline fixture, a few seconds. Result: %O%\backups.txt, last line DONE backups fails=N
rem Usage: backups.cmd [fixture-dir]   (default: directory of this script)
setlocal
set FX=%~dp0fixtures
if not "%1"=="" set FX=%1
set FM=%SystemRoot%\system32\featmgr.exe
set R=%SystemRoot%\Featmgr
set REC=HKLM\SOFTWARE\ReactOS\Nitro\OptionalFeatures\fmt-bak
set K1=HKLM\SOFTWARE\ReactOS\Nitro\FmTest
set K2=HKLM\SYSTEM\CurrentControlSet\Control\FmTest
set K3=HKCU\Software\FmTest
set O=%~dp0out
mkdir %O% 2>nul
set LOG=%O%\backups.txt
set FAILS=0
echo FEATMGMT backups> %LOG%
mkdir %R%\Catalog 2>nul
mkdir %R%\Payload\fmt-bak 2>nul
copy /y %FX%\fmt-bak.ini %R%\Catalog\ >nul
copy /y %FX%\fmt-bak1.txt %R%\Payload\fmt-bak\ >nul
copy /y %FX%\fmt-bak2.txt %R%\Payload\fmt-bak\ >nul
copy /y %FX%\fmt-hook.cmd %R%\Payload\fmt-bak\ >nul
echo the original file> %R%\fmt-bak1.out
copy /y %R%\fmt-bak1.out %O%\orig.txt >nul
del %R%\fmt-bak2.out 2>nul
for %%k in (%K1% %K2% %K3%) do reg add %%k /v Bak /t REG_SZ /d original /f >nul
reg query "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment" /v Path > %O%\path0.txt 2>&1

call :cycle 1
rem the service manager drops a deleted service a little later: a second enable may have to wait for that
call :gone FmtBakSvc
call :cycle 2

rem cleanup
%FM% /uninstall fmt-bak >nul 2>&1
del %R%\Catalog\fmt-bak.ini %R%\fmt-bak1.out %R%\fmt-hook.log 2>nul
rmdir /s /q %R%\Payload\fmt-bak 2>nul
reg delete %K1% /v Bak /f >nul 2>&1
reg delete %K2% /f >nul 2>&1
reg delete %K3% /f >nul 2>&1
echo DONE backups fails=%FAILS% >> %LOG%
exit /b %FAILS%

:cycle
%FM% /enable fmt-bak >> %LOG% 2>&1
call :rc0 "B%1.1 enable"
fc %R%\fmt-bak1.out %FX%\fmt-bak1.txt >nul
call :rc0 "B%1.2 the pack's file is in place"
fc %R%\fmt-bak1.out.fmbak %O%\orig.txt >nul
call :rc0 "B%1.3 the original is kept beside it"
if exist %R%\fmt-bak2.out (echo PASS B%1.4 the file without an original is in place>> %LOG%) else (call :fail "B%1.4 the file without an original is in place" "missing")
%FM% /state fmt-bak > %O%\s.txt 2>&1
find "Enabled" %O%\s.txt >nul
call :rc0 "B%1.5 state Enabled"
for %%k in (%K1% %K2% %K3%) do call :val %%k pack "B%1.6 value of the pack"
%FM% /disable fmt-bak >> %LOG% 2>&1
call :rc0 "B%1.7 disable"
fc %R%\fmt-bak1.out %O%\orig.txt >nul
call :rc0 "B%1.8 the original is back"
if exist %R%\fmt-bak1.out.fmbak* (call :fail "B%1.9 no backup is left" "there is one") else (echo PASS B%1.9 no backup is left>> %LOG%)
if exist %R%\fmt-bak2.out (call :fail "B%1.10 the other file is gone" "still there") else (echo PASS B%1.10 the other file is gone>> %LOG%)
for %%k in (%K1% %K2% %K3%) do call :val %%k original "B%1.11 value as before"
reg query "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment" /v Path > %O%\path1.txt 2>&1
fc %O%\path0.txt %O%\path1.txt >nul
call :rc0 "B%1.12 the machine PATH as before"
for %%v in (Files Backups RegUndo Services PathUndo) do call :noval %%v "B%1.13 nothing left to undo"
goto :eof

:val
reg query %1 /v Bak > %O%\v.txt 2>&1
find "%2" %O%\v.txt >nul
call :rc0 "%~3, %1"
goto :eof
:noval
reg query %REC% /v %1 >nul 2>&1
call :rc1 "%~2, %1"
goto :eof
:gone
set /a TRIES=0
:gone1
sc qc %1 >nul 2>&1
if errorlevel 1 goto :eof
set /a TRIES=%TRIES%+1
if %TRIES% geq 90 goto :eof
ping -n 2 127.0.0.1 >nul
goto :gone1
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
