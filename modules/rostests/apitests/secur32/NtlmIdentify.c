/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The identification level a client asks for (ISC_REQ_IDENTIFY) limits the server's token, NTLM and
 *              Negotiate, with the caller's own and with explicit credentials
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10.0.19045 (x64 and x86, admin and standard user; explicit credentials of a second local
 * account as admin), a client and a server in one process:
 * - QuerySecurityContextToken gives an impersonation token at SecurityIdentification exactly when the client passed
 *   ISC_REQ_IDENTIFY, else at SecurityImpersonation; ImpersonateSecurityContext puts the same level on the thread.
 *   ISC_REQ_DELEGATE, ASC_REQ_IDENTIFY and integrity do not change it.
 * - The client reports ISC_RET_IDENTIFY and the server ASC_RET_IDENTIFY exactly when the client asked for it.
 * - NTLM: NTLMSSP_NEGOTIATE_IDENTIFY (0x00100000) is in the NEGOTIATE, the CHALLENGE and the AUTHENTICATE exactly
 *   when the client asked for it.
 */

#include <apitest.h>
#include <stdio.h>
#include <windef.h>
#include <winbase.h>
#include <lmaccess.h>
#include <lmerr.h>
#define SECURITY_WIN32
#include <sspi.h>

#define NEGOTIATE_IDENTIFY 0x00100000
#define OTHER_PASSWORD "Ntlm#Ident1pw"

static BYTE g_SelfSid[SECURITY_MAX_SID_SIZE];
static BYTE g_OtherSid[SECURITY_MAX_SID_SIZE];

static ULONG MessageFlags(const BYTE *p, ULONG len, ULONG off)
{
    if (len < off + 4 || memcmp(p, "NTLMSSP", 8))
        return 0xffffffff;
    return p[off] | (p[off + 1] << 8) | (p[off + 2] << 16) | ((ULONG)p[off + 3] << 24);
}

/* the level of a token and whether its user is the expected one */
static void CheckToken(HANDLE Token, SECURITY_IMPERSONATION_LEVEL Want, PSID User, const char *What)
{
    TOKEN_TYPE Type = 0;
    SECURITY_IMPERSONATION_LEVEL Level = (SECURITY_IMPERSONATION_LEVEL)-1;
    BYTE Buf[512];
    DWORD Size;

    ok(GetTokenInformation(Token, TokenType, &Type, sizeof(Type), &Size) && Type == TokenImpersonation,
       "%s: token type %d\n", What, Type);
    ok(GetTokenInformation(Token, TokenImpersonationLevel, &Level, sizeof(Level), &Size) && Level == Want,
       "%s: level %d, expected %d\n", What, Level, Want);
    ok(GetTokenInformation(Token, TokenUser, Buf, sizeof(Buf), &Size) && EqualSid(((TOKEN_USER *)Buf)->User.Sid, User),
       "%s: another user\n", What);
}

