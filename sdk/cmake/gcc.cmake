
# Show a note about ccache build
if(ENABLE_CCACHE)
    message("-- Enabling ccache build - done")
    set(CMAKE_C_USE_RESPONSE_FILE_FOR_INCLUDES OFF)
    set(CMAKE_CXX_USE_RESPONSE_FILE_FOR_INCLUDES OFF)
endif()

# PDB style debug info
if(NOT DEFINED SEPARATE_DBG)
    set(SEPARATE_DBG FALSE)
endif()

# Dwarf based builds (no rsym)
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    set(NO_ROSSYM TRUE)
elseif(NOT ARCH STREQUAL "i386")
    set(NO_ROSSYM TRUE)
elseif(NOT DEFINED NO_ROSSYM)
    set(NO_ROSSYM FALSE)
endif()

if(NOT DEFINED USE_PSEH3)
    set(USE_PSEH3 1)
endif()

if(USE_PSEH3)
    add_definitions(-D_USE_PSEH3=1)
endif()

if(NOT DEFINED USE_DUMMY_PSEH)
    set(USE_DUMMY_PSEH 0)
endif()

if(USE_DUMMY_PSEH)
    add_definitions(-D_USE_DUMMY_PSEH=1)
endif()

if(STACK_PROTECTOR)
    add_compile_options(-fstack-protector-strong)
endif()

# Compiler Core
# note: -fno-common is default since GCC 10
add_compile_options(-pipe -fms-extensions -fno-strict-aliasing -fno-common)

# A long double is 64 bits
add_compile_options(-mlong-double-64)

# Prevent GCC from searching any of the default directories.
# The case for C++ is handled through the reactos_c++ INTERFACE library
add_compile_options("$<$<NOT:$<COMPILE_LANGUAGE:CXX>>:-nostdinc>")

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    add_compile_options(-fno-aggressive-loop-optimizations)
    if (DBG)
        add_compile_options("$<$<COMPILE_LANGUAGE:C>:-Wold-style-declaration>")
    endif()

    # Disable all math intrinsics. The reason is that these are implicitly declared
    # extern by GCC, which causes inline functions to generate global symbols.
    # And since GCC is retarded, these symbols are not marked as weak, so they
    # conflict with each other in multiple compilation units.
    add_compile_options(-fno-builtin-acosf)
    add_compile_options(-fno-builtin-acosl)
    add_compile_options(-fno-builtin-asinf)
    add_compile_options(-fno-builtin-asinl)
    add_compile_options(-fno-builtin-atan2f)
    add_compile_options(-fno-builtin-atan2l)
    add_compile_options(-fno-builtin-atanf)
    add_compile_options(-fno-builtin-atanl)
    add_compile_options(-fno-builtin-ceilf)
    add_compile_options(-fno-builtin-ceill)
    add_compile_options(-fno-builtin-coshf)
    add_compile_options(-fno-builtin-coshl)
    add_compile_options(-fno-builtin-cosf)
    add_compile_options(-fno-builtin-cosl)
    add_compile_options(-fno-builtin-expf)
    add_compile_options(-fno-builtin-expl)
    add_compile_options(-fno-builtin-fabsf)
    add_compile_options(-fno-builtin-fabsl)
    add_compile_options(-fno-builtin-floorf)
    add_compile_options(-fno-builtin-floorl)
    add_compile_options(-fno-builtin-fmodf)
    add_compile_options(-fno-builtin-fmodl)
    add_compile_options(-fno-builtin-frexpf)
    add_compile_options(-fno-builtin-frexpl)
    add_compile_options(-fno-builtin-hypotf)
    add_compile_options(-fno-builtin-hypotl)
    add_compile_options(-fno-builtin-ldexpf)
    add_compile_options(-fno-builtin-ldexpl)
    add_compile_options(-fno-builtin-logf)
    add_compile_options(-fno-builtin-logl)
    add_compile_options(-fno-builtin-log10f)
    add_compile_options(-fno-builtin-log10l)
    add_compile_options(-fno-builtin-modff)
    add_compile_options(-fno-builtin-modfl)
    add_compile_options(-fno-builtin-powf)
    add_compile_options(-fno-builtin-powl)
    add_compile_options(-fno-builtin-sinhf)
    add_compile_options(-fno-builtin-sinhl)
    add_compile_options(-fno-builtin-sinf)
    add_compile_options(-fno-builtin-sinl)
    add_compile_options(-fno-builtin-sqrtf)
    add_compile_options(-fno-builtin-sqrtl)
    add_compile_options(-fno-builtin-tanhf)
    add_compile_options(-fno-builtin-tanhl)
    add_compile_options(-fno-builtin-tanf)
    add_compile_options(-fno-builtin-tanl)
    add_compile_options(-fno-builtin-feraiseexcept)
    add_compile_options(-fno-builtin-feupdateenv)

    if(CMAKE_C_COMPILER_VERSION VERSION_GREATER_EQUAL 11)
        add_compile_options(-fno-builtin-ceil)
        add_compile_options(-fno-builtin-ceilf)
        add_compile_options(-fno-builtin-cos)
        add_compile_options(-fno-builtin-floor)
        add_compile_options(-fno-builtin-floorf)
        add_compile_options(-fno-builtin-pow)
        add_compile_options(-fno-builtin-sin)
        add_compile_options(-fno-builtin-sincos)
        add_compile_options(-fno-builtin-sqrt)
        add_compile_options(-fno-builtin-sqrtf)
    endif()
    if(CMAKE_C_COMPILER_VERSION VERSION_GREATER_EQUAL 13)
        add_compile_options(-fno-builtin-erf)
        add_compile_options(-fno-builtin-erff)
        add_compile_options(-fno-builtin-execv)
        add_compile_options(-fno-builtin-execve)
        add_compile_options(-fno-builtin-execvp)
    endif()

elseif(CMAKE_C_COMPILER_ID STREQUAL "Clang")
    add_compile_options(-fno-associative-math)

    if(CMAKE_C_COMPILER_VERSION VERSION_GREATER_EQUAL 12.0)
        # disable "libcall optimization"
        # see https://mudongliang.github.io/2020/12/02/undefined-reference-to-stpcpy.html
        add_compile_options(-fno-builtin-stpcpy)
    endif()

    set(CMAKE_LINK_DEF_FILE_FLAG "")
    set(CMAKE_STATIC_LIBRARY_SUFFIX ".a")
    set(CMAKE_LINK_LIBRARY_SUFFIX "")
    set(CMAKE_CREATE_WIN32_EXE "")
    set(CMAKE_C_COMPILE_OPTIONS_PIC "")
    set(CMAKE_CXX_COMPILE_OPTIONS_PIC "")
    set(CMAKE_C_COMPILE_OPTIONS_PIE "")
    set(CMAKE_CXX_COMPILE_OPTIONS_PIE "")
    set(CMAKE_ASM_FLAGS_DEBUG "")
    set(CMAKE_C_FLAGS_DEBUG "")
    set(CMAKE_CXX_FLAGS_DEBUG "")
endif()

