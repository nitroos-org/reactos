
add_subdirectory(packages)

# Setup settings file
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/txtsetup.sif DESTINATION reactos NO_CAB FOR bootcd regtest)

# Optional components (read by setup only when the answer file has a [Components] section).
# The installed size of PowerShell 7 (the cabinet holds only the MSI, Setup installs it) is read from the MSI that
# base/applications/featmgr stages (same script, same pin; the script downloads the MSI if it is not there yet, the
# order of the two directories does not matter), so the number cannot go stale when the package changes. Without a
# staged MSI or without 7-Zip the component has no files or no installed size: 0.
set(POWERSHELL7_INSTALLED_BYTES 0)
if(ARCH STREQUAL "amd64")
    option(FEATMGR_PS7_PREINSTALL "amd64: bundle the PowerShell 7 MSI in the image and install it during setup (downloaded at configure)" ON)
    set(_ps7_script ${CMAKE_SOURCE_DIR}/base/applications/featmgr/payload/powershell-7/stage-powershell7.sh)
    if(FEATMGR_PS7_PREINSTALL AND EXISTS ${_ps7_script})
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_ps7_script})
        execute_process(
            COMMAND bash ${_ps7_script} --installed-bytes
            RESULT_VARIABLE _ps7_rc
            OUTPUT_VARIABLE _ps7_out
            ERROR_VARIABLE _ps7_err)
        string(STRIP "${_ps7_out}" _ps7_out)
        string(REGEX MATCH "[0-9]+$" _ps7_bytes "${_ps7_out}")
        if(_ps7_rc EQUAL 0 AND _ps7_bytes)
            set(POWERSHELL7_INSTALLED_BYTES ${_ps7_bytes})
            message(STATUS "PowerShell 7: installed size ${POWERSHELL7_INSTALLED_BYTES} bytes (read from the MSI)")
        else()
            message(STATUS "PowerShell 7: no installed size for the component page (rc=${_ps7_rc}): ${_ps7_err}")
        endif()
    endif()
endif()
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/components.inf ${CMAKE_CURRENT_BINARY_DIR}/components.inf @ONLY)
add_cd_file(FILE ${CMAKE_CURRENT_BINARY_DIR}/components.inf DESTINATION reactos NO_CAB FOR bootcd regtest)

add_custom_target(converted_caroots_inf DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/caroots.inf)
utf16le_convert(${CMAKE_CURRENT_SOURCE_DIR}/caroots.inf ${CMAKE_CURRENT_BINARY_DIR}/caroots.inf)
add_cd_file(TARGET converted_caroots_inf FILE ${CMAKE_CURRENT_BINARY_DIR}/caroots.inf DESTINATION reactos NO_CAB FOR bootcd regtest)

# Code signing roots that caroots.inf (TLS roots) lacks, see sdk/tools/update_codesign_roots.py
add_custom_target(converted_csroots_inf DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/csroots.inf)
utf16le_convert(${CMAKE_CURRENT_SOURCE_DIR}/csroots.inf ${CMAKE_CURRENT_BINARY_DIR}/csroots.inf)
add_cd_file(TARGET converted_csroots_inf FILE ${CMAKE_CURRENT_BINARY_DIR}/csroots.inf DESTINATION reactos NO_CAB FOR bootcd regtest)

# Common hives
add_registry_inf(
    hivecls.inf
    hivedef.inf
    hivesft.inf
    hivesys.inf
    hivebcd.inf)