static void Exchange(const char *Pkg, SEC_WINNT_AUTH_IDENTITY_A *Id, PSID User, ULONG IscExtra, BOOL Integrity)
{
    ULONG Isc = ISC_REQ_CONNECTION | IscExtra | (Integrity ? ISC_REQ_INTEGRITY : 0);
    ULONG Asc = ASC_REQ_CONNECTION | (Integrity ? ASC_REQ_INTEGRITY : 0);
    BOOL Identify = (IscExtra & ISC_REQ_IDENTIFY) != 0, Ntlm = !strcmp(Pkg, "NTLM");
    SECURITY_IMPERSONATION_LEVEL Want = Identify ? SecurityIdentification : SecurityImpersonation;
    ULONG IscRet = 0, AscRet = 0, Neg = 0, Chal = 0, Auth = 0;
    SECURITY_STATUS Cst = SEC_E_INTERNAL_ERROR, Sst = SEC_E_INTERNAL_ERROR, st;
    CredHandle CCred, SCred;
    CtxtHandle CCtx, SCtx;
    TimeStamp Ts;
    BYTE CBuf[4096], SBuf[4096];
    SecBuffer Cb, Sb, In;
    SecBufferDesc Cd = { SECBUFFER_VERSION, 1, &Cb }, Sd = { SECBUFFER_VERSION, 1, &Sb }, Ind = { SECBUFFER_VERSION, 1, &In };
    BOOL HaveC = FALSE, HaveS = FALSE;
    HANDLE Token;
    char What[128];
    int Round;

    sprintf(What, "%s %s isc 0x%lx integrity %d", Pkg, Id ? "explicit" : "default", Isc, Integrity);
    st = AcquireCredentialsHandleA(NULL, (SEC_CHAR *)Pkg, SECPKG_CRED_OUTBOUND, NULL, Id, NULL, NULL, &CCred, &Ts);
    ok(st == SEC_E_OK, "%s: client credentials 0x%lx\n", What, st);
    if (st != SEC_E_OK)
        return;
    st = AcquireCredentialsHandleA(NULL, (SEC_CHAR *)Pkg, SECPKG_CRED_INBOUND, NULL, NULL, NULL, NULL, &SCred, &Ts);
    ok(st == SEC_E_OK, "%s: server credentials 0x%lx\n", What, st);
    if (st != SEC_E_OK)
    {
        FreeCredentialsHandle(&CCred);
        return;
    }

    Sb.BufferType = SECBUFFER_TOKEN;
    Sb.cbBuffer = 0;
    Sb.pvBuffer = SBuf;
    for (Round = 0; Round < 6; Round++)
    {
        In.BufferType = SECBUFFER_TOKEN; In.cbBuffer = Sb.cbBuffer; In.pvBuffer = SBuf;
        Cb.BufferType = SECBUFFER_TOKEN; Cb.cbBuffer = sizeof(CBuf); Cb.pvBuffer = CBuf;
        Cst = InitializeSecurityContextA(&CCred, HaveC ? &CCtx : NULL, NULL, Isc, 0, SECURITY_NETWORK_DREP,
                                         HaveC ? &Ind : NULL, 0, &CCtx, &Cd, &IscRet, &Ts);
        if (Cst != SEC_E_OK && Cst != SEC_I_CONTINUE_NEEDED)
            break;
        HaveC = TRUE;
        if (Ntlm && Round == 0) Neg = MessageFlags(CBuf, Cb.cbBuffer, 12);
        if (Ntlm && Round == 1) Auth = MessageFlags(CBuf, Cb.cbBuffer, 60);
        if (Cb.cbBuffer == 0 || Sst == SEC_E_OK)
            break;
        In.BufferType = SECBUFFER_TOKEN; In.cbBuffer = Cb.cbBuffer; In.pvBuffer = CBuf;
        Sb.BufferType = SECBUFFER_TOKEN; Sb.cbBuffer = sizeof(SBuf); Sb.pvBuffer = SBuf;
        Sst = AcceptSecurityContext(&SCred, HaveS ? &SCtx : NULL, &Ind, Asc, SECURITY_NETWORK_DREP, &SCtx, &Sd,
                                    &AscRet, &Ts);
        if (Sst != SEC_E_OK && Sst != SEC_I_CONTINUE_NEEDED)
            break;
        HaveS = TRUE;
        if (Ntlm && Round == 0) Chal = MessageFlags(SBuf, Sb.cbBuffer, 20);
        if (Sst == SEC_E_OK && (Cst == SEC_E_OK || Sb.cbBuffer == 0))
            break;
    }
    ok(Cst == SEC_E_OK && Sst == SEC_E_OK, "%s: exchange 0x%lx / 0x%lx\n", What, Cst, Sst);

    if (Cst == SEC_E_OK && Sst == SEC_E_OK)
    {
        ok(!!(IscRet & ISC_RET_IDENTIFY) == Identify, "%s: client attributes 0x%lx\n", What, IscRet);
        ok(!!(AscRet & ASC_RET_IDENTIFY) == Identify, "%s: server attributes 0x%lx\n", What, AscRet);
        if (Ntlm)
        {
            ok(!!(Neg & NEGOTIATE_IDENTIFY) == Identify, "%s: NEGOTIATE flags 0x%08lx\n", What, Neg);
            ok(!!(Chal & NEGOTIATE_IDENTIFY) == Identify, "%s: CHALLENGE flags 0x%08lx\n", What, Chal);
            ok(!!(Auth & NEGOTIATE_IDENTIFY) == Identify, "%s: AUTHENTICATE flags 0x%08lx\n", What, Auth);
        }
        st = QuerySecurityContextToken(&SCtx, &Token);
        ok(st == SEC_E_OK, "%s: QuerySecurityContextToken 0x%lx\n", What, st);
        if (st == SEC_E_OK)
        {
            CheckToken(Token, Want, User, What);
            CloseHandle(Token);
        }
        st = ImpersonateSecurityContext(&SCtx);
        ok(st == SEC_E_OK, "%s: ImpersonateSecurityContext 0x%lx\n", What, st);
        if (st == SEC_E_OK)
        {
            if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
            {
                CheckToken(Token, Want, User, What);
                CloseHandle(Token);
            }
            else
                ok(0, "%s: no thread token (%lu)\n", What, GetLastError());
            RevertSecurityContext(&SCtx);
        }
        SetThreadToken(NULL, NULL);
    }
    if (HaveC) DeleteSecurityContext(&CCtx);
    if (HaveS) DeleteSecurityContext(&SCtx);
    FreeCredentialsHandle(&CCred);
    FreeCredentialsHandle(&SCred);
}