# Debugging
if(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    if(SEPARATE_DBG)
        add_compile_options(-gdwarf-2 -ggdb)
    else()
        add_compile_options(-gdwarf-2 -gstrict-dwarf)
        if(NOT CMAKE_C_COMPILER_ID STREQUAL Clang)
            add_compile_options(-femit-struct-debug-detailed=none -feliminate-unused-debug-symbols)
        endif()
    endif()
endif()

# Tuning
add_compile_options(-march=${OARCH} -mtune=${TUNE})

# Warnings, errors
if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang" AND
   NOT ARCH STREQUAL "amd64" AND
   NOT CMAKE_BUILD_TYPE STREQUAL "Release" AND
   NOT CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo" AND
   NOT CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
    add_compile_options(-Werror)
endif()

add_compile_options(-Wall -Wpointer-arith)

# Disable some overzealous warnings
add_compile_options(
    -Wno-char-subscripts
    -Wno-multichar
    -Wno-unused-value
    -Wno-unused-const-variable
    -Wno-unused-local-typedefs
    -Wno-deprecated
    -Wno-unused-result # FIXME To be removed when CORE-17637 is resolved
    -Wno-format
    -Wno-maybe-uninitialized
    -Wno-nonnull-compare
)

if(ARCH STREQUAL "arm")
    add_compile_options(-Wno-attributes)
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    add_compile_options(
        -Wno-unknown-pragmas
    )
elseif(CMAKE_C_COMPILER_ID STREQUAL "Clang")
    add_compile_options("$<$<COMPILE_LANGUAGE:C>:-Wno-microsoft>")
    add_compile_options(
        -Wno-pragma-pack
        -Wno-unknown-warning-option
    )
endif()

# Optimizations
# FIXME: Revisit this to see if we even need these levels
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    add_compile_options(-O2 -DNDEBUG=)
    add_compile_options(-Wno-unused-variable)
    add_compile_options(-Wno-unused-but-set-variable)
else()
    if(OPTIMIZE STREQUAL "1")
        add_compile_options(-Os)
        if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
            add_compile_options(-ftracer)
        endif()
    elseif(OPTIMIZE STREQUAL "2")
        add_compile_options(-Os)
    elseif(OPTIMIZE STREQUAL "3")
        add_compile_options(-Og)
    elseif(OPTIMIZE STREQUAL "4")
        add_compile_options(-O1)
    elseif(OPTIMIZE STREQUAL "5")
        add_compile_options(-O2)
    elseif(OPTIMIZE STREQUAL "6")
        add_compile_options(-O3)
    elseif(OPTIMIZE STREQUAL "7")
        add_compile_options(-Ofast)
    endif()
endif()

# Link-time code generation
if(LTCG)
    add_compile_options(-flto -fno-fat-lto-objects)
endif()

if(ARCH STREQUAL "i386")
    add_compile_options(-fno-optimize-sibling-calls -fno-omit-frame-pointer -mstackrealign)
    if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
        add_compile_options(-mpreferred-stack-boundary=3 -fno-set-stack-executable)
    endif()
    # FIXME: this doesn't work. CMAKE_BUILD_TYPE is always "Debug"
    if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
        add_compile_options(-momit-leaf-frame-pointer)
    endif()
    # PSEH3 marks _SEH3$_PreventInlining as returns_twice. With that attribute in a function, the control dependence
    # DCE of GCC 8 (-O2, -Os) removes tests of call results that follow the _SEH2_TRY (a live branch and the cleanup
    # behind it). Leave dead code elimination of that kind off for GCC on i386; amd64 uses native SEH.
    # Not in Debug: it is built at -O1, which keeps those tests, and without the dead code gone GCC reports false
    # "used uninitialized" errors there (-Werror).
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU" AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
        add_compile_options(-fno-tree-dce)
    endif()
elseif(ARCH STREQUAL "amd64")
    if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
        add_compile_options(-mpreferred-stack-boundary=4)
    endif()
endif()

# Other
if(ARCH STREQUAL "amd64")
    add_compile_options(-mcx16) # Generate CMPXCHG16
    add_definitions(-U_X86_ -UWIN32)
elseif(ARCH STREQUAL "arm")
    add_definitions(-U_UNICODE -UUNICODE)
    add_definitions(-D__MSVCRT__) # DUBIOUS
endif()

# Fix build with GLIBCXX + our c++ headers
add_definitions(-D_GLIBCXX_HAVE_BROKEN_VSWPRINTF)

# Fix build with UCRT headers
add_definitions(-D_CRT_SUPPRESS_RESTRICT)

# Alternative arch name
if(ARCH STREQUAL "amd64")
    set(ARCH2 x86_64)
else()
    set(ARCH2 ${ARCH})
endif()

if(SEPARATE_DBG)
    # PDB style debug puts all dwarf debug info in a separate dbg file
    message(STATUS "Building separate debug symbols")
    file(MAKE_DIRECTORY ${REACTOS_BINARY_DIR}/symbols)
    if(CMAKE_GENERATOR STREQUAL "Ninja")
        # Those variables seems to be set but empty in newer CMake versions
        # and Ninja generator relies on them to generate PDB name, so unset them.
        unset(MSVC_C_ARCHITECTURE_ID)
        unset(MSVC_CXX_ARCHITECTURE_ID)
        set(CMAKE_DEBUG_SYMBOL_SUFFIX "")
        set(SYMBOL_FILE <TARGET_PDB>)
    else()
        set(SYMBOL_FILE <TARGET>)
    endif()

    if (NOT NO_ROSSYM)
        get_target_property(RSYM native-rsym IMPORTED_LOCATION)
        set(strip_debug "${RSYM} -s ${REACTOS_SOURCE_DIR} <TARGET> <TARGET>")
    else()
        set(strip_debug "${CMAKE_STRIP} --strip-debug <TARGET>")
    endif()

    set(CMAKE_C_LINK_EXECUTABLE
        "<CMAKE_C_COMPILER> -Wl,--start-group <CMAKE_C_LINK_FLAGS> <LINK_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group"
        "${CMAKE_STRIP} --only-keep-debug <TARGET> -o ${REACTOS_BINARY_DIR}/symbols/${SYMBOL_FILE}"
        ${strip_debug})
    set(CMAKE_CXX_LINK_EXECUTABLE
        "<CMAKE_CXX_COMPILER> -Wl,--start-group <CMAKE_CXX_LINK_FLAGS> <LINK_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group"
        "${CMAKE_STRIP} --only-keep-debug <TARGET> -o ${REACTOS_BINARY_DIR}/symbols/${SYMBOL_FILE}"
        ${strip_debug})
    set(CMAKE_C_CREATE_SHARED_LIBRARY
        "<CMAKE_C_COMPILER> -Wl,--start-group <CMAKE_SHARED_LIBRARY_C_FLAGS> <LINK_FLAGS> <CMAKE_SHARED_LIBRARY_CREATE_C_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group"
        "${CMAKE_STRIP} --only-keep-debug <TARGET> -o ${REACTOS_BINARY_DIR}/symbols/${SYMBOL_FILE}"
        ${strip_debug})
    set(CMAKE_CXX_CREATE_SHARED_LIBRARY
        "<CMAKE_CXX_COMPILER> -Wl,--start-group <CMAKE_SHARED_LIBRARY_CXX_FLAGS> <LINK_FLAGS> <CMAKE_SHARED_LIBRARY_CREATE_CXX_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group"
        "${CMAKE_STRIP} --only-keep-debug <TARGET> -o ${REACTOS_BINARY_DIR}/symbols/${SYMBOL_FILE}"
        ${strip_debug})
    set(CMAKE_RC_CREATE_SHARED_LIBRARY
        "<CMAKE_C_COMPILER> -Wl,--start-group <CMAKE_SHARED_LIBRARY_C_FLAGS> <LINK_FLAGS> <CMAKE_SHARED_LIBRARY_CREATE_C_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group"
        "${CMAKE_STRIP} --only-keep-debug <TARGET> -o ${REACTOS_BINARY_DIR}/symbols/${SYMBOL_FILE}"
        ${strip_debug})
elseif(NO_ROSSYM)
    # Dwarf-based build
    message(STATUS "Generating a dwarf-based build (no rsym)")
    set(CMAKE_C_LINK_EXECUTABLE "<CMAKE_C_COMPILER> -Wl,--start-group ${CMAKE_C_FLAGS} <CMAKE_C_LINK_FLAGS> <LINK_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group")
    set(CMAKE_CXX_LINK_EXECUTABLE "<CMAKE_CXX_COMPILER> -Wl,--start-group ${CMAKE_CXX_FLAGS} <CMAKE_CXX_LINK_FLAGS> <LINK_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group")
    set(CMAKE_C_CREATE_SHARED_LIBRARY "<CMAKE_C_COMPILER> -Wl,--start-group ${CMAKE_C_FLAGS} <CMAKE_SHARED_LIBRARY_C_FLAGS> <LINK_FLAGS> <CMAKE_SHARED_LIBRARY_CREATE_C_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group")
    set(CMAKE_CXX_CREATE_SHARED_LIBRARY "<CMAKE_CXX_COMPILER> -Wl,--start-group ${CMAKE_CXX_FLAGS} <CMAKE_SHARED_LIBRARY_CXX_FLAGS> <LINK_FLAGS> <CMAKE_SHARED_LIBRARY_CREATE_CXX_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group")
    set(CMAKE_RC_CREATE_SHARED_LIBRARY "<CMAKE_C_COMPILER> -Wl,--start-group ${CMAKE_C_FLAGS} <CMAKE_SHARED_LIBRARY_C_FLAGS> <LINK_FLAGS> <CMAKE_SHARED_LIBRARY_CREATE_C_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group")
else()
    # Normal rsym build
    get_target_property(RSYM native-rsym IMPORTED_LOCATION)

    set(CMAKE_C_LINK_EXECUTABLE
        "<CMAKE_C_COMPILER> -Wl,--start-group ${CMAKE_C_FLAGS} <CMAKE_C_LINK_FLAGS> <LINK_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group"
        "${RSYM} -s ${REACTOS_SOURCE_DIR} <TARGET> <TARGET>")
    set(CMAKE_CXX_LINK_EXECUTABLE
        "<CMAKE_CXX_COMPILER> -Wl,--start-group ${CMAKE_CXX_FLAGS} <CMAKE_CXX_LINK_FLAGS> <LINK_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group"
        "${RSYM} -s ${REACTOS_SOURCE_DIR} <TARGET> <TARGET>")
    set(CMAKE_C_CREATE_SHARED_LIBRARY
        "<CMAKE_C_COMPILER> -Wl,--start-group ${CMAKE_C_FLAGS} <CMAKE_SHARED_LIBRARY_C_FLAGS> <LINK_FLAGS> <CMAKE_SHARED_LIBRARY_CREATE_C_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group"
        "${RSYM} -s ${REACTOS_SOURCE_DIR} <TARGET> <TARGET>")
    set(CMAKE_CXX_CREATE_SHARED_LIBRARY
        "<CMAKE_CXX_COMPILER> -Wl,--start-group ${CMAKE_CXX_FLAGS} <CMAKE_SHARED_LIBRARY_CXX_FLAGS> <LINK_FLAGS> <CMAKE_SHARED_LIBRARY_CREATE_CXX_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group"
        "${RSYM} -s ${REACTOS_SOURCE_DIR} <TARGET> <TARGET>")
    set(CMAKE_RC_CREATE_SHARED_LIBRARY
        "<CMAKE_C_COMPILER> -Wl,--start-group ${CMAKE_C_FLAGS} <CMAKE_SHARED_LIBRARY_C_FLAGS> <LINK_FLAGS> <CMAKE_SHARED_LIBRARY_CREATE_C_FLAGS> -o <TARGET> <OBJECTS> <LINK_LIBRARIES> -Wl,--end-group")
endif()

set(CMAKE_C_CREATE_SHARED_MODULE ${CMAKE_C_CREATE_SHARED_LIBRARY})
set(CMAKE_CXX_CREATE_SHARED_MODULE ${CMAKE_CXX_CREATE_SHARED_LIBRARY})
set(CMAKE_RC_CREATE_SHARED_MODULE ${CMAKE_RC_CREATE_SHARED_LIBRARY})

set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS_INIT} -Wl,--disable-stdcall-fixup,--gc-sections")
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS_INIT} -Wl,--disable-stdcall-fixup")
set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS_INIT} -Wl,--disable-stdcall-fixup")
# __DATE__ / __TIME__ (ntoskrnl xipdisp.c, ext2fs, ACPICA ...) become the build time given by SOURCE_DATE_EPOCH
string(TIMESTAMP _nitro_date "%b %d %Y" UTC)
string(TIMESTAMP _nitro_time "%H:%M:%S" UTC)
string(REGEX REPLACE " 0([0-9]) " "  \\1 " _nitro_date "${_nitro_date}")
add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX,ASM>:-Wno-builtin-macro-redefined>"
                    "$<$<COMPILE_LANGUAGE:C,CXX,ASM>:-D__DATE__=\"${_nitro_date}\">"
                    "$<$<COMPILE_LANGUAGE:C,CXX,ASM>:-D__TIME__=\"${_nitro_time}\">")