# The update service: only in an image whose build was given a pinned root (see base/system/nitro-update), and only in the registry of an installed
# system: not in the setup environment's hive and not in the LiveCD hives (the LiveCD has no update to finish, and no engine directory)
if(NITRO_UPDATE_ROOT)
    # hivenitroupd.inf writes the whole BootExecute list (an installation ignores the append flag): the value of hivesys.inf must still be exactly
    # the one it was written for, or the configure stops. The logical line (continuations joined, blanks collapsed) is compared, not counted.
    file(READ ${CMAKE_CURRENT_SOURCE_DIR}/hivesys.inf _nu_hs)
    string(REPLACE "\r" "" _nu_hs "${_nu_hs}")
    string(REGEX REPLACE "[ \t]*\\\\\n[ \t]*" " " _nu_hs "${_nu_hs}")
    string(REGEX MATCHALL "[^\n]*\"BootExecute\"[^\n]*" _nu_be "${_nu_hs}")
    list(LENGTH _nu_be _nu_be_count)
    if(_nu_be_count EQUAL 1)
        string(REGEX REPLACE "[ \t]+" " " _nu_be "${_nu_be}")
        string(STRIP "${_nu_be}" _nu_be)
    endif()
    set(_nu_be_want "HKLM,\"SYSTEM\\CurrentControlSet\\Control\\Session Manager\",\"BootExecute\", 0x00010000, \"autocheck autochk *\"")
    if(NOT _nu_be_count EQUAL 1 OR NOT "${_nu_be}" STREQUAL "${_nu_be_want}")
        message(FATAL_ERROR "The BootExecute value of hivesys.inf is not the one hivenitroupd.inf was written for: update the BootExecute line of hivenitroupd.inf (found '${_nu_be}')")
    endif()
    add_registry_inf_installed(hivenitroupd.inf)
endif()

# Visual C++ runtime keys of the architecture
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/hivevcrt_${ARCH}.inf)
    add_registry_inf(hivevcrt_${ARCH}.inf)
endif()

# Software hive keys of the architecture (amd64: the 32-bit view of system registrations)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/hivesft_${ARCH}.inf)
    add_registry_inf(hivesft_${ARCH}.inf)
endif()

# Regtest
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/bootcdregtest/regtest.cmd DESTINATION reactos/bin FOR all)

# autorun.inf
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/autorun.inf DESTINATION root NO_CAB FOR bootcd)

# icon.ico
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/icon.ico DESTINATION root NO_CAB FOR bootcd)

# readme.txt
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/readme.txt DESTINATION root NO_CAB FOR bootcd)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/readme.txt DESTINATION reactos FOR all)

