
#define STANDALONE
#include <apitest.h>

extern void func_AcceptedErrors(void);
extern void func_AsyncReadCount(void);
extern void func_CertificateExceptions(void);
extern void func_CertificateQuestions(void);
extern void func_ClosedConnection(void);
extern void func_CookieEx2(void);
extern void func_CookieExpires(void);
extern void func_CookieSecure(void);
extern void func_CrackFileUrl(void);
extern void func_FtpListing(void);
extern void func_HttpGzip(void);
extern void func_InternetOpen(void);
extern void func_ProxyAnswer(void);
extern void func_ProxyBypass(void);
extern void func_RedirectConfirmation(void);
extern void func_RedirectCredentials(void);
extern void func_RedirectScheme(void);
extern void func_RequestBodyTunnel(void);
extern void func_UrlZoneNames(void);

const struct test winetest_testlist[] =
{
    { "AcceptedErrors", func_AcceptedErrors },
    { "AsyncReadCount", func_AsyncReadCount },
    { "CertificateExceptions", func_CertificateExceptions },
    { "CertificateQuestions", func_CertificateQuestions },
    { "ClosedConnection", func_ClosedConnection },
    { "CookieEx2", func_CookieEx2 },
    { "CookieExpires", func_CookieExpires },
    { "CookieSecure", func_CookieSecure },
    { "CrackFileUrl", func_CrackFileUrl },
    { "FtpListing", func_FtpListing },
    { "HttpGzip", func_HttpGzip },
    { "InternetOpen", func_InternetOpen },
    { "ProxyAnswer", func_ProxyAnswer },
    { "ProxyBypass", func_ProxyBypass },
    { "RedirectConfirmation", func_RedirectConfirmation },
    { "RedirectCredentials", func_RedirectCredentials },
    { "RedirectScheme", func_RedirectScheme },
    { "RequestBodyTunnel", func_RequestBodyTunnel },
    { "UrlZoneNames", func_UrlZoneNames },

    { 0, 0 }
};
