@echo off
rem Operating system components: what a components.inf of a medium may name. Every sub-folder of VARIANTS is a copy of the text files of
rem an installation medium (components.inf, txtsetup.sif, reactos.inf, registry.inf, the cabinets' file lists, the first bytes of
rem reactos.cab) whose components.inf has ONE changed entry; the folders are made by the host.
rem   oscomp-medium-safety.cmd MODE ID VARIANTS      MODE: disable or enable; ID: the component the entry belongs to
rem For each folder (in name order) the disk listing (name and size of every file of the system volume) and the registry are written
rem before and after "featmgr /MODE ID /source:<folder>", with its output and exit code: C:\harness\out\ms-<folder>-*. The folders that
rem name an entry that cannot be right (a '..' element, a rooted path, a drive letter, a trailing wildcard, a protected system file, a
rem registry entry that owns a whole hive) must be refused with exit code not 0 and nothing changed; the folder "zz-control" is an
rem unchanged copy and must work. The host compares the listings. Needs an administrator.
setlocal enabledelayedexpansion
set MODE=%1
set ID=%2
set VD=%3
set F=featmgr.exe
set O=C:\harness\out
mkdir %O% 2>nul
for /d %%v in (%VD%\*) do call :one %%~nxv %%v
echo done > %O%\ms-done.txt
goto :eof

:one
dir /s /-c /a-d C:\ > %O%\ms-%1-before.lst 2>&1
reg query HKLM\SOFTWARE /s > %O%\ms-%1-before.reg1 2>&1
%F% /%MODE% %ID% /source:%2 > %O%\ms-%1.txt 2>&1
set RC=!errorlevel!
echo !RC! > %O%\ms-%1.rc
dir /s /-c /a-d C:\ > %O%\ms-%1-after.lst 2>&1
reg query HKLM\SOFTWARE /s > %O%\ms-%1-after.reg1 2>&1
goto :eof