## NOTE: The root setup.exe file is a renamed welcome.exe for BootCD purposes.
# welcome.exe optional custom configuration (only for LiveImage)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/welcome_config/)
    # Copy the main configuration file
    add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/welcome_config/welcome.ini DESTINATION reactos NO_CAB FOR livecd)

    # Convert the translation files (name format: xx-YY.ini) into UTF-16
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/welcome_config)
    file(GLOB I18N_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/welcome_config/ ${CMAKE_CURRENT_SOURCE_DIR}/welcome_config/*-*.ini)
    foreach(_file ${I18N_FILES})
        set(_converted_file ${CMAKE_CURRENT_BINARY_DIR}/welcome_config/${_file})
        set(_source_file ${CMAKE_CURRENT_SOURCE_DIR}/welcome_config/${_file})
        utf16le_convert(${_source_file} ${_converted_file})
        add_cd_file(TARGET converted_welcome_i18n_files FILE ${_converted_file} DESTINATION reactos/welcome NO_CAB NAME_ON_CD ${_file} FOR livecd)
        list(APPEND _converted_welcome_i18n_files ${_converted_file})
    endforeach(_file)
    add_custom_target(converted_welcome_i18n_files DEPENDS ${_converted_welcome_i18n_files})
endif()

# freeldr.ini
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/bootcd.ini DESTINATION root NO_CAB NAME_ON_CD freeldr.ini FOR bootcd)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/bootcd_regtest.ini DESTINATION root NO_CAB NAME_ON_CD freeldr.ini FOR regtest)

# Unattend
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/bootcd/unattend.inf DESTINATION reactos NO_CAB FOR bootcd)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/bootcdregtest/unattend.inf DESTINATION reactos NO_CAB FOR regtest)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/livecd/unattend.inf DESTINATION reactos NO_CAB FOR livecd)

# LiveImage shortcuts
add_custom_target(livecd_links)
function(add_livecd_shortcut name path)
    # Only handle DESTINATION; transfer all the other parameters verbatim to add_link()
    cmake_parse_arguments(_shortcut "" "" "DESTINATION" ${ARGN})
    if(NOT _shortcut_DESTINATION)
        message(FATAL_ERROR "You must provide at least one destination")
    endif()

    add_link(${name} ${path} ${_shortcut_UNPARSED_ARGUMENTS})
    # Only on CMake 3.20+: target_sources(livecd_links PRIVATE ...)
    set_property(TARGET livecd_links APPEND PROPERTY SOURCES "${CMAKE_CURRENT_BINARY_DIR}/${name}.lnk")

    foreach(dest ${_shortcut_DESTINATION})
        add_cd_file(FILE "${CMAKE_CURRENT_BINARY_DIR}/${name}.lnk"
                    TARGET livecd_links
                    DESTINATION ${dest}
                    FOR livecd)
    endforeach()
endfunction()

# Win32: Use pseudo-escape hacks to work-around variables expansion by CMD.EXE
if(CMAKE_HOST_WIN32)
    macro(cmdenvvar var name used_in_quotes)
        if(${used_in_quotes})
            set(${var} "%^${name}^%") # The name itself is surrounded by '^'
        else()
            set(${var} "^%${name}^%") # The '%' are pseudo-escaped to '^%'
        endif()
    endmacro()
else()
    macro(cmdenvvar var name used_in_quotes)
        set(${var} "%${name}%")
    endmacro()
endif()

cmdenvvar(envvar_systemroot "SystemRoot" FALSE)
cmdenvvar(envvar_homedrive  "HOMEDRIVE"  FALSE)
cmdenvvar(envvar_homepath   "HOMEPATH"   FALSE)

## NOTE: What would be nice is to create this list using /media/inf/shortcuts.inf
## and taking their default english translation!

set(dir_allusers_desktop        "Users/Public/Desktop")
set(dir_startmenu_programs      "ProgramData/Microsoft/Windows/Start Menu/Programs")
set(dir_startmenu_admintools    "${dir_startmenu_programs}/Administrative Tools")
set(dir_startmenu_accessories   "${dir_startmenu_programs}/Accessories")
set(dir_startmenu_games         "${dir_startmenu_programs}/Games")
set(dir_startmenu_accessibility "${dir_startmenu_accessories}/Accessibility")
set(dir_startmenu_comms         "${dir_startmenu_accessories}/Communications")
set(dir_startmenu_entertainment "${dir_startmenu_accessories}/Entertainment")
set(dir_startmenu_systemtools   "${dir_startmenu_accessories}/System Tools")
set(dir_quicklaunch             "Users/Default/AppData/Roaming/Microsoft/Internet Explorer/Quick Launch")

cmdenvvar(envvar_systemdrive "SystemDrive" TRUE)
cmdenvvar(envvar_archdir     "PROCESSOR_ARCHITECTURE:x86=I386" TRUE)
add_livecd_shortcut("Install NitroOS"
    "shell:system\\cmd.exe"
    CMDLINE_ARGS "/D /E:ON /C \"start ${envvar_systemdrive}\\${envvar_archdir}\\reactos.exe\""
    ICON "${envvar_systemroot}\\system32\\msiexec.exe"
    MINIMIZE
    DESTINATION "${dir_allusers_desktop}")

add_livecd_shortcut("Read Me"
    "shell:windows\\readme.txt"
    ICON "${envvar_systemroot}\\system32\\shell32.dll" ICON_INDEX -152
    DESTINATION "${dir_allusers_desktop}")
add_livecd_shortcut("NitroOS Explorer"
    "shell:windows\\explorer.exe" ICON_INDEX 1
    WORKDIR "${envvar_homedrive}${envvar_homepath}"
    DESTINATION "${dir_startmenu_programs}" "${dir_quicklaunch}")
add_livecd_shortcut("Command Prompt"
    "shell:system\\cmd.exe" ICON_INDEX 0
    WORKDIR "${envvar_homedrive}${envvar_homepath}"
    DESTINATION "${dir_allusers_desktop}" "${dir_startmenu_accessories}" "${dir_quicklaunch}")
add_livecd_shortcut("Device Manager"
    "shell:system\\devmgmt.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_admintools}")
add_livecd_shortcut("Disk Management"
    "shell:system\\diskmgmt.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_admintools}")
add_livecd_shortcut("Event Viewer"
    "shell:system\\eventvwr.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_admintools}")
add_livecd_shortcut("Service Manager"
    "shell:system\\servman.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_admintools}")
add_livecd_shortcut("System Configuration"
    "shell:system\\msconfig.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_admintools}")
add_livecd_shortcut("Accessibility Utility Manager"
    "shell:system\\utilman.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_accessibility}")
add_livecd_shortcut("Magnify"
    "shell:system\\magnify.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_accessibility}")
add_livecd_shortcut("On-Screen Keyboard"
    "shell:system\\osk.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_accessibility}")
add_livecd_shortcut("Remote Desktop Connection"
    "shell:system\\mstsc.exe" ICON_INDEX 0
    WORKDIR "${envvar_homedrive}${envvar_homepath}"
    DESTINATION "${dir_startmenu_comms}")
add_livecd_shortcut("Multimedia Player"
    "shell:system\\mplay32.exe" ICON_INDEX 0
    WORKDIR "${envvar_homedrive}${envvar_homepath}"
    DESTINATION "${dir_startmenu_entertainment}")
add_livecd_shortcut("Sound Recorder"
    "shell:system\\sndrec32.exe" ICON_INDEX 0
    WORKDIR "${envvar_homedrive}${envvar_homepath}"
    DESTINATION "${dir_startmenu_entertainment}")
add_livecd_shortcut("Volume Control"
    "shell:system\\sndvol32.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_entertainment}")
add_livecd_shortcut("Character Map"
    "shell:system\\charmap.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_systemtools}")
add_livecd_shortcut("Clipboard Viewer"
    "shell:system\\clipbrd.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_systemtools}")
add_livecd_shortcut("Keyboard Layout Switcher"
    "shell:system\\kbswitch.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_systemtools}")
add_livecd_shortcut("ReactX Diagnostic"
    "shell:system\\dxdiag.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_systemtools}")
add_livecd_shortcut("Registry Editor"
    "shell:windows\\regedit.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_systemtools}")
add_livecd_shortcut("Task Manager"
    "shell:system\\taskmgr.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_systemtools}")
add_livecd_shortcut("Calculator"
    "shell:system\\calc.exe" ICON_INDEX 0
    WORKDIR "${envvar_homedrive}${envvar_homepath}"
    DESTINATION "${dir_startmenu_accessories}")
add_livecd_shortcut("Paint"
    "shell:system\\mspaint.exe" ICON_INDEX 0
    WORKDIR "${envvar_homedrive}${envvar_homepath}"
    DESTINATION "${dir_startmenu_accessories}")
add_livecd_shortcut("Notepad"
    "shell:system\\notepad.exe" ICON_INDEX 0
    WORKDIR "${envvar_homedrive}${envvar_homepath}"
    DESTINATION "${dir_startmenu_accessories}")
add_livecd_shortcut("WordPad"
    "shell:system\\wordpad.exe" ICON_INDEX 0
    WORKDIR "${envvar_homedrive}${envvar_homepath}"
    DESTINATION "${dir_startmenu_accessories}")
add_livecd_shortcut("Solitaire"
    "shell:system\\sol.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_games}")
add_livecd_shortcut("Spider Solitaire"
    "shell:system\\spider.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_games}")
add_livecd_shortcut("WineMine"
    "shell:system\\winmine.exe" ICON_INDEX 0
    DESTINATION "${dir_startmenu_games}")
