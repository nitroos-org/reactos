@echo off
rem Operating system components: remove with "featmgr /disable <component>", add again with "/enable <component> /source:<medium>".
rem   oscomp-roundtrip.cmd 1 [MEDIUM]   the remove / add round trips (games, accessories, net-legacy; with the 32-bit side wow64 +
rem                                     gl-wow64, and vulkan + gl), the refusals, and the file counts before and after
rem   oscomp-roundtrip.cmd 2 [MEDIUM]   files in use: winmine.exe is running (moved aside, deleted at the restart), and the fonts of
rem                                     fonts-cjk (the font engine keeps them open: deleted at the restart under their own name)
rem   oscomp-roundtrip.cmd 3 [MEDIUM]   after the restart that followed stage 2: nothing is left of the removals, the components are
rem                                     added again
rem MEDIUM: the folder or drive that holds the installation disc's amd64 or i386 folder (default D:\, the first CD drive).
rem Needs the installation disc of this system, an administrator and, for the wow64 rows (amd64), C:\harness\hcount32.exe (a 32-bit
rem program that is not in SysWOW64). The system folder must still hold everything setup installed (the default installation).
rem Result lines: C:\harness\out\oscomp-N.txt, "PASS name" or "FAIL name" each; the last line is "DONE stage N". (No parentheses
rem blocks around redirections: cmd takes the closing parenthesis into the file name.)
setlocal enabledelayedexpansion
set ST=%1
set X=%2
if "%X%"=="" set X=D:\
set O=C:\harness\out
set R=%SystemRoot%
set F=featmgr.exe
set T=%O%\oscomp-%ST%.txt
mkdir %O% 2>nul
echo START stage %ST% %date% %time% > "%T%"
goto stage%ST%

:pass
echo PASS %~1 >> "%T%"
goto :eof

:fail
echo FAIL %~1 >> "%T%"
goto :eof

rem :t NAME : the command before succeeded (errorlevel 0)
:t
if errorlevel 1 goto fail
goto pass

rem :tf NAME : the command before failed (errorlevel not 0)
:tf
if errorlevel 1 goto pass
goto fail

rem :ex NAME FILE
:ex
if exist "%~2" goto pass
call :fail "%~1: %~2 is missing"
goto :eof

rem :nx NAME FILE
:nx
if not exist "%~2" goto pass
call :fail "%~1: %~2 is still there"
goto :eof

rem :same NAME A B : the two files are equal
:same
fc "%~2" "%~3" > "%~3.diff.txt"
if errorlevel 1 goto sameno
goto pass
:sameno
call :fail "%~1: differs"
goto :eof

rem :state ID WORD NAME : "featmgr /state ID" prints WORD
:state
%F% /state %~1 > %O%\state.txt 2>&1
find "%~2" %O%\state.txt > nul
call :t "%~3"
goto :eof

rem :cnt DIR OUTFILE : the files below DIR, except the component record file that the first removal creates (Panther) and the
rem aside copies of files that are in use (.fmdel): their number, and the list in OUTFILE.lst
:cnt
dir /s /b /a-d "%~1" 2>nul | find /v "Panther" | find /v ".fmdel" > "%~2.lst"
find /c /v "" "%~2.lst" > "%~2"
goto :eof

rem :sizes OUTFILE FILE... : name and size of each file
:sizes
set OUTF=%~1
echo sizes > "%OUTF%"
shift
:sizes1
if "%~1"=="" goto :eof
for %%f in ("%~1") do echo %%~nxf %%~zf >> "%OUTF%"
shift
goto sizes1

rem :gone NAME FILE... : none of the files is there
:gone
set GN=%~1
shift
:gone1
if "%~1"=="" goto :eof
call :nx "%GN%" "%~1"
shift
goto gone1

rem :chk_<id> gone|back : the registry side of a component
:chk_accessories
reg query HKCR\.rtf > nul 2>&1
if "%1"=="gone" goto chkacc1
call :t "accessories: HKCR\.rtf back"
goto :eof
:chkacc1
call :tf "accessories: HKCR\.rtf removed"
goto :eof
:chk_net-legacy
reg query HKLM\SYSTEM\CurrentControlSet\Services\tcpsvcs /v Start 2>nul | find "0x4" > nul
if "%1"=="gone" goto chknl1
call :tf "net-legacy: tcpsvcs Start is 3 again"
goto :eof
:chknl1
call :t "net-legacy: tcpsvcs Start = 4 (disabled)"
goto :eof
:chk_games
:chk_vulkan
:chk_wow64
:chk_gl-wow64
goto :eof

