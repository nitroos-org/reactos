
project(featmgr)

include_directories(${CMAKE_CURRENT_SOURCE_DIR})

# --- CLI frontend (automation): featmgr /list /query /enable /disable ---
add_executable(featmgr cli.c engine.c components.c oscomp.c shelldefaults.c rapps_import.c native.c natgen.c zipinst.c rappsdb.c scoop.c scooproot.c scoopdefaults.c featmgr.rc)
set_module_type(featmgr win32cui UNICODE)
target_link_libraries(featmgr uuid minizip zlib)
add_importlibs(featmgr advapi32 shlwapi shell32 ole32 user32 gdi32 wininet crypt32 wintrust setupapi netapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET featmgr DESTINATION reactos/system32 FOR all)

# --- refreshenv: re-read PATH into the cmd / PowerShell window that is open (a child like featmgr cannot) ---
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/refreshenv.cmd DESTINATION reactos/system32 FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/refreshenv.ps1 DESTINATION reactos/system32 FOR all)

# --- GUI applet: "Optional Features" (Turn features on/off) ---
add_executable(optfeatures gui.c featwin.c progwin.c firstboot.c engine.c components.c oscomp.c shelldefaults.c rapps_import.c native.c zipinst.c rappsdb.c scoop.c scooproot.c scoopdefaults.c optfeatures.rc)
set_module_type(optfeatures win32gui UNICODE)
target_link_libraries(optfeatures uuid minizip zlib)
add_importlibs(optfeatures advapi32 shlwapi shell32 ole32 comctl32 user32 gdi32 wininet crypt32 wintrust setupapi version netapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET optfeatures DESTINATION reactos/system32 FOR all)

# "featmgr /enable wow64" after the installation registers the 32-bit COM servers with the code and the list that setup's
# second stage uses (dll/win32/syssetup/wow64reg.c, [Wow64RegisterCore] / [Wow64RegisterExtra] of syssetup.inf)
if(SYSWOW64)
    foreach(_fm_target featmgr optfeatures)
        target_sources(${_fm_target} PRIVATE ${CMAKE_SOURCE_DIR}/dll/win32/syssetup/wow64reg.c)
        target_compile_definitions(${_fm_target} PRIVATE FEATMGR_WOW64REG)
    endforeach()
endif()

# --- optionalfeatures.exe: the Windows name; launches optfeatures.exe (no Control Panel icon, appwiz.cpl hosts it) ---
add_executable(optionalfeatures optionalfeatures.c optionalfeatures.rc)
set_module_type(optionalfeatures win32gui UNICODE)
add_importlibs(optionalfeatures shell32 user32 msvcrt kernel32)
add_cd_file(TARGET optionalfeatures DESTINATION reactos/system32 FOR all)

# --- ship the feature catalog + proof-feature payload into the image ---
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/gl-sw-pack.ini
            DESTINATION reactos/Featmgr/Catalog FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/lavapipe-pack.ini
            DESTINATION reactos/Featmgr/Catalog FOR all)
# Optional AAC-LC decoder add-on (hosted payload: the DLLs are not in the image; dll/3rdparty/nitro-aacdec)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/aac-lc.ini
            DESTINATION reactos/Featmgr/Catalog FOR all)
# Optional full AAC decoder add-on (LC + HE-AAC + HE-AAC v2; replaces aac-lc when turned on)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/aac.ini
            DESTINATION reactos/Featmgr/Catalog FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/winfsp.ini
            DESTINATION reactos/Featmgr/Catalog FOR all)
# Optional Remote Desktop (RDP) server, built out of tree (pkg repository): this is only its catalog entry, hidden on i386, OFF by default
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/nitro-rdp.ini
            DESTINATION reactos/Featmgr/Catalog FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/payload/gl-sw-pack/glsw-pack.txt
            DESTINATION reactos/Featmgr/Payload/gl-sw-pack FOR all)

# --- PowerShell 7 (LTS) and Firefox: software-tier entries, amd64 and i386. Only amd64 has the PowerShell 7 preinstall below;
# i386 lists both and downloads them on request (the catalog entry catalog/x86/powershell-7.ini carries the name powershell-7.ini on the CD). ---
# The manifest always ships (Provider=native). The official MSI (MIT) is NOT in git: stage-powershell7.sh downloads it
# at configure time from the pinned release URL and checks the pinned SHA-256 (POWERSHELL7_MSI=<file> for an offline
# host). When it is staged, the install image (bootcd / regtest, not the live CD) carries it, with the licence and
# ThirdPartyNotices.txt, in the feature manager's payload folder, and syssetup installs it silently during the GUI
# phase (dll/win32/syssetup/addons.c, through "featmgr /enable powershell-7", local-first: the MSI's SHA-256 is checked against the manifest). When staging fails
# (no network, no file) or -DFEATMGR_PS7_PREINSTALL=OFF, the image has no MSI, setup skips the step, and the
# Optional Features entry downloads the MSI at install time, as before. The [powershell-7] section of Catalog\components.ini
# only serves first boot (optfeatures /firstboot): the preinstalled pwsh is detected there and never downloaded. Firefox
# (catalog/firefox.ini + components.ini) is not bundled: it is downloaded from Mozilla at first boot.
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/firefox.ini
            DESTINATION reactos/Featmgr/Catalog FOR all)
if(ARCH STREQUAL "i386")
    add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/x86/powershell-7.ini
                DESTINATION reactos/Featmgr/Catalog NAME_ON_CD powershell-7.ini FOR all)
