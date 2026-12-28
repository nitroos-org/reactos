# Wine Gecko, the HTML engine behind mshtml. Setup installs it from reactos.cab into the place where the WineHQ MSI
# puts it (featmgr entry wine-gecko) and where mshtml looks without a registry value: on amd64 the 64-bit engine in System32 and the 32-bit one in
# SysWOW64, on i386 the 32-bit one in System32. It is in the cabinet only: the LiveCD does not carry it.
#
# The WineHQ packages are NOT in git. They are downloaded from the pinned release URL at configure time and verified
# against the pinned SHA-256; their content is that of the MSIs pinned in base/applications/featmgr/catalog/wine-gecko.ini.
# WINE_GECKO_DIR=<directory> in the environment gives local copies (verified against the same pins). A configure that
# cannot get a verified package fails. The package is hashed on every configure, the unpacked tree in the build
# directory is not: a release build starts from an empty build directory.

if(SYSWOW64_GUEST OR NOT (ARCH STREQUAL "amd64" OR ARCH STREQUAL "i386"))
    return()
endif()

set(GECKO_VERSION 2.47.4)
set(GECKO_URL https://dl.winehq.org/wine/wine-gecko/${GECKO_VERSION})
set(GECKO_SHA256_x86 2cfc8d5c948602e21eff8a78613e1826f2d033df9672cace87fed56e8310afb6)
set(GECKO_SHA256_x86_64 fd88fc7e537d058d7a8abf0c1ebc90c574892a466de86706a26d254710a82814)
set(GECKO_DOWNLOAD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/download)

# The package of one architecture, verified and unpacked; OUT_DIR gets the directory that holds the engine's files
function(gecko_unpack ARCHNAME OUT_DIR)
    set(_name wine-gecko-${GECKO_VERSION}-${ARCHNAME})
    set(_sha ${GECKO_SHA256_${ARCHNAME}})
    set(_pkg ${GECKO_DOWNLOAD_DIR}/${_name}.tar.xz)

    # concurrent configures share the source tree
    file(MAKE_DIRECTORY ${GECKO_DOWNLOAD_DIR})
    file(LOCK ${GECKO_DOWNLOAD_DIR} DIRECTORY GUARD FUNCTION TIMEOUT 1800)

    set(_have "")
    if(EXISTS ${_pkg})
        file(SHA256 ${_pkg} _have)
    endif()
    if(NOT _have STREQUAL _sha)
        file(REMOVE ${_pkg} ${_pkg}.part)
        set(_status "")
        if(DEFINED ENV{WINE_GECKO_DIR})
            configure_file($ENV{WINE_GECKO_DIR}/${_name}.tar.xz ${_pkg}.part COPYONLY)
        else()
            # not file(DOWNLOAD): the CMake of RosBE has no TLS
            message(STATUS "Downloading ${_name}.tar.xz")
            find_program(GECKO_CURL curl)
            find_program(GECKO_WGET wget)
            set(_status "(neither curl nor wget found)")
            if(GECKO_CURL)
                execute_process(COMMAND ${GECKO_CURL} -fsSL --connect-timeout 15 --max-time 1800 --retry 2
                                        -o ${_pkg}.part ${GECKO_URL}/${_name}.tar.xz RESULT_VARIABLE _status)
            elseif(GECKO_WGET)
                execute_process(COMMAND ${GECKO_WGET} -q --timeout=60 --tries=3
                                        -O ${_pkg}.part ${GECKO_URL}/${_name}.tar.xz RESULT_VARIABLE _status)
            endif()
        endif()
        set(_have "")
        if(EXISTS ${_pkg}.part)
            file(SHA256 ${_pkg}.part _have)
        endif()
        if(NOT _have STREQUAL _sha)
            file(REMOVE ${_pkg}.part)
            message(FATAL_ERROR "Wine Gecko: no ${_name}.tar.xz with SHA-256 ${_sha} (download: ${_status}). "
                                "Put a copy in a directory and set WINE_GECKO_DIR to it.")
        endif()
        file(RENAME ${_pkg}.part ${_pkg})
    endif()

    set(_root ${CMAKE_CURRENT_BINARY_DIR}/${ARCHNAME})
    set(_stamp ${_root}/${_sha}.stamp)
    if(NOT EXISTS ${_stamp})
        file(REMOVE_RECURSE ${_root})
        file(MAKE_DIRECTORY ${_root})
        execute_process(COMMAND ${CMAKE_COMMAND} -E tar xf ${_pkg}
                        WORKING_DIRECTORY ${_root} RESULT_VARIABLE _result)
        if(NOT _result EQUAL 0 OR NOT EXISTS ${_root}/${_name}/xul.dll)
            message(FATAL_ERROR "Wine Gecko: cannot unpack ${_pkg}")
        endif()
        file(WRITE ${_stamp} "")
    endif()
    set(${OUT_DIR} ${_root}/${_name} PARENT_SCOPE)
endfunction()

# The cabinet stores files by name and both engines have the same names: each file is staged under a name of its own,
# and the directive renames it back (as sdk/cmake/syswow64_stage.cmake does for the 32-bit system files).
set(GECKO_FIRST_DIR_ID 500)
set(_dirs_section "")
set(_files_section "")
set(_dir_count 0)
set(_file_count 0)
set(_staged "")

# TARGET_DIR with forward slashes (a macro argument is read as CMake code again)
macro(gecko_cab_file SOURCE TARGET_DIR)
    get_filename_component(_name "${SOURCE}" NAME)
    string(MAKE_C_IDENTIFIER "${TARGET_DIR}" _dirkey)
    if(NOT DEFINED _id_${_dirkey})
        math(EXPR _id_${_dirkey} "${GECKO_FIRST_DIR_ID} + ${_dir_count}")
        math(EXPR _dir_count "${_dir_count} + 1")
        string(REPLACE "/" "\\" _windir "${TARGET_DIR}")
        string(APPEND _dirs_section "${_id_${_dirkey}} = ${_windir}\n")
    endif()
    set(_cabname ${CMAKE_CURRENT_BINARY_DIR}/cab/gecko-${_file_count})
    math(EXPR _file_count "${_file_count} + 1")
    configure_file("${SOURCE}" "${_cabname}" COPYONLY)
    string(APPEND _files_section "\"${_cabname}\" ${_id_${_dirkey}},${_name}\n")
    list(APPEND _staged "${_cabname}")
endmacro()

# One engine into <system directory>\gecko\<version>\wine_gecko
macro(gecko_engine ARCHNAME SYSDIR)
    gecko_unpack(${ARCHNAME} _engine)
    file(GLOB_RECURSE _list RELATIVE ${_engine} ${_engine}/*)
    list(SORT _list)
    # not the files of the browser application (its chrome, add-ons, blocklist) and of the clearkey media plugin:
    # mshtml hands the engine only its own directory and uses neither
    list(FILTER _list EXCLUDE REGEX "^(browser|gmp-clearkey)/")
    foreach(_rel IN LISTS _list)
        get_filename_component(_reldir "${_rel}" DIRECTORY)
        set(_target "${SYSDIR}/gecko/${GECKO_VERSION}/wine_gecko")
        if(_reldir)
            string(APPEND _target "/${_reldir}")
        endif()
        gecko_cab_file("${_engine}/${_rel}" "${_target}")
    endforeach()
endmacro()

if(ARCH STREQUAL "amd64")
    gecko_engine(x86_64 system32)
    if(BUILD_WOW64_ENABLED)
        gecko_engine(x86 SysWOW64)
    endif()
else()
    gecko_engine(x86 system32)
endif()

# The licence page of this version and where its source is
gecko_cab_file("${CMAKE_CURRENT_SOURCE_DIR}/LICENSE.html" "system32/gecko/${GECKO_VERSION}")
gecko_cab_file("${CMAKE_CURRENT_SOURCE_DIR}/SOURCE.txt" "system32/gecko/${GECKO_VERSION}")

file(APPEND ${REACTOS_BINARY_DIR}/boot/bootdata/packages/reactos.dff.cmake
     ".InfBegin\n[Directories]\n${_dirs_section}\n[SourceFiles]\n.InfEnd\n${_files_section}")
set_property(GLOBAL APPEND PROPERTY REACTOS_CAB_DEPENDS ${_staged})