static void Run(const char *Pkg, SEC_WINNT_AUTH_IDENTITY_A *Id, PSID User)
{
    static const ULONG Extra[] = { 0, ISC_REQ_IDENTIFY, ISC_REQ_DELEGATE, ISC_REQ_IDENTIFY | ISC_REQ_DELEGATE };
    unsigned i;

    for (i = 0; i < ARRAYSIZE(Extra); i++)
    {
        Exchange(Pkg, Id, User, Extra[i], FALSE);
        Exchange(Pkg, Id, User, Extra[i], TRUE);
    }
}

START_TEST(NtlmIdentify)
{
    char User[32], Computer[MAX_COMPUTERNAME_LENGTH + 1], Dom[256];
    WCHAR UserW[32];
    DWORD Len = sizeof(Computer), Err, SidLen = sizeof(g_OtherSid), DomLen = sizeof(Dom), Size;
    SEC_WINNT_AUTH_IDENTITY_A Id;
    SID_NAME_USE Use;
    USER_INFO_1 Ui;
    BYTE Buf[512];
    HANDLE Token;
    BOOL Other;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token) ||
        !GetTokenInformation(Token, TokenUser, Buf, sizeof(Buf), &Size))
    {
        skip("no process user (%lu)\n", GetLastError());
        return;
    }
    CopySid(sizeof(g_SelfSid), (PSID)g_SelfSid, ((TOKEN_USER *)Buf)->User.Sid);
    CloseHandle(Token);

    Run("NTLM", NULL, (PSID)g_SelfSid);
    Run("Negotiate", NULL, (PSID)g_SelfSid);

    /* explicit credentials of an account of this test (needs an administrator) */
    GetComputerNameA(Computer, &Len);
    sprintf(User, "ntlmid%lu", GetCurrentProcessId() % 100000);
    MultiByteToWideChar(CP_ACP, 0, User, -1, UserW, ARRAYSIZE(UserW));
    memset(&Ui, 0, sizeof(Ui));
    Ui.usri1_name = UserW;
    Ui.usri1_password = (LPWSTR)L"" OTHER_PASSWORD;
    Ui.usri1_priv = USER_PRIV_USER;
    Ui.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    Other = NetUserAdd(NULL, 1, (LPBYTE)&Ui, &Err) == NERR_Success;
    if (!Other)
    {
        skip("NetUserAdd failed: no explicit credentials rows\n");
        return;
    }
    if (LookupAccountNameA(NULL, User, (PSID)g_OtherSid, &SidLen, Dom, &DomLen, &Use))
    {
        memset(&Id, 0, sizeof(Id));
        Id.User = (unsigned char *)User;
        Id.UserLength = (unsigned long)strlen(User);
        Id.Domain = (unsigned char *)Computer;
        Id.DomainLength = (unsigned long)strlen(Computer);
        Id.Password = (unsigned char *)OTHER_PASSWORD;
        Id.PasswordLength = (unsigned long)strlen(OTHER_PASSWORD);
        Id.Flags = SEC_WINNT_AUTH_IDENTITY_ANSI;
        Run("NTLM", &Id, (PSID)g_OtherSid);
        Run("Negotiate", &Id, (PSID)g_OtherSid);
    }
    else
        ok(0, "LookupAccountName failed (%lu)\n", GetLastError());
    NetUserDel(NULL, UserW);
}
