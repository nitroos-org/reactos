
# mbedTLS as the tree carries it, with the server side and the writing of certificates, that mbedtls.dll does not have.
# A module that links this library imports ws2_32, advapi32, msvcrt and kernel32.
set(MBEDTLS_DIR ${REACTOS_SOURCE_DIR}/dll/3rdparty/mbedtls)
foreach(name
    _reactos_strsafe_wrapper aes aesni arc4 asn1parse asn1write bignum blowfish camellia ccm chacha20 chachapoly cipher
    cipher_wrap ctr_drbg des dhm dsa ecdh ecdsa ecp ecp_curves entropy entropy_poll gcm hmac_drbg md md2 md4 md5 md_wrap
    oid padlock pk pk_wrap pkcs12 pkcs5 pkparse pkwrite platform platform_util poly1305 ripemd160 rsa rsa_internal sha1
    sha256 sha512 ssl_ciphersuites ssl_cli ssl_srv ssl_tls timing x509 x509_create x509_crt x509write_crt)
    list(APPEND MBEDTLS_SOURCE ${MBEDTLS_DIR}/${name}.c)
endforeach()

add_library(tlsserver STATIC tlsserver.c ${MBEDTLS_SOURCE})
target_include_directories(tlsserver PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(tlsserver PRIVATE
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs/mbedtls)
target_compile_definitions(tlsserver PRIVATE
    MINGW_HAS_SECURE_API CRTDLL
    MBEDTLS_SSL_SRV_C MBEDTLS_X509_CREATE_C MBEDTLS_X509_CRT_WRITE_C MBEDTLS_PK_WRITE_C)
if(NOT MSVC)
    set_source_files_properties(${MBEDTLS_SOURCE} PROPERTIES COMPILE_FLAGS "-Wno-pointer-sign -Wno-unused-function")
endif()
add_dependencies(tlsserver psdk)
