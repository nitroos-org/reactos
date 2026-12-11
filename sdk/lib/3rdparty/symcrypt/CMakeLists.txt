
list(APPEND SOURCE
    lib/3des.c
    lib/AesTables.c
    lib/DesTables.c
    lib/FatalIntercept.c
    lib/IEEE802_11SaeCustom.c
    lib/ScsTable.c
    lib/a_dispatch.c
    lib/aes-asm.c
    lib/aes-c.c
    lib/aes-default-bc.c
    lib/aes-default.c
    lib/aes-key.c
    lib/aes-neon.c
    lib/aes-xmm.c
    lib/aes-ymm.c
    lib/aesCtrDrbg.c
    lib/aescmac.c
    lib/aeskw.c
    lib/blockciphermodes.c
    lib/ccm.c
    lib/chacha20.c
    lib/chacha20_poly1305.c
    lib/cpuid.c
    lib/cpuid_um.c
    lib/crt.c
    lib/desx.c
    lib/dh.c
    lib/dl_internal_groups.c
    lib/dlgroup.c
    lib/dlkey.c
    lib/dsa.c
    lib/ec_dh.c
    lib/ec_dispatch.c
    lib/ec_dsa.c
    lib/ec_internal_curve_params.c
    lib/ec_internal_curves.c
    lib/ec_montgomery.c
    lib/ec_mul.c
    lib/ec_short_weierstrass.c
    lib/ec_twisted_edwards.c
    lib/eckey.c
    lib/ecpoint.c
    lib/ecurve.c
    lib/env_windowsUserModeWin8_1.c
    lib/equal.c
    lib/fdef369_mod.c
    lib/fdef_general.c
    lib/fdef_int.c
    lib/fdef_mod.c
    lib/gcm.c
    lib/gen_int.c
    lib/ghash.c
    lib/hash.c
    lib/hkdf.c
    lib/hmac.c
    lib/hmacmd5.c
    lib/hmacsha1.c
    lib/hmacsha224.c
    lib/hmacsha256.c
    lib/hmacsha384.c
    lib/hmacsha3_224.c
    lib/hmacsha3_256.c
    lib/hmacsha3_384.c
    lib/hmacsha3_512.c
    lib/hmacsha512.c
    lib/hmacsha512_224.c
    lib/hmacsha512_256.c
    lib/kmac.c
    lib/libmain.c
    lib/lms.c
    lib/marvin32.c
    lib/md2.c
    lib/md4.c
    lib/md5.c
    lib/mldsa.c
    lib/mldsa_primitives.c
    lib/mlkem.c
    lib/mlkem_primitives.c
    lib/modexp.c
    lib/paddingPkcs7.c
    lib/pbkdf2.c
    lib/pbkdf2_hmacsha1.c
    lib/pbkdf2_hmacsha256.c
    lib/poly1305.c
    lib/primes.c
    lib/rc2.c
    lib/rc4.c
    lib/rdrand.c
    lib/rdseed.c
    lib/recoding.c
    lib/rsa_enc.c
    lib/rsa_padding.c
    lib/rsakey.c
    lib/scsTools.c
    lib/selftest.c
    lib/session.c
    lib/sha1.c
    lib/sha256-xmm.c
    lib/sha256.c
    lib/sha3.c
    lib/sha3_224.c
    lib/sha3_256.c
    lib/sha3_384.c
    lib/sha3_512.c
    lib/sha512.c
    lib/shake.c
    lib/sp800_108.c
    lib/sp800_108_hmacsha1.c
    lib/sp800_108_hmacsha256.c
    lib/sp800_108_hmacsha512.c
    lib/srtp_kdf.c
    lib/ssh_kdf.c
    lib/ssh_kdf_sha256.c
    lib/ssh_kdf_sha512.c
    lib/sskdf.c
    lib/tlsCbcVerify.c
    lib/tlsprf.c
    lib/xmss.c
    lib/xtsaes.c)

