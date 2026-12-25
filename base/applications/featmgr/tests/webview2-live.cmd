@echo off
rem WebView2 runtime entry (webview2-runtime): the notice must be confirmed, a file with no valid Microsoft signature is not used,
rem the real download is verified and installed, and the runtime registers its version. Needs internet (about 295 MB) and a
rem system where the runtime is not installed. Optional: %1 = a WebView2 host program (path), %2 = its WebView2Loader.dll; it is run
rem once and must report a created controller, a finished navigation and a script result in its log (the host is not part of the tree).
rem Run from a directory holding unsigned.exe (any PE file without a signature). Result: %O%\wv2live.txt, last line WV2LIVE-RESULT: PASS|FAIL n
setlocal
set FM=%SystemRoot%\system32\featmgr.exe
set R=%SystemRoot%\Featmgr
set O=C:\harness\out
set LOG=%O%\wv2live.txt
set FAILS=0
set ID=webview2-runtime
set KEY=HKLM\SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}
if /i "%PROCESSOR_ARCHITECTURE%"=="x86" if not defined PROCESSOR_ARCHITEW6432 set KEY=HKLM\SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}
mkdir %O% 2>nul
echo webview2 live test %date% %time%> %LOG%

call :st NotInstalled "W1 NotInstalled before"

%FM% /enable %ID% > %O%\w2.txt 2>&1
call :rc1 "W2 the notice is not confirmed: nothing is installed (exit code not 0)"
find "accept-notice" %O%\w2.txt >nul
call :rc0 "W3 the message names /accept-notice"
call :st NotInstalled "W4 still NotInstalled"
dir /b %R%\Downloads 2>nul | find /i "WebView2" >nul
call :rc1 "W5 nothing was downloaded"

rem a copy in the download folder that is not signed is refused, then the real file is downloaded and verified
set DL=MicrosoftEdgeWebView2RuntimeInstallerX64.exe
if /i "%PROCESSOR_ARCHITECTURE%"=="x86" if not defined PROCESSOR_ARCHITEW6432 set DL=MicrosoftEdgeWebView2RuntimeInstallerX86.exe
mkdir %R%\Downloads 2>nul
copy /y %~dp0unsigned.exe %R%\Downloads\%DL% >nul
%FM% /enable %ID% /accept-notice > %O%\w6.txt 2>&1
call :rc0 "W6 install with the notice confirmed"
type %O%\w6.txt >> %LOG%
find "WinVerifyTrust returned" %O%\w6.txt >nul
call :rc0 "W7 the unsigned copy in the download folder was refused (reason in the log)"
find "signed by Microsoft Corporation" %O%\w6.txt >nul
call :rc0 "W8 the download was accepted by its Microsoft signature"
call :st Enabled "W9 Enabled after the install"
reg query %KEY% /v pv > %O%\w10.txt 2>&1
call :rc0 "W10 the runtime registered its version (pv)"
type %O%\w10.txt >> %LOG%
call :ex %R%\Downloads\%DL% 0 "W11 the installer file is deleted after a successful install"

if "%1"=="" goto done
mkdir %O%\wv2ud 2>nul
start /wait "" %1 %2 %O%\wv2ud %O%\wv2host 90
find "controller-created hr=0x00000000" %O%\wv2host.log >nul
call :rc0 "W12 the host created a controller"
find "navigation-completed success=1" %O%\wv2host.log >nul
call :rc0 "W13 the host's page finished loading"
find "script-result" %O%\wv2host.log >nul
call :rc0 "W14 a script ran in the page"
type %O%\wv2host.log >> %LOG%

:done
if "%FAILS%"=="0" (echo WV2LIVE-RESULT: PASS>> %LOG%) else (echo WV2LIVE-RESULT: FAIL %FAILS% >> %LOG%)
goto :eof

:st
%FM% /state %ID% > %O%\s.txt 2>&1
find "%1" %O%\s.txt >nul
if errorlevel 1 (call :fail %2 "state != %1") else (echo PASS %2>> %LOG%)
goto :eof
:ex
if exist %1 (set GOT=1) else (set GOT=0)
if "%GOT%"=="%2" (echo PASS %3>> %LOG%) else (call :fail %3 "exist=%GOT% want %2")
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
