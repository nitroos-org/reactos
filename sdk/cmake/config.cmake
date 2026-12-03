
if(ARCH STREQUAL "i386")
    set(SARCH "pc" CACHE STRING
    "Sub-architecture to build for. Specify one of:
     pc pc98 xbox")
elseif(ARCH STREQUAL "amd64")
    set(SARCH "" CACHE STRING
    "Sub-architecture to build for.")
elseif(ARCH STREQUAL "arm")
    set(SARCH "omap3-zoom2" CACHE STRING
    "Sub-architecture (board) to build for. Specify one of:
     kurobox versatile omap3-zoom2 omap3-beagle")
elseif(ARCH STREQUAL "arm64")
    # By design, arm64 kernels and OSes should be intercompatible, but
    # due to SoC vendors seemingly not being able to follow ARM design guidelines
    # properly, there might be a need for board-specific builds later on...
    set(SARCH "" CACHE STRING
    "Sub-architecture (board) to build for.")
endif()

if(ARCH STREQUAL "i386")
    set(OARCH "pentium" CACHE STRING
    "Generate instructions for this CPU type. Specify one of:
     pentium, pentiumpro")
elseif(ARCH STREQUAL "amd64")
    set(OARCH "athlon64" CACHE STRING
    "Generate instructions for this CPU type. Specify one of:
     k8 opteron athlon64 athlon-fx")
elseif(ARCH STREQUAL "arm")
    set(OARCH "armv7-a" CACHE STRING
    "Generate instructions for this CPU type. Specify one of:
     armv5te armv7-a")
elseif(ARCH STREQUAL "arm64")
    # This should not be bumped unless REALLY needed, because (as of 2021)
    # there are still new designs using the original A53 cores w/ armv8.0.
    set(OARCH "armv8-a" CACHE STRING
    "Generate instructions for this CPU type. Specify one of:
     armv8-a armv8.1-a armv8.2-a armv8.3-a armv8.4-a armv8.5-a armv8.6-a")
endif()

if(ARCH STREQUAL "i386" OR ARCH STREQUAL "amd64")
    set(TUNE "generic" CACHE STRING
    "Which CPU ReactOS should be optimized for.")
elseif(ARCH STREQUAL "arm")
    set(TUNE "generic-armv7-a" CACHE STRING
    "Which CPU ReactOS should be optimized for.")
elseif(ARCH STREQUAL "arm64")
    set(TUNE "generic" CACHE STRING
    "Which CPU ReactOS should be optimized for.")
endif()

set(OPTIMIZE "4" CACHE STRING
"What level of optimization to use.
 0 = Off
 1 = Optimize for size (-Os) with some additional options
 2 = Optimize for size (-Os)
 3 = Optimize debugging experience (-Og)
 4 = Optimize (-O1)
 5 = Optimize even more (-O2)
 6 = Optimize yet more (-O3)
 7 = Disregard strict standards compliance (-Ofast)")

set(LTCG FALSE CACHE BOOL
"Whether to build with link-time code generation")

set(GDB FALSE CACHE BOOL
"Whether to use by default KDGDB.DLL instead of KDCOM.DLL for debugging with GDB.
Mainly used for cloud-based ReactOS development using Gitpod and Docker.
If you don't use GDB, don't enable this.")

if(CMAKE_BUILD_TYPE STREQUAL "Release")
    set(DBG FALSE CACHE BOOL
"Whether to compile for debugging.")
else()
    set(DBG TRUE CACHE BOOL
"Whether to compile for debugging.")
endif()

if(MSVC)
    set(KDBG FALSE CACHE BOOL
"Whether to compile in the integrated kernel debugger.")
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
        set(_WINKD_ FALSE CACHE BOOL "Whether to compile with the KD protocol.")
    else()
        set(_WINKD_ TRUE CACHE BOOL "Whether to compile with the KD protocol.")
    endif()
else()
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
        set(KDBG FALSE CACHE BOOL "Whether to compile in the integrated kernel debugger.")
    else()
        set(KDBG TRUE CACHE BOOL "Whether to compile in the integrated kernel debugger.")
    endif()
    set(_WINKD_ FALSE CACHE BOOL "Whether to compile with the KD protocol.")
endif()

# The kernel debugging kit: a second kernel (ntkrnlkd.exe) with the Windows KD protocol, the matching kdcom.dll
# and a boot entry that uses them, next to the default kernel, which is not changed. The kit kernel has no KDBG, and
# drivers built with KDBG extensions need one that has: no kit in those builds.
cmake_dependent_option(KDKIT "Whether to build the kernel debugging kit (a kernel with the Windows KD protocol, for WinDbg, shipped next to the default kernel)." ON
                       "NOT KDBG;NOT _WINKD_;NOT GDB;NOT MSVC;ARCH STREQUAL i386 OR ARCH STREQUAL amd64" OFF)

cmake_dependent_option(ISAPNP_ENABLE "Whether to enable the ISA PnP support." ON
                       "ARCH STREQUAL i386 AND NOT SARCH STREQUAL xbox" OFF)

cmake_dependent_option(BUILD_WOW64_ENABLED
    "Build the experimental amd64 WoW64 runtime."
    OFF "ARCH STREQUAL amd64" OFF)

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    option(NITRO_PDB_PUBLICS "Write a PDB with the public symbols and a CodeView (RSDS) record for every kernel-mode image (kernel, HALs, kdcom, drivers), into <build>/pdb with a MANIFEST.txt. Needs GNU ld 2.40 or later." OFF)
else()
    set(NITRO_PDB_PUBLICS OFF)
endif()

set(GENERATE_DEPENDENCY_GRAPH FALSE CACHE BOOL
"Whether to create a GraphML dependency graph of DLLs.")

if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
    option(_PREFAST_ "Whether to enable PREFAST while compiling." OFF)
    option(_VS_ANALYZE_ "Whether to enable static analysis while compiling." OFF)
    # RTC are incompatible with compiler optimizations.
    cmake_dependent_option(RUNTIME_CHECKS "Whether to enable runtime checks on MSVC" ON
                           "CMAKE_BUILD_TYPE STREQUAL Debug" OFF)
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    option(STACK_PROTECTOR "Whether to enable the GCC stack checker while compiling" OFF)
endif()

set(USE_DUMMY_PSEH FALSE CACHE BOOL
"Whether to disable PSEH support.")

set(DLL_EXPORT_VERSION "0x601" CACHE STRING
"The NT version the user mode DLLs target (default 0x601, the version the product ships; lower values are not supported).")

if(DLL_EXPORT_VERSION LESS 0x601)
    message(WARNING "DLL_EXPORT_VERSION ${DLL_EXPORT_VERSION} is below 0x601: this version is not supported and the tree is not expected to build there (the default is 0x601, the version the product ships).")
endif()

if(BUILD_WOW64_ENABLED AND NOT MSVC)
    set(_syswow64_default ON)
else()
    set(_syswow64_default OFF)
endif()
cmake_dependent_option(SYSWOW64 "Whether to build the i386 user-mode files into SysWOW64 (nested i386 build)." ${_syswow64_default}
                       "ARCH STREQUAL amd64" OFF)
unset(_syswow64_default)
cmake_dependent_option(SYSWOW64_BOOTCD_LOOSE "Also put the SysWOW64 files, loose, on the BootCD (they are in its cab anyway): about 180 MB more, only needed to run 32-bit programs in the BootCD's live environment." OFF
                       "SYSWOW64" OFF)