rem :rt ID FILE... : remove, check, add, check one component; the files named are the witnesses
:rt
set ID=%~1
shift
set W=
:rt1
if "%~1"=="" goto rt2
set W=!W! "%~1"
shift
goto rt1
:rt2
call :sizes %O%\%ID%-before.txt !W!
call :cnt "%R%" %O%\%ID%-all-before.txt
%F% /state %ID% > %O%\state.txt 2>&1
find "NotInstalled" %O%\state.txt > nul
call :tf "%ID%: not reported as removed before"
%F% /disable %ID% /source:%X% > %O%\%ID%-disable.txt 2>&1
call :t "%ID%: /disable rc 0"
call :state %ID% NotInstalled "%ID%: NotInstalled after /disable"
call :gone "%ID%: files removed" !W!
call :chk_%ID% gone
%F% /disable %ID% /source:%X% > %O%\%ID%-disable2.txt 2>&1
call :t "%ID%: /disable of a removed component rc 0"
%F% /enable %ID% /source:%X% > %O%\%ID%-enable.txt 2>&1
call :t "%ID%: /enable rc 0"
call :state %ID% Enabled "%ID%: Enabled after /enable"
call :sizes %O%\%ID%-after.txt !W!
call :same "%ID%: witness files and sizes as before" %O%\%ID%-before.txt %O%\%ID%-after.txt
call :chk_%ID% back
call :cnt "%R%" %O%\%ID%-all-after.txt
call :same "%ID%: the files of the system folder as before" %O%\%ID%-all-before.txt.lst %O%\%ID%-all-after.txt.lst
goto :eof

:stage1
%F% /list /tier:os > %O%\list-before.txt 2>&1
call :rt games "%R%\system32\sol.exe" "%R%\system32\winmine.exe" "%R%\system32\cards.dll"
call :rt accessories "%R%\system32\calc.exe" "%R%\system32\mspaint.exe" "%R%\system32\wordpad.exe"
call :rt net-legacy "%R%\system32\ftp.exe" "%R%\system32\telnet.exe" "%R%\system32\tcpsvcs.exe"
if not exist "%R%\system32\vulkan_lvp.dll" goto s1nov
rem vulkan needs gl: gl cannot be removed while vulkan is on
%F% /disable gl /source:%X% > %O%\gl-refused.txt 2>&1
call :tf "gl: /disable refused while vulkan is installed"
call :ex "gl: files still there after the refusal" "%R%\system32\libgallium_wgl.dll"
call :rt vulkan "%R%\system32\vulkan_lvp.dll" "%R%\system32\lvp_icd.json" "%R%\system32\vulkan-1.dll"
:s1nov
if not exist "%R%\SysWOW64\kernel32.dll" goto s1nowow
call :sizes %O%\wow-before.txt "%R%\SysWOW64\kernel32.dll" "%R%\SysWOW64\libgallium_wgl.dll" "%R%\SysWOW64\ole32.dll"
call :cnt "%R%" %O%\wow-all-before.txt
C:\harness\hcount32.exe > %O%\wow-run-before.txt 2>&1
call :t "wow64: a 32-bit program runs before"
%F% /disable wow64 /source:%X% > %O%\wow64-refused.txt 2>&1
call :tf "wow64: /disable refused while gl-wow64 is installed"
call :ex "wow64: files still there after the refusal" "%R%\SysWOW64\kernel32.dll"
%F% /disable wow64 /cascade /source:%X% > %O%\wow64-cascade.txt 2>&1
call :t "wow64: /disable /cascade rc 0"
call :state wow64 NotInstalled "wow64: NotInstalled"
call :state gl-wow64 NotInstalled "gl-wow64: NotInstalled with it"
call :nx "wow64: SysWOW64\kernel32.dll is gone" "%R%\SysWOW64\kernel32.dll"
call :nx "gl-wow64: SysWOW64\libgallium_wgl.dll is gone" "%R%\SysWOW64\libgallium_wgl.dll"
C:\harness\hcount32.exe > %O%\wow-run-gone.txt 2>&1
set RC=!errorlevel!
echo errorlevel after the removal: !RC! >> %O%\wow-run-gone.txt
if "!RC!"=="0" goto wowrun1
call :pass "wow64: a 32-bit program does not run without it"
goto wowrun2
:wowrun1
call :fail "wow64: a 32-bit program does not run without it"
:wowrun2
rem DLLs that a 32-bit program had loaded are moved aside and deleted at the restart: adding wow64 again waits for it. The
rem rest of the wow64 rows (add again, 32-bit program runs, files as before) are in stage 3, after the restart.
dir /b "%R%\SysWOW64\*.fmdel" > nul 2>&1
set ASIDE=!errorlevel!
%F% /enable wow64 /source:%X% > %O%\wow64-enable-early.txt 2>&1
if "!ASIDE!"=="0" goto w1ref
call :t "wow64: /enable rc 0 (nothing was in use)"
goto s1nowow
:w1ref
call :tf "wow64: /enable is refused while the removal waits for the restart"
echo INFO SysWOW64 holds files that wait for the restart >> "%T%"
:s1nowow
%F% /disable games /source:C:\nosuchmedium > %O%\nomedium.txt 2>&1
call :tf "no medium: refused"
call :ex "no medium: nothing was removed" "%R%\system32\winmine.exe"
call :state games Enabled "no medium: games still Enabled"
%F% /list /tier:os > %O%\list-after.txt 2>&1
find "games" %O%\list-after.txt > nul
call :t "the component list names the components after the first removal"
echo DONE stage 1 >> "%T%"
goto :eof