# the source and build directories are not part of the output (generated parsers carry their #line path, assertions their __FILE__);
# the build directory comes second because it lies inside the source tree in the usual layout
add_compile_options("-ffile-prefix-map=${REACTOS_SOURCE_DIR}=/ros-src" "-ffile-prefix-map=${REACTOS_BINARY_DIR}=/ros-bin")
# a directory reached through a symlink: the compiler records its working directory (DW_AT_comp_dir) resolved when a build tool
# starts it without a shell "cd" (ninja changes directory itself and leaves a stale $PWD), so the resolved paths are mapped too
get_filename_component(_nitro_real_src "${REACTOS_SOURCE_DIR}" REALPATH)
get_filename_component(_nitro_real_bin "${REACTOS_BINARY_DIR}" REALPATH)
if(NOT _nitro_real_src STREQUAL REACTOS_SOURCE_DIR)
    add_compile_options("-ffile-prefix-map=${_nitro_real_src}=/ros-src")
endif()
if(NOT _nitro_real_bin STREQUAL REACTOS_BINARY_DIR)
    add_compile_options("-ffile-prefix-map=${_nitro_real_bin}=/ros-bin")
endif()
# the GCC 8 driver does not hand -ffile-prefix-map to the assembler: the debug information of assembly files needs its own option
set(_nitro_asm_maps "-Wa,--debug-prefix-map,${REACTOS_SOURCE_DIR}=/ros-src" "-Wa,--debug-prefix-map,${REACTOS_BINARY_DIR}=/ros-bin")
if(NOT _nitro_real_src STREQUAL REACTOS_SOURCE_DIR)
    list(APPEND _nitro_asm_maps "-Wa,--debug-prefix-map,${_nitro_real_src}=/ros-src")
endif()
if(NOT _nitro_real_bin STREQUAL REACTOS_BINARY_DIR)
    list(APPEND _nitro_asm_maps "-Wa,--debug-prefix-map,${_nitro_real_bin}=/ros-bin")
