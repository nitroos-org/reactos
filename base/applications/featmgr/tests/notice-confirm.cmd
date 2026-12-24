@echo off
rem A feature whose notice must be confirmed (NoticeConfirm=1) is turned on only after somebody confirmed it, wherever the request
rem comes from: the command line, a dependency of another feature. In-guest, offline fixtures. Result: %O%\noticeconfirm.txt
rem Usage: notice-confirm.cmd [fixture-dir]   (default: directory of this script)
setlocal
set FX=%~dp0fixtures
if not "%1"=="" set FX=%1
set FM=%SystemRoot%\system32\featmgr.exe
set R=%SystemRoot%\Featmgr
set O=%~dp0out
mkdir %O% 2>nul
set LOG=%O%\noticeconfirm.txt
set FAILS=0
echo FEATMGMT notice confirmation> %LOG%
mkdir %R%\Catalog 2>nul
copy /y %FX%\fmt-confirm.ini %R%\Catalog\ >nul
copy /y %FX%\fmt-needsconfirm.ini %R%\Catalog\ >nul
reg delete HKLM\SOFTWARE\ReactOS\Nitro\FmTest /v Confirm /f >nul 2>&1
reg delete HKLM\SOFTWARE\ReactOS\Nitro\FmTest /v NeedsConfirm /f >nul 2>&1

rem --- the command line without /accept-notice (an answer file's Install= and first-boot runs go through this: no switch can be added there)
%FM% /enable fmt-confirm > %O%\n1.txt 2>&1
call :rc1 "N1 /enable without /accept-notice fails"
type %O%\n1.txt >> %LOG%
reg query HKLM\SOFTWARE\ReactOS\Nitro\FmTest /v Confirm >nul 2>&1
call :rc1 "N2 nothing was changed"

rem --- a dependency of another feature: the other feature has no notice, so the command line lets it through and the engine must refuse
%FM% /enable fmt-needsconfirm > %O%\n3.txt 2>&1
call :rc1 "N3 a feature that needs a notice feature is refused"
type %O%\n3.txt >> %LOG%
find "fmt-confirm" %O%\n3.txt >nul
call :rc0 "N4 the message names the dependency"
reg query HKLM\SOFTWARE\ReactOS\Nitro\FmTest /v Confirm >nul 2>&1
call :rc1 "N5 the dependency was not turned on"
reg query HKLM\SOFTWARE\ReactOS\Nitro\FmTest /v NeedsConfirm >nul 2>&1
call :rc1 "N6 the dependent was not turned on"

rem --- /accept-notice given for the dependent confirms the notice of the dependent only, not of what it needs
%FM% /enable fmt-needsconfirm /accept-notice > %O%\n7.txt 2>&1
call :rc1 "N7 /accept-notice on the dependent does not confirm the dependency's notice"
reg query HKLM\SOFTWARE\ReactOS\Nitro\FmTest /v Confirm >nul 2>&1
call :rc1 "N8 the dependency was still not turned on"

rem --- confirmed for the feature itself: turned on
%FM% /enable fmt-confirm /accept-notice > %O%\n9.txt 2>&1
call :rc0 "N9 /enable with /accept-notice turns it on"
type %O%\n9.txt >> %LOG%
reg query HKLM\SOFTWARE\ReactOS\Nitro\FmTest /v Confirm >nul 2>&1
call :rc0 "N10 and its registry value is there"

rem --- the confirmation was for that one operation: after turning it off, a plain /enable is refused again
%FM% /disable fmt-confirm >> %LOG% 2>&1
call :rc0 "N11 disable"
%FM% /enable fmt-confirm > %O%\n12.txt 2>&1
call :rc1 "N12 a second /enable without /accept-notice is refused again"

rem --- once the notice feature is on, the dependent turns on (nothing is left to confirm)
%FM% /enable fmt-confirm /accept-notice >> %LOG% 2>&1
%FM% /enable fmt-needsconfirm > %O%\n13.txt 2>&1
call :rc0 "N13 with the dependency on, the dependent turns on"

rem cleanup
%FM% /disable fmt-needsconfirm >nul 2>&1
%FM% /disable fmt-confirm >nul 2>&1
del %R%\Catalog\fmt-confirm.ini %R%\Catalog\fmt-needsconfirm.ini 2>nul
echo DONE notice-confirm fails=%FAILS% >> %LOG%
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