:stage2
rem a program of the component is running: its file cannot be deleted
start "" "%R%\system32\winmine.exe"
ping -n 6 127.0.0.1 > nul
tasklist 2>nul | find /i "winmine" > nul
call :t "winmine.exe is running"
%F% /disable games /source:%X% > %O%\p-disable.txt 2>&1
call :t "games: /disable rc 0 with a program of it running"
dir /b "%R%\system32\winmine*" > %O%\p-dir.txt 2>&1
type %O%\p-dir.txt >> "%T%"
call :state games NotInstalled "games: NotInstalled"
call :nx "a file that is not in use is deleted at once: sol.exe" "%R%\system32\sol.exe"
rem the fonts: the font engine keeps the files open
%F% /disable fonts-cjk /source:%X% > %O%\f-disable.txt 2>&1
call :t "fonts-cjk: /disable rc 0"
call :state fonts-cjk NotInstalled "fonts-cjk: NotInstalled"
reg query "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Fonts" 2>nul | find "NotoSansSC" > nul
call :tf "fonts-cjk: the Fonts value is removed"
if not exist "%R%\Fonts\NotoSansSC-Regular.otf" goto f2gone
echo INFO the font files wait for the restart >> "%T%"
%F% /enable fonts-cjk /source:%X% > %O%\f-enable-early.txt 2>&1
call :tf "fonts-cjk: /enable is refused until the restart while the font files wait to be deleted"
goto f2end
:f2gone
echo INFO the font files were deleted at once >> "%T%"
:f2end
echo DONE stage 2 >> "%T%"
goto :eof

:stage3
dir /b "%R%\system32\winmine*" > %O%\p3-dir.txt 2>&1
call :nx "winmine.exe: no aside copy after the restart" "%R%\system32\winmine.exe.fmdel"
call :nx "winmine.exe is not left over from the removal" "%R%\system32\winmine.exe"
call :state games NotInstalled "games: still NotInstalled after the restart"
%F% /enable games /source:%X% > %O%\p3-enable.txt 2>&1
call :t "games: /enable rc 0 after the restart"
call :ex "winmine.exe is back" "%R%\system32\winmine.exe"
call :ex "sol.exe is back" "%R%\system32\sol.exe"
call :nx "fonts-cjk: NotoSansSC-Regular.otf was deleted at the restart" "%R%\Fonts\NotoSansSC-Regular.otf"
call :nx "fonts-cjk: NotoSansKR-Regular.otf was deleted at the restart" "%R%\Fonts\NotoSansKR-Regular.otf"
%F% /enable fonts-cjk /source:%X% > %O%\f3-enable.txt 2>&1
call :t "fonts-cjk: /enable rc 0 after the restart"
call :ex "fonts-cjk: NotoSansSC-Regular.otf is back" "%R%\Fonts\NotoSansSC-Regular.otf"
reg query "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Fonts" 2>nul | find "NotoSansSC" > nul
call :t "fonts-cjk: the Fonts value is back"
if not exist %O%\wow-before.txt goto s3nowow
rem the 32-bit side (removed in stage 1, amd64 only)
%F% /state wow64 > %O%\state.txt 2>&1
find "NotInstalled" %O%\state.txt > nul
if errorlevel 1 goto s3wowon
%F% /enable wow64 /source:%X% > %O%\w3-wow64-enable.txt 2>&1
call :t "wow64: /enable rc 0 after the restart"
:s3wowon
call :state wow64 Enabled "wow64: Enabled"
C:\harness\hcount32.exe > %O%\wow-run-back.txt 2>&1
call :t "wow64: a 32-bit program runs again"
call :state gl-wow64 NotInstalled "gl-wow64: stays out until asked for"
%F% /enable gl-wow64 /source:%X% > %O%\w3-gl-wow64-enable.txt 2>&1
call :t "gl-wow64: /enable rc 0"
call :state gl-wow64 Enabled "gl-wow64: Enabled"
call :sizes %O%\wow-after.txt "%R%\SysWOW64\kernel32.dll" "%R%\SysWOW64\libgallium_wgl.dll" "%R%\SysWOW64\ole32.dll"
call :same "wow64: witness files and sizes as before" %O%\wow-before.txt %O%\wow-after.txt
call :cnt "%R%" %O%\wow-all-after.txt
call :same "wow64: the files of the system folder as before" %O%\wow-all-before.txt.lst %O%\wow-all-after.txt.lst
:s3nowow
echo DONE stage 3 >> "%T%"
goto :eof
