
add_executable(wininet_apitest AcceptedErrors.c AsyncReadCount.c CertificateExceptions.c ClosedConnection.c CookieEx2.c CookieExpires.c CookieSecure.c CrackFileUrl.c FtpListing.c HttpGzip.c InternetOpen.c ProxyAnswer.c ProxyBypass.c RedirectConfirmation.c RedirectCredentials.c RedirectScheme.c RequestBodyTunnel.c UrlZoneNames.c testlist.c)
target_link_libraries(wininet_apitest tlsserver wine)
set_module_type(wininet_apitest win32cui)
add_delay_importlibs(wininet_apitest wininet ws2_32)
add_importlibs(wininet_apitest user32 advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET wininet_apitest)