if(ARCH STREQUAL "i386")
    list(APPEND ASM_SOURCE
        lib/i386/aesasm.S
        lib/i386/fdef_asm.S
        lib/i386/wipe.S
    )
elseif(ARCH STREQUAL "amd64")
    list(APPEND ASM_SOURCE
        lib/amd64/aesasm.S
        lib/amd64/fdef369_asm.S
        lib/amd64/fdef_asm.S
        lib/amd64/fdef_mulx.S
        lib/amd64/sha256xmm_asm.S
        lib/amd64/wipe.S
    )
elseif(ARCH STREQUAL "arm")
    list(APPEND ASM_SOURCE
        lib/arm/aesasm.S
        lib/arm/fdef_asm.S
        lib/arm/wipe.S
    )
elseif(ARCH STREQUAL "arm64")
    list(APPEND ASM_SOURCE
        lib/arm64/fdef369_asm.S
        lib/arm64/fdef_asm.S
        lib/arm64/wipe.S
    )
elseif(ARCH STREQUAL "arm64ec")
    list(APPEND ASM_SOURCE
        lib/arm64ec/fdef369_asm.S
        lib/arm64ec/fdef_asm.S
        lib/arm64ec/wipe.S
    )
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    # Without __WINE_PE_BUILD the library is built for an unknown CPU: portable C only, no AES-NI, SHA-NI, PCLMULQDQ or
    # assembler code. The CPU specific code needs the compiler's own intrinsic headers (AES, PCLMULQDQ, SSSE3, AVX2,
    # SHA), which the reactos headers do not have. The headers that both have are forwarded to the compiler's; the others
    # are found behind the reactos include directories. x86intrin.h and the headers it pulls in redefine functions of
    # the reactos intrin.h and are not needed.
    execute_process(COMMAND ${CMAKE_C_COMPILER} -print-file-name=include
        OUTPUT_VARIABLE SYMCRYPT_COMPILER_INCLUDE OUTPUT_STRIP_TRAILING_WHITESPACE)
    set(SYMCRYPT_SHIM_DIR ${CMAKE_CURRENT_BINARY_DIR}/shim)
    foreach(_hdr emmintrin.h immintrin.h mmintrin.h pmmintrin.h xmmintrin.h)
        # the reactos intrin.h defines a few of these as well (SymCrypt uses none of them): while the outermost one is read
        # the compiler's copies get other names. The compiler's headers include each other, so only the outermost removes
        # the names again.
        file(WRITE ${SYMCRYPT_SHIM_DIR}/${_hdr}
"#ifdef SYMCRYPT_SHIM_ACTIVE\n#include \"${SYMCRYPT_COMPILER_INCLUDE}/${_hdr}\"\n#else\n#define SYMCRYPT_SHIM_ACTIVE\n"
"#define _mm_mfence gcc_mm_mfence\n#define _mm_lfence gcc_mm_lfence\n#define _mm_pause gcc_mm_pause\n"
"#define __lzcnt16 gcc_lzcnt16\n#define __lzcnt32 gcc_lzcnt32\n#define __lzcnt64 gcc_lzcnt64\n"
"#include \"${SYMCRYPT_COMPILER_INCLUDE}/${_hdr}\"\n"
"#undef _mm_mfence\n#undef _mm_lfence\n#undef _mm_pause\n#undef __lzcnt16\n#undef __lzcnt32\n#undef __lzcnt64\n#undef SYMCRYPT_SHIM_ACTIVE\n#endif\n")
    endforeach()
    # the reactos headers declare _xgetbv, which SymCrypt uses to find out whether the system saves the YMM state, but
    # have no definition
    file(WRITE ${SYMCRYPT_SHIM_DIR}/xsaveintrin.h
"extern __inline__ __attribute__((__always_inline__,__gnu_inline__)) unsigned long long _xgetbv(unsigned int xcr)\n"
"{\n    unsigned int lo, hi;\n    __asm__ __volatile__(\"xgetbv\" : \"=a\"(lo), \"=d\"(hi) : \"c\"(xcr));\n    return ((unsigned long long)hi << 32) | lo;\n}\n")
    # the reactos headers have no RDSEED intrinsics
    file(WRITE ${SYMCRYPT_SHIM_DIR}/rdseedintrin.h
"extern __inline__ __attribute__((__always_inline__,__gnu_inline__,__target__(\"rdseed\"))) int _rdseed32_step(unsigned int *p)\n"
"{\n    return __builtin_ia32_rdseed_si_step(p);\n}\n"
"#ifdef __x86_64__\n"
"extern __inline__ __attribute__((__always_inline__,__gnu_inline__,__target__(\"rdseed\"))) int _rdseed64_step(unsigned long long *p)\n"
"{\n    return __builtin_ia32_rdseed_di_step(p);\n}\n"
"#endif\n")
    file(WRITE ${SYMCRYPT_SHIM_DIR}/x86intrin.h "#include <immintrin.h>\n#include <rdseedintrin.h>\n")
    foreach(_hdr ia32intrin.h prfchwintrin.h mm3dnow.h)
        file(WRITE ${SYMCRYPT_SHIM_DIR}/${_hdr} "/* provided by the reactos intrin.h */\n")
    endforeach()
    # GetEnabledXStateFeatures is exported by kernel32 but not declared by the reactos headers
    file(WRITE ${SYMCRYPT_SHIM_DIR}/xstate_decl.h "unsigned long long __stdcall GetEnabledXStateFeatures(void);\n")
    set_source_files_properties(lib/env_windowsUserModeWin8_1.c PROPERTIES COMPILE_FLAGS "-include ${SYMCRYPT_SHIM_DIR}/xstate_decl.h")
    # inc/symcrypt_internal_shared.inc sets SYMCRYPT_DEBUG when DBG is defined at all, and reactos always defines it
    # (DBG=0 in release builds). The C code keeps the magic fields off for reactos (inc/symcrypt_internal.h), but
    # amd64/aesasm.S would still check them and stop the process with SymCryptFatal('magc') at every AES call that
    # takes the assembler path (processors without AES-NI or SSSE3). The assembler files use DBG for nothing else.
    # (A forced include, because the assembler rule puts the definitions after the flags.)
    file(WRITE ${SYMCRYPT_SHIM_DIR}/asm_nodbg.h "#undef DBG\n")
    set_source_files_properties(${ASM_SOURCE} PROPERTIES COMPILE_FLAGS "-include ${SYMCRYPT_SHIM_DIR}/asm_nodbg.h")
    add_asm_files(symcrypt_asm ${ASM_SOURCE})
    add_library(symcrypt STATIC ${SOURCE} ${symcrypt_asm})
    target_compile_definitions(symcrypt PUBLIC __WINE_PE_BUILD)
    target_include_directories(symcrypt BEFORE PRIVATE ${SYMCRYPT_SHIM_DIR})
    target_compile_options(symcrypt PRIVATE -idirafter ${SYMCRYPT_COMPILER_INCLUDE})
else()
    add_library(symcrypt STATIC ${SOURCE})
endif()
target_compile_definitions(symcrypt PUBLIC SYMCRYPT_PLATFORM_WINE)
target_include_directories(symcrypt PUBLIC ${REACTOS_SOURCE_DIR}/sdk/lib/3rdparty/symcrypt/inc)
target_include_directories(symcrypt PUBLIC ${REACTOS_SOURCE_DIR}/sdk/lib/3rdparty/symcrypt/lib)

if(MSVC)
    # warning C4068: unknown pragma 'GCC'
    target_compile_options(symcrypt PUBLIC /wd4068)
else()
    target_compile_options(symcrypt PRIVATE -Wno-pointer-sign -Wno-unused-function -Wno-missing-braces -Wno-unused-but-set-variable -Wno-comment -Wno-parentheses)
endif()

add_dependencies(symcrypt psdk)