endif()
if(ARCH STREQUAL "amd64")
    add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/powershell-7.ini
                DESTINATION reactos/Featmgr/Catalog FOR all)

    option(FEATMGR_PS7_PREINSTALL "amd64: bundle the PowerShell 7 MSI in the image and install it during setup (downloaded at configure)" ON)
    set(_ps7_dir ${CMAKE_CURRENT_SOURCE_DIR}/payload/powershell-7)
    set(_ps7_msi ${_ps7_dir}/PowerShell-x64.msi)
    set(_ps7_status "disabled by -DFEATMGR_PS7_PREINSTALL=OFF")
    if(FEATMGR_PS7_PREINSTALL)
        message(STATUS "PowerShell 7: staging the x64 MSI ...")
        execute_process(
            COMMAND bash ${_ps7_dir}/stage-powershell7.sh
            RESULT_VARIABLE _ps7_rc
            OUTPUT_VARIABLE _ps7_out
            ERROR_VARIABLE _ps7_out)
        string(STRIP "${_ps7_out}" _ps7_out)
        if(_ps7_rc EQUAL 0 AND EXISTS ${_ps7_msi})
            message(STATUS "PowerShell 7: ${_ps7_out}")
            set(_ps7_status "MSI bundled, installed during setup")
            # the staged file has one fixed name (cab entries cannot be renamed): syssetup tests for it; the version lives in the catalog entry
            add_cd_file(FILE ${_ps7_msi}
                        DESTINATION reactos/Featmgr/Payload/powershell-7 FOR bootcd regtest)
            add_cd_file(FILE ${_ps7_dir}/LICENSE.txt
                        DESTINATION reactos/Featmgr/Payload/powershell-7 FOR bootcd regtest)
            add_cd_file(FILE ${_ps7_dir}/ThirdPartyNotices.txt
                        DESTINATION reactos/Featmgr/Payload/powershell-7 FOR bootcd regtest)
        else()
            message(WARNING "PowerShell 7: could not stage the x64 MSI (rc=${_ps7_rc}); the image gets no preinstall, "
                            "the Optional Features entry downloads it instead. Output:\n${_ps7_out}")
            set(_ps7_status "not bundled (staging failed)")
        endif()
    endif()
    set_property(GLOBAL APPEND PROPERTY MESA3D_STATUS_LINES "PowerShell 7 amd64: ${_ps7_status}")
endif()

# --- Microsoft .NET Framework 4.8: software-tier entry (i386 and amd64) ---
# The manifest only; its recipe is the [dotnet-framework-4.8] section of Catalog\components.ini (below). The official offline installer
# is downloaded from Microsoft at install time (SHA-256 checked by featmgr) and is never bundled; the application
# compatibility database gives it the Windows 7 SP1 answer.
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/dotnet-framework-4.8.ini
            DESTINATION reactos/Featmgr/Catalog FOR all)

# --- Wine Gecko 2.47.4 (the mshtml engine): software-tier entry, i386 and amd64 ---
# Setup installs the engine from the image (dll/3rdparty/wine-gecko). The manifest only; its recipe is the [wine-gecko] /
# [wine-gecko-x64] sections of Catalog\components.ini, which puts it back after a removal: featmgr downloads the official MSI
# packages (the same sources and SHA-1 pins as the add-on prompt of appwiz.cpl, tools/check-gecko-pins.sh compares them) and
# refuses them unless the SHA-256 matches. Compatibility only (old engine, MPL 2.0).
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/wine-gecko.ini
            DESTINATION reactos/Featmgr/Catalog FOR all)

# --- Microsoft WebView2 Runtime: software-tier entry, i386 and amd64, on demand. The manifest only; its recipe is the
# [webview2-runtime] section of Catalog\components.ini (the Evergreen standalone installer, downloaded from Microsoft at install
# time and signature checked, never bundled).
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/webview2-runtime.ini
            DESTINATION reactos/Featmgr/Catalog FOR all)

# --- OpenSSH Client: software-tier entry, i386 and amd64, on demand. The manifest only; its recipe is the [openssh-client] section of
# Catalog\components.ini (the official Win32-OpenSSH zip, downloaded at install time and SHA-256 checked, never bundled; unpacked by
# "featmgr /zip-install", zipinst.c).
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/openssh-client.ini
            DESTINATION reactos/Featmgr/Catalog FOR all)

# --- WineVDM (16-bit Windows applications): software-tier entry, i386 only, on demand (setup no longer requests it) ---
# The manifest only; its recipe is the [winevdm] section of Catalog\components.ini (official installer, downloaded at install time).
if(ARCH STREQUAL "i386")
    add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/winevdm.ini
                DESTINATION reactos/Featmgr/Catalog FOR all)
endif()

# --- the component list: the one data file for downloaded components (name, URL, SHA-256, size, detect rule, install
# command) and for the first-boot installer's default set ("optfeatures /firstboot", started by the HKLM Run value
# NitroComponents in hivesft.inf).
# (it sits in the Catalog folder: the catalog scan skips an .ini without a [Feature] Id)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/components.ini
            DESTINATION reactos/Featmgr/Catalog FOR all)

# --- Scoop (SCOOP-FEATMGR-01): software-tier entry + its install/uninstall scripts (amd64 only: it needs
# PowerShell 7, which has no x86 build yet; on i386 the feature is not in the catalog and
# "featmgr /import-scoop" refuses). Only the manifest and two small scripts ship; the Scoop installer is
# downloaded at install time (pinned commit + SHA-256 checked in scoop-install.ps1) and never bundled.
if(ARCH STREQUAL "amd64")
    add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/scoop.ini
                DESTINATION reactos/Featmgr/Catalog FOR all)
    add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/scoop-install.ps1
                DESTINATION reactos/Featmgr/Catalog FOR all)
    add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/catalog/scoop-uninstall.ps1
                DESTINATION reactos/Featmgr/Catalog FOR all)
endif()