endif()
foreach(_nitro_asm_map ${_nitro_asm_maps})
    add_compile_options("$<$<COMPILE_LANGUAGE:ASM>:${_nitro_asm_map}>")
endforeach()
# ld would write the link time into every PE header (and its debug directory): 0 instead
foreach(_nitro_lf CMAKE_EXE_LINKER_FLAGS CMAKE_SHARED_LINKER_FLAGS CMAKE_MODULE_LINKER_FLAGS)
    set(${_nitro_lf} "${${_nitro_lf}} -Wl,--no-insert-timestamp")
endforeach()
if(NITRO_PDB_PUBLICS)
    # ld --pdb exists since binutils 2.40: refuse to configure with a linker that would silently ignore or reject it
    execute_process(COMMAND ${CMAKE_C_COMPILER} -print-prog-name=ld
                    OUTPUT_VARIABLE _nitro_ld OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _nitro_ld_rc)
    set(_nitro_ld_help "")
    if(_nitro_ld_rc EQUAL 0 AND _nitro_ld)
        execute_process(COMMAND ${_nitro_ld} --help OUTPUT_VARIABLE _nitro_ld_help ERROR_QUIET)
        execute_process(COMMAND ${_nitro_ld} --version OUTPUT_VARIABLE _nitro_ld_version ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
        string(REGEX REPLACE "\n.*" "" _nitro_ld_version "${_nitro_ld_version}")
    endif()
    if(NOT _nitro_ld_help MATCHES "--pdb=")
        message(FATAL_ERROR "NITRO_PDB_PUBLICS=ON needs GNU ld 2.40 or later (option --pdb); the linker of this toolchain is '${_nitro_ld}' (${_nitro_ld_version}) and does not have it. Use a toolchain with binutils 2.40 or later or configure with -DNITRO_PDB_PUBLICS=OFF.")
    endif()
    # TimeDateStamp of the images that get a PDB. The linker would write the link time (the images of two builds of one commit
    # differ, and so do their debugger keys: <TimeDateStamp><SizeOfImage>) or, with --no-insert-timestamp, 0 (every version of an
    # image has the same key). The commit date (or SOURCE_DATE_EPOCH) is a stamp that is the same for every build of one source
    # state and differs between versions: the stamp is set after the link by pefixup.
    set(NITRO_PDB_TIMESTAMP "" CACHE STRING "TimeDateStamp (seconds since the epoch) of the images that get a PDB with NITRO_PDB_PUBLICS (default: SOURCE_DATE_EPOCH, else the commit date of HEAD)")
    set(_nitro_pdb_stamp "${NITRO_PDB_TIMESTAMP}")
    if(_nitro_pdb_stamp STREQUAL "")
        set(_nitro_pdb_stamp "${SOURCE_DATE_EPOCH}")
    endif()
    if(_nitro_pdb_stamp STREQUAL "")
        set(_nitro_pdb_stamp "$ENV{SOURCE_DATE_EPOCH}")
    endif()
    if(_nitro_pdb_stamp STREQUAL "")
        find_package(Git)
        if(GIT_FOUND AND EXISTS "${REACTOS_SOURCE_DIR}/.git")
            execute_process(COMMAND "${GIT_EXECUTABLE}" log -1 --format=%ct HEAD
                WORKING_DIRECTORY ${REACTOS_SOURCE_DIR} OUTPUT_VARIABLE _nitro_pdb_stamp RESULT_VARIABLE _nitro_pdb_stamp_rc
                OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
            if(NOT _nitro_pdb_stamp_rc EQUAL 0)
                set(_nitro_pdb_stamp "")
            endif()
        endif()
    endif()
    if(NOT _nitro_pdb_stamp MATCHES "^[0-9]+$")
        message(FATAL_ERROR "NITRO_PDB_PUBLICS=ON needs a time stamp for the images: set -DNITRO_PDB_TIMESTAMP=<seconds since the epoch> or SOURCE_DATE_EPOCH, or build from a git checkout")
    endif()
    set(NITRO_PDB_TIMESTAMP_VALUE "${_nitro_pdb_stamp}")
    # Paths of the build host in the PDB files: the build and source directories become fixed prefixes, other absolute paths
    # (the linker) lose their directory (pdbfix). The toolchain directory must not remain anywhere.
    get_filename_component(_nitro_cc_dir "${CMAKE_C_COMPILER}" DIRECTORY)
    get_filename_component(_nitro_cc_root "${_nitro_cc_dir}/.." REALPATH)
    set(NITRO_PDBFIX_ARGS --map "${REACTOS_BINARY_DIR}=C:\\nitroos\\build" --map "${REACTOS_SOURCE_DIR}=C:\\nitroos\\src"
                          --forbid "${_nitro_cc_root}"
                          --signature "${NITRO_PDB_TIMESTAMP_VALUE}")
    # User-mode images that get a PDB as well (the kernel-mode images always do): "core" = the system libraries and servers that show
    # in the stacks of a driver developer, "all" = every user-mode module outside the tests, "none" or empty = none, or a list of
    # module names. The default is every user-mode image of the installation medium: the 64-bit ones, the keyboard layouts and,
    # with SYSWOW64, the 32-bit files of SysWOW64 (the nested 32-bit build gets the same settings; its PDB files lie below
    # pdb/syswow64 and the manifest lists them next to the others).
    set(NITRO_PDB_USER_MODULES "all" CACHE STRING "user-mode modules that get a PDB with NITRO_PDB_PUBLICS: all, core (the system libraries and servers), none or a list of module names")
    # Where the PDB files are written (the nested 32-bit build of SYSWOW64 writes into the pdb directory of the 64-bit build)
    set(NITRO_PDB_DIR "${REACTOS_BINARY_DIR}/pdb" CACHE PATH "directory of the PDB files written with NITRO_PDB_PUBLICS")
    # The PDB records its own path. The nested build writes into the pdb directory of the 64-bit build, which lies outside
    # its own build directory, so that path needs a prefix of its own or the name of the build directory ends up in the file.
    if(SYSWOW64_GUEST)
        list(APPEND NITRO_PDBFIX_ARGS --map "${NITRO_PDB_DIR}=C:\\nitroos\\build\\pdb\\syswow64")
    endif()
    set(NITRO_PDB_USER_ALL FALSE)
    if(NITRO_PDB_USER_MODULES STREQUAL "core")
        set(NITRO_PDB_USER_LIST ntdll kernel32 kernelbase advapi32 user32 gdi32 win32u msvcrt rpcrt4 ws2_32 conhost
                                csrss csrsrv basesrv winsrv smss services lsass winlogon wow64 wow64cpu wow64win)
    elseif(NITRO_PDB_USER_MODULES STREQUAL "all")
        set(NITRO_PDB_USER_ALL TRUE)
        set(NITRO_PDB_USER_LIST "")
    elseif(NITRO_PDB_USER_MODULES STREQUAL "none")
        set(NITRO_PDB_USER_LIST "")
    else()
        string(REPLACE "," ";" NITRO_PDB_USER_LIST "${NITRO_PDB_USER_MODULES}")
    endif()
    message(STATUS "NITRO_PDB_PUBLICS: PDB publics for kernel-mode images, linker ${_nitro_ld_version}, image time stamp ${NITRO_PDB_TIMESTAMP_VALUE}, user-mode: ${NITRO_PDB_USER_MODULES}")
    # the type information of the symbols package (nitro_pdb_types) is written by a Python 3 tool; the build itself does not need Python
    find_program(NITRO_PYTHON NAMES python3 python)
    if(NOT NITRO_PYTHON)
        message(WARNING "NITRO_PDB_PUBLICS: no Python 3 found: ninja nitro_symbols will fail at the type information step (sdk/tools/pdbtypes)")
        set(NITRO_PYTHON ${CMAKE_COMMAND} -E false)
    endif()
    file(MAKE_DIRECTORY ${NITRO_PDB_DIR})
endif()

# A PDB with the public symbols for a user-mode image of the selected set (NITRO_PDB_USER_MODULES): the linker writes it,
# pefixup sets the image time stamp, pdbfix repairs the PDB. Called for the modules that set_module_type handles and by the
# modules that are linked by hand (the keyboard layouts).
function(nitro_user_pdb_publics MODULE)
    if(NOT NITRO_PDB_PUBLICS)
        return()
    endif()
    if(NOT (NITRO_PDB_USER_ALL OR MODULE IN_LIST NITRO_PDB_USER_LIST))
        return()
    endif()
    if(CMAKE_CURRENT_SOURCE_DIR MATCHES "/modules/rostests(/|$)")
        return()
    endif()
    file(RELATIVE_PATH _nitro_pdb_rel "${REACTOS_BINARY_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
    file(MAKE_DIRECTORY "${NITRO_PDB_DIR}/${_nitro_pdb_rel}")
    target_link_options(${MODULE} PRIVATE "-Wl,--pdb=${NITRO_PDB_DIR}/${_nitro_pdb_rel}/$<TARGET_FILE_BASE_NAME:${MODULE}>.pdb")
    set_property(GLOBAL APPEND PROPERTY NITRO_PDB_MODULE_LIST "${MODULE}|${_nitro_pdb_rel}")
    add_custom_command(TARGET ${MODULE} POST_BUILD
        COMMAND native-pefixup --timestamp=${NITRO_PDB_TIMESTAMP_VALUE} $<TARGET_FILE:${MODULE}>
        COMMAND native-pdbfix ${NITRO_PDBFIX_ARGS} "${NITRO_PDB_DIR}/${_nitro_pdb_rel}/$<TARGET_FILE_BASE_NAME:${MODULE}>.pdb"
        VERBATIM)
    set_property(TARGET ${MODULE} APPEND PROPERTY LINK_DEPENDS
        $<TARGET_PROPERTY:native-pefixup,IMPORTED_LOCATION> $<TARGET_PROPERTY:native-pdbfix,IMPORTED_LOCATION>)
endfunction()

# Type information for the PDB of MODULE (symbols package only: ninja nitro_symbols). SOURCE is a file that includes the
# headers of the module; it is compiled with the definitions, include directories and options of MODULE plus DWARF, and
# sdk/tools/pdbtypes turns that DWARF into the type records and the global variable symbols of a copy of the module's PDB
# (pdb-types/<directory of the module>/<module>.pdb), which the package takes in place of the PDB of the link. Nothing of
# this is part of "all": the images and the PDBs of the link do not change.
# nitro_pdb_types(MODULE SOURCE [LAYOUT_OF NAME=SOURCE_STRUCTURE...]): LAYOUT_OF gives the structure NAME the members
# and size of another structure of SOURCE in the PDB (pdbtypes --layout-of)
function(nitro_pdb_types MODULE SOURCE)
    if(NOT NITRO_PDB_PUBLICS)
        return()
    endif()
    cmake_parse_arguments(_pdbt "" "" "LAYOUT_OF" ${ARGN})
    set(_layout)
    foreach(_l ${_pdbt_LAYOUT_OF})
        list(APPEND _layout --layout-of ${_l})
    endforeach()
    set(_lib ${MODULE}_pdbtypes)
    add_library(${_lib} OBJECT EXCLUDE_FROM_ALL ${SOURCE})
    target_compile_definitions(${_lib} PRIVATE $<TARGET_PROPERTY:${MODULE},COMPILE_DEFINITIONS>)
    target_include_directories(${_lib} PRIVATE $<TARGET_PROPERTY:${MODULE},INCLUDE_DIRECTORIES>)
    target_compile_options(${_lib} PRIVATE $<TARGET_PROPERTY:${MODULE},COMPILE_OPTIONS>
        -g -gdwarf-4 -fno-eliminate-unused-debug-types -fno-eliminate-unused-debug-symbols -Wno-unused-function)
    # the generated headers of the module exist once the module is built
    add_dependencies(${_lib} ${MODULE})
    file(RELATIVE_PATH _rel "${REACTOS_BINARY_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
    set(_out "${REACTOS_BINARY_DIR}/pdb-types/${_rel}/$<TARGET_FILE_BASE_NAME:${MODULE}>.pdb")
    set(_stamp "${CMAKE_CURRENT_BINARY_DIR}/${MODULE}_pdbtypes.stamp")
    add_custom_command(OUTPUT ${_stamp}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${REACTOS_BINARY_DIR}/pdb-types/${_rel}"
        COMMAND ${NITRO_PYTHON} ${REACTOS_SOURCE_DIR}/sdk/tools/pdbtypes/pdbtypes.py --stats ${_out}.txt ${_layout}
                $<TARGET_OBJECTS:${_lib}> "${NITRO_PDB_DIR}/${_rel}/$<TARGET_FILE_BASE_NAME:${MODULE}>.pdb" ${_out}
        COMMAND ${CMAKE_COMMAND} -E touch ${_stamp}
        DEPENDS ${_lib} ${MODULE} $<TARGET_OBJECTS:${_lib}> ${REACTOS_SOURCE_DIR}/sdk/tools/pdbtypes/pdbtypes.py
        VERBATIM)
    add_custom_target(${MODULE}_pdbtypes_pdb DEPENDS ${_stamp})
    set_property(GLOBAL APPEND PROPERTY NITRO_PDB_TYPES_TARGETS ${MODULE}_pdbtypes_pdb)
endfunction()

set(CMAKE_C_COMPILE_OBJECT "<CMAKE_C_COMPILER> <DEFINES> ${_compress_debug_sections_flag} <INCLUDES> <FLAGS> -o <OBJECT> -c <SOURCE>")
# FIXME: Once the GCC toolchain bugs are fixed, add _compress_debug_sections_flag to CXX too
set(CMAKE_CXX_COMPILE_OBJECT "<CMAKE_CXX_COMPILER> <DEFINES> <INCLUDES> <FLAGS> -o <OBJECT> -c <SOURCE>")
set(CMAKE_ASM_COMPILE_OBJECT "<CMAKE_ASM_COMPILER> ${_compress_debug_sections_flag} -x assembler-with-cpp -o <OBJECT> -I${REACTOS_SOURCE_DIR}/sdk/include/asm -I${REACTOS_BINARY_DIR}/sdk/include/asm <INCLUDES> <FLAGS> <DEFINES> -D__ASM__ -c <SOURCE>")

set(CMAKE_RC_COMPILE_OBJECT "<CMAKE_RC_COMPILER> -O coff <INCLUDES> <FLAGS> -DRC_INVOKED -D__WIN32__=1 -D__FLAT__=1 ${I18N_DEFS} <DEFINES> <SOURCE> <OBJECT>")

if (CMAKE_C_COMPILER_ID STREQUAL "Clang")
    set(RC_PREPROCESSOR_TARGET "--preprocessor-arg=--target=${CMAKE_C_COMPILER_TARGET}")
else()
    set(RC_PREPROCESSOR_TARGET "")
endif()

# We have to pass args to windres. one... by... one...
set(CMAKE_DEPFILE_FLAGS_RC "--preprocessor=\"${CMAKE_C_COMPILER}\" ${RC_PREPROCESSOR_TARGET} --preprocessor-arg=-E --preprocessor-arg=-nostdinc --preprocessor-arg=-xc-header --preprocessor-arg=-MMD --preprocessor-arg=-MF --preprocessor-arg=<DEPFILE> --preprocessor-arg=-MT --preprocessor-arg=<OBJECT>")

# Optional 3rd parameter: stdcall stack bytes
function(set_entrypoint MODULE ENTRYPOINT)
    if(${ENTRYPOINT} STREQUAL "0")
        target_link_options(${MODULE} PRIVATE "-Wl,-entry,0")
    elseif(ARCH STREQUAL "i386")
        set(_entrysymbol _${ENTRYPOINT})
        if(${ARGC} GREATER 2)
            set(_entrysymbol ${_entrysymbol}@${ARGV2})
        endif()
        target_link_options(${MODULE} PRIVATE "-Wl,-entry,${_entrysymbol}")
    else()
        target_link_options(${MODULE} PRIVATE "-Wl,-entry,${ENTRYPOINT}")
    endif()
endfunction()

function(set_subsystem MODULE SUBSYSTEM)
    target_link_options(${MODULE} PRIVATE "-Wl,--subsystem,${SUBSYSTEM}:5.01")
endfunction()

function(set_image_base MODULE IMAGE_BASE)
    target_link_options(${MODULE} PRIVATE "-Wl,--image-base,${IMAGE_BASE}")
endfunction()

function(set_module_type_toolchain MODULE TYPE)
    # Set the PE image version numbers from the NT OS version ReactOS is based on
    target_link_options(${MODULE} PRIVATE
        -Wl,--major-image-version,5 -Wl,--minor-image-version,01 -Wl,--major-os-version,5 -Wl,--minor-os-version,01)

    if(TYPE IN_LIST KERNEL_MODULE_TYPES)
        # "kmdfdriver" is treated the same way as "wdmdriver" in toolchain-specific set_module_type
        if(${TYPE} STREQUAL "kmdfdriver")
            set(TYPE "wdmdriver")
        endif()

        target_link_options(${MODULE} PRIVATE -Wl,--exclude-all-symbols,-file-alignment=0x1000,-section-alignment=0x1000)

        if(NITRO_PDB_PUBLICS)
            # A PDB with the public symbols. The CodeView record in the image carries the bare file name (GUID and age match the PDB);
            # the file itself lies in the directory of the module below pdb/, because two modules can share a file name
            # (win32ss/drivers/miniport/vbe and pc98vid both build vgapnp.sys).
            file(RELATIVE_PATH _nitro_pdb_rel "${REACTOS_BINARY_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
            file(MAKE_DIRECTORY "${NITRO_PDB_DIR}/${_nitro_pdb_rel}")
            target_link_options(${MODULE} PRIVATE "-Wl,--pdb=${NITRO_PDB_DIR}/${_nitro_pdb_rel}/$<TARGET_FILE_BASE_NAME:${MODULE}>.pdb")
            set_property(GLOBAL APPEND PROPERTY NITRO_PDB_MODULE_LIST "${MODULE}|${_nitro_pdb_rel}")
        endif()

        if(${TYPE} STREQUAL "wdmdriver")
            target_link_options(${MODULE} PRIVATE "-Wl,--wdmdriver")
        endif()

        # Place INIT &.rsrc section at the tail of the module, before .reloc
        add_linker_script(${MODULE} ${REACTOS_SOURCE_DIR}/sdk/cmake/init-section.lds)

        # Fixup section characteristics
        #  - Remove flags that LD overzealously puts (alignment flag, Initialized flags for code sections)
        #  - INIT section is made discardable
        #  - .rsrc is made read-only and discardable
        #  - PAGE & .edata sections are made pageable.
        if(NITRO_PDB_PUBLICS)
            # the same command sets the time stamp of the header and of the debug directory, then the checksum is computed
            add_custom_command(TARGET ${MODULE} POST_BUILD
                COMMAND native-pefixup --${TYPE} --timestamp=${NITRO_PDB_TIMESTAMP_VALUE} $<TARGET_FILE:${MODULE}>)
        else()
            add_custom_command(TARGET ${MODULE} POST_BUILD
                COMMAND native-pefixup --${TYPE} $<TARGET_FILE:${MODULE}>)
        endif()

        # Believe it or not, cmake doesn't do that
        set_property(TARGET ${MODULE} APPEND PROPERTY LINK_DEPENDS $<TARGET_PROPERTY:native-pefixup,IMPORTED_LOCATION>)

        if(NITRO_PDB_PUBLICS)
            # The PDB as the linker wrote it is not accepted by Microsoft's debugger libraries (stream 0 has content) and names the
            # directories of the build host: pdbfix repairs the first and replaces the second (see sdk/tools/pdbfix/pdbfix.c)
            add_custom_command(TARGET ${MODULE} POST_BUILD
                COMMAND native-pdbfix ${NITRO_PDBFIX_ARGS} "${NITRO_PDB_DIR}/${_nitro_pdb_rel}/$<TARGET_FILE_BASE_NAME:${MODULE}>.pdb"
                VERBATIM)
            set_property(TARGET ${MODULE} APPEND PROPERTY LINK_DEPENDS $<TARGET_PROPERTY:native-pdbfix,IMPORTED_LOCATION>)
        endif()
    elseif(TYPE STREQUAL win32dll OR TYPE STREQUAL win32ocx OR TYPE STREQUAL cpl OR TYPE STREQUAL win32cui
           OR TYPE STREQUAL win32gui OR TYPE STREQUAL nativecui OR TYPE STREQUAL nativedll)
        # a user-mode image of the selected set
        nitro_user_pdb_publics(${MODULE})
    endif()
endfunction()

function(add_delay_importlibs _module)
    get_target_property(_module_type ${_module} TYPE)
    if(_module_type STREQUAL "STATIC_LIBRARY")
        message(FATAL_ERROR "Cannot add delay imports to a static library")
    endif()
    foreach(_lib ${ARGN})
        get_filename_component(_basename "${_lib}" NAME_WE)
        target_link_libraries(${_module} lib${_basename}_delayed)
    endforeach()
    target_link_libraries(${_module} delayimp)
endfunction()

if(NOT ARCH STREQUAL "i386")
    set(DECO_OPTION "-@")
endif()

function(fixup_load_config _target)
    add_custom_command(TARGET ${_target} POST_BUILD
        COMMAND native-pefixup --loadconfig "$<TARGET_FILE:${_target}>"
        COMMENT "Patching in LOAD_CONFIG"
        DEPENDS native-pefixup)
endfunction()

function(generate_import_lib _libname _dllname _spec_file __version_arg __dbg_arg)
    # Generate the def for the import lib
    add_custom_command(
        OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${_libname}_implib.def
        COMMAND native-spec2def ${__version_arg} ${__dbg_arg} -n=${_dllname} -a=${ARCH2} ${ARGN} --implib -d=${CMAKE_CURRENT_BINARY_DIR}/${_libname}_implib.def ${CMAKE_CURRENT_SOURCE_DIR}/${_spec_file}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${_spec_file} native-spec2def)

    # With this, we let DLLTOOL create an import library
    # Note: previously we re-archived the import library created by dlltool into
    # a thin archive ('ar crT'). This is broken with binutils 2.40+ (bug #31614)
    # and leads to a linker crash. The new method of using an IMPORTED library
    # avoids this. It does no longer allow to embed new object files into the
    # import libraries, but this is replaced by linking the additinal libraries
    # to the import library.
    set(LIBRARY_PRIVATE_DIR ${CMAKE_CURRENT_BINARY_DIR}${CMAKE_FILES_DIRECTORY}/${_libname}.dir)
    add_custom_command(
        OUTPUT ${LIBRARY_PRIVATE_DIR}/${_libname}.a
        # ar just puts stuff into the archive, without looking twice. Just delete the lib, we're going to rebuild it anyway
        COMMAND ${CMAKE_COMMAND} -E rm -f ${LIBRARY_PRIVATE_DIR}/${_libname}.a
        COMMAND ${CMAKE_DLLTOOL} --def ${CMAKE_CURRENT_BINARY_DIR}/${_libname}_implib.def --kill-at --output-lib=${_libname}.a -t ${_libname}
        DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/${_libname}_implib.def
        WORKING_DIRECTORY ${LIBRARY_PRIVATE_DIR})

    # Create a custom target for the import library generation
    add_custom_target(${_libname}_implib_target DEPENDS ${LIBRARY_PRIVATE_DIR}/${_libname}.a)

    # Create an IMPORTED library that references the dlltool output
    _add_library(${_libname} STATIC IMPORTED GLOBAL)
    set_target_properties(${_libname} PROPERTIES IMPORTED_LOCATION ${LIBRARY_PRIVATE_DIR}/${_libname}.a)
    add_dependencies(${_libname} ${_libname}_implib_target)

    # Do the same with delay-import libs
    set(LIBRARY_PRIVATE_DIR ${CMAKE_CURRENT_BINARY_DIR}${CMAKE_FILES_DIRECTORY}/${_libname}_delayed.dir)
    add_custom_command(
        OUTPUT ${LIBRARY_PRIVATE_DIR}/${_libname}_delayed.a
        # ar just puts stuff into the archive, without looking twice. Just delete the lib, we're going to rebuild it anyway
        COMMAND ${CMAKE_COMMAND} -E rm -f ${LIBRARY_PRIVATE_DIR}/${_libname}_delayed.a
        COMMAND ${CMAKE_DLLTOOL} --def ${CMAKE_CURRENT_BINARY_DIR}/${_libname}_implib.def --kill-at --output-delaylib=${_libname}_delayed.a -t ${_libname}_delayed
        DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/${_libname}_implib.def
        WORKING_DIRECTORY ${LIBRARY_PRIVATE_DIR})

    # Create a custom target for the delay-import library generation
    add_custom_target(${_libname}_delayed_implib_target DEPENDS ${LIBRARY_PRIVATE_DIR}/${_libname}_delayed.a)

    # Create an IMPORTED library for delay-import
    _add_library(${_libname}_delayed STATIC IMPORTED GLOBAL)
    set_target_properties(${_libname}_delayed PROPERTIES IMPORTED_LOCATION ${LIBRARY_PRIVATE_DIR}/${_libname}_delayed.a)
    add_dependencies(${_libname}_delayed ${_libname}_delayed_implib_target)
endfunction()

function(spec2def _dllname _spec_file)

    cmake_parse_arguments(__spec2def "ADD_IMPORTLIB;NO_PRIVATE_WARNINGS;WITH_RELAY;WITH_DBG;NO_DBG" "VERSION" "" ${ARGN})

    # Get library basename
    get_filename_component(_file ${_dllname} NAME_WLE)

    # Error out on anything else than spec
    if(NOT ${_spec_file} MATCHES ".*\\.spec")
        message(FATAL_ERROR "spec2def only takes spec files as input.")
    endif()

    if(__spec2def_WITH_RELAY)
        set(__with_relay_arg "--with-tracing")
    endif()

    if(__spec2def_VERSION)
        set(__version_arg "--version=0x${__spec2def_VERSION}")
    else()
        set(__version_arg "--version=${DLL_EXPORT_VERSION}")
    endif()

    if(__spec2def_WITH_DBG OR (DBG AND NOT __spec2def_NO_DBG))
        set(__dbg_arg "--dbg")
    endif()

    # Generate exports def and C stubs file for the DLL
    add_custom_command(
        OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${_file}.def ${CMAKE_CURRENT_BINARY_DIR}/${_file}_stubs.c
        COMMAND native-spec2def -n=${_dllname} -a=${ARCH2} -d=${CMAKE_CURRENT_BINARY_DIR}/${_file}.def -s=${CMAKE_CURRENT_BINARY_DIR}/${_file}_stubs.c ${__with_relay_arg} ${__version_arg} ${__dbg_arg} ${CMAKE_CURRENT_SOURCE_DIR}/${_spec_file}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${_spec_file} native-spec2def)

    # Do not use precompiled headers for the stub file
    set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/${_file}_stubs.c PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

    if(__spec2def_ADD_IMPORTLIB)
        set(_extraflags)
        if(__spec2def_NO_PRIVATE_WARNINGS)
            set(_extraflags --no-private-warnings)
        endif()

        generate_import_lib(lib${_file} ${_dllname} ${_spec_file} ${_extraflags} "${__version_arg}" "${__dbg_arg}")
        target_include_directories(lib${_file} INTERFACE $<TARGET_PROPERTY:${_file},INTERFACE_INCLUDE_DIRECTORIES>)
        target_include_directories(lib${_file}_delayed INTERFACE $<TARGET_PROPERTY:${_file},INTERFACE_INCLUDE_DIRECTORIES>)
    endif()
endfunction()

macro(macro_mc FLAG FILE)
    set(COMMAND_MC ${CMAKE_MC_COMPILER} -u ${FLAG} -b -h ${CMAKE_CURRENT_BINARY_DIR}/ -r ${CMAKE_CURRENT_BINARY_DIR}/ ${FILE})
endmacro()

# PSEH lib, needed with mingw
set(PSEH_LIB "pseh")

function(CreateBootSectorTarget _target_name _asm_file _binary_file _base_address)
    set(_object_file ${_binary_file}.o)

    get_defines(_defines)
    get_includes(_includes)

    add_custom_command(
        OUTPUT ${_object_file}
        COMMAND ${CMAKE_ASM_COMPILER} -x assembler-with-cpp -o ${_object_file} -I${REACTOS_SOURCE_DIR}/sdk/include/asm -I${REACTOS_BINARY_DIR}/sdk/include/asm ${_includes} ${_defines} -D__ASM__ -c ${_asm_file}
        DEPENDS ${_asm_file})

    add_custom_command(
        OUTPUT ${_binary_file}
        COMMAND native-obj2bin ${_object_file} ${_binary_file} ${_base_address}
        # COMMAND objcopy --output-target binary --image-base 0x${_base_address} ${_object_file} ${_binary_file}
        DEPENDS ${_object_file} native-obj2bin)

    set_source_files_properties(${_object_file} ${_binary_file} PROPERTIES GENERATED TRUE)

    add_custom_target(${_target_name} ALL DEPENDS ${_binary_file})
endfunction()

function(allow_warnings __module)
    # We don't allow warnings in trunk, this needs to be reworked. See CORE-6959.
    #target_compile_options(${__module} PRIVATE "-Wno-error")
endfunction()

function(convert_asm_file _source_file _target_file)
    get_filename_component(_source_file_base_name ${_source_file} NAME_WE)
    get_filename_component(_source_file_full_path ${_source_file} ABSOLUTE)
    set(_preprocessed_asm_file ${CMAKE_CURRENT_BINARY_DIR}/${_target_file})
    add_custom_command(
        OUTPUT ${_preprocessed_asm_file}
        COMMAND native-asmpp ${_source_file_full_path} > ${_preprocessed_asm_file}
        DEPENDS native-asmpp ${_source_file_full_path})

endfunction()

function(convert_asm_files)
    foreach(_source_file ${ARGN})
        convert_asm_file(${_source_file} ${_source_file}.s)
    endforeach()
endfunction()

macro(add_asm_files _target)
    foreach(_source_file ${ARGN})
        get_filename_component(_extension ${_source_file} EXT)
        get_filename_component(_source_file_base_name ${_source_file} NAME_WE)
        if (${_extension} STREQUAL ".asm")
            convert_asm_file(${_source_file} ${_source_file}.s)
            list(APPEND ${_target} ${CMAKE_CURRENT_BINARY_DIR}/${_source_file}.s)
        elseif (${_extension} STREQUAL ".inc")
            convert_asm_file(${_source_file} ${_source_file}.h)
            list(APPEND ${_target} ${CMAKE_CURRENT_BINARY_DIR}/${_source_file}.h)
        else()
            list(APPEND ${_target} ${_source_file})
        endif()
    endforeach()
endmacro()

function(add_linker_script _target _linker_script_file)
    get_filename_component(_file_full_path ${_linker_script_file} ABSOLUTE)
    target_link_options(${_target} PRIVATE "-Wl,-T,${_file_full_path}")
    set_property(TARGET ${_target} APPEND PROPERTY LINK_DEPENDS ${_file_full_path})
endfunction()

# Manage our C++ options
# we disable standard includes if we don't use the STL
add_compile_options("$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<NOT:$<IN_LIST:cppstl,$<TARGET_PROPERTY:LINK_LIBRARIES>>>>:-nostdinc>")
# we disable RTTI, unless said so
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:$<IF:$<BOOL:$<TARGET_PROPERTY:WITH_CXX_RTTI>>,-frtti,-fno-rtti>>")
# We disable exceptions, unless said so
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:$<IF:$<BOOL:$<TARGET_PROPERTY:WITH_CXX_EXCEPTIONS>>,-fexceptions,-fno-exceptions>>")

# G++ shipped with ROSBE uses sjlj exceptions on i386. Tell Clang it is so
if(CMAKE_C_COMPILER_ID STREQUAL "Clang" AND ARCH STREQUAL "i386")
    add_compile_options("$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<BOOL:$<TARGET_PROPERTY:WITH_CXX_EXCEPTIONS>>>:-fsjlj-exceptions>")
endif()

# Find default G++ libraries
if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
    set(GXX_EXECUTABLE ${CMAKE_CXX_COMPILER_TARGET}-g++)
else()
    set(GXX_EXECUTABLE ${CMAKE_CXX_COMPILER})
endif()

execute_process(COMMAND ${GXX_EXECUTABLE} -print-file-name=libwinpthread.a OUTPUT_VARIABLE LIBWINPTHREAD_LOCATION)
if(LIBWINPTHREAD_LOCATION MATCHES "mingw32")
    add_library(libwinpthread STATIC IMPORTED)
    string(STRIP ${LIBWINPTHREAD_LOCATION} LIBWINPTHREAD_LOCATION)
    message(STATUS "Using libwinpthread from ${LIBWINPTHREAD_LOCATION}")
    set_target_properties(libwinpthread PROPERTIES IMPORTED_LOCATION ${LIBWINPTHREAD_LOCATION})
    # libwinpthread needs kernel32 imports, a CRT and msvcrtex
    target_link_libraries(libwinpthread INTERFACE libkernel32 libmsvcrt msvcrtex)
else()
    add_library(libwinpthread INTERFACE)
endif()

add_library(libgcc STATIC IMPORTED)
execute_process(COMMAND ${GXX_EXECUTABLE} -print-file-name=libgcc.a OUTPUT_VARIABLE LIBGCC_LOCATION)
string(STRIP ${LIBGCC_LOCATION} LIBGCC_LOCATION)
set_target_properties(libgcc PROPERTIES IMPORTED_LOCATION ${LIBGCC_LOCATION})
# libgcc needs kernel32 and winpthread (an appropriate CRT must be linked manually)
target_link_libraries(libgcc INTERFACE libwinpthread libkernel32)

add_library(libgcc_eh INTERFACE)
target_link_libraries(libgcc_eh INTERFACE libgcc)
# only add libgcc_eh.a if it exists (SEH toolchains have it, SJLJ/DWARF do not)
execute_process(COMMAND ${GXX_EXECUTABLE} -print-file-name=libgcc_eh.a OUTPUT_VARIABLE _LIBGCC_EH_PATH OUTPUT_STRIP_TRAILING_WHITESPACE)
if(EXISTS "${_LIBGCC_EH_PATH}")
    target_link_libraries(libgcc_eh INTERFACE "${_LIBGCC_EH_PATH}")
endif()

add_library(libsupc++ STATIC IMPORTED GLOBAL)
execute_process(COMMAND ${GXX_EXECUTABLE} -print-file-name=libsupc++.a OUTPUT_VARIABLE LIBSUPCXX_LOCATION)
string(STRIP ${LIBSUPCXX_LOCATION} LIBSUPCXX_LOCATION)
set_target_properties(libsupc++ PROPERTIES IMPORTED_LOCATION ${LIBSUPCXX_LOCATION})
target_link_libraries(libsupc++ INTERFACE libgcc_eh libgcc stdc++compat)

add_library(libmingwex STATIC IMPORTED)
execute_process(COMMAND ${GXX_EXECUTABLE} -print-file-name=libmingwex.a OUTPUT_VARIABLE LIBMINGWEX_LOCATION)
string(STRIP ${LIBMINGWEX_LOCATION} LIBMINGWEX_LOCATION)
set_target_properties(libmingwex PROPERTIES IMPORTED_LOCATION ${LIBMINGWEX_LOCATION})
# libmingwex requires a CRT and imports from kernel32
target_link_libraries(libmingwex INTERFACE libmsvcrt libkernel32)

add_library(libstdc++ STATIC IMPORTED GLOBAL)
execute_process(COMMAND ${GXX_EXECUTABLE} -print-file-name=libstdc++.a OUTPUT_VARIABLE LIBSTDCCXX_LOCATION)
string(STRIP ${LIBSTDCCXX_LOCATION} LIBSTDCCXX_LOCATION)
set_target_properties(libstdc++ PROPERTIES IMPORTED_LOCATION ${LIBSTDCCXX_LOCATION})
# libstdc++ requires libsupc++ and mingwex provided by GCC
target_link_libraries(libstdc++ INTERFACE libsupc++ libmingwex oldnames)
# this is for our SAL annotations
target_compile_definitions(libstdc++ INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:PAL_STDCPP_COMPAT>")

# Create our alias libraries
add_library(cppstl ALIAS libstdc++)

