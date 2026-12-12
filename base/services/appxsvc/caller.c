/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Who is calling the service: identity by impersonation, class by token
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The service never believes a user name or a flag a client sends. The caller is the token the RPC runtime gives the
 * thread while it impersonates the client.
 */

#include <windows.h>
#include <winerror.h>
#include "appxcore.h"
#include "appxsvc_s.h"

BOOL WINAPI IsTokenRestricted(HANDLE TokenHandle);

#ifndef TokenIsAppContainer
#define TokenIsAppContainer ((TOKEN_INFORMATION_CLASS)29)
#endif

static BOOL query(HANDLE token, TOKEN_INFORMATION_CLASS type, PVOID *buffer)
{
    DWORD length = 0;
    PVOID p;

    GetTokenInformation(token, type, NULL, 0, &length);
    if (!length) return FALSE;
    p = HeapAlloc(GetProcessHeap(), 0, length);
    if (!p) return FALSE;
    if (!GetTokenInformation(token, type, p, length, &length))
    {
        HeapFree(GetProcessHeap(), 0, p);
        return FALSE;
    }
    *buffer = p;
    return TRUE;
}

DWORD appx_caller_from_token(HANDLE token, struct appx_caller *caller)
{
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    PSID anonymous = NULL, administrators = NULL;
    TOKEN_USER *user = NULL;
    TOKEN_GROUPS *groups = NULL;
    SECURITY_IMPERSONATION_LEVEL level;
    HANDLE copy = NULL;
    DWORD length, app_container = 0, error = ERROR_ACCESS_DENIED;
    BOOL member = FALSE, account = FALSE;
    TOKEN_TYPE type;

    memset(caller, 0, sizeof(*caller));
    /* an identification token of our own to ask CheckTokenMembership about, whatever the kind of the one given */
    if (!GetTokenInformation(token, TokenType, &type, sizeof(type), &length)) return ERROR_ACCESS_DENIED;
    if (type == TokenImpersonation)
    {
        if (!GetTokenInformation(token, TokenImpersonationLevel, &level, sizeof(level), &length)) return ERROR_ACCESS_DENIED;
        /* an anonymous-level token says nothing about who calls */
        if (level < SecurityIdentification) return ERROR_ACCESS_DENIED;
    }
    /* The service only ever IDENTIFIES a caller (DESIGN-MSIX-CLIENT-TRUST option O1): what it keeps is an identification-level
     * copy with TOKEN_QUERY only. It can be asked questions (groups, integrity, AccessCheck) and can never be impersonated, so
     * whoever owns the endpoint, a caller that grants more than that gains nothing and the service cannot act as a caller by a
     * mistake. A primary token is copied the same way. */
    if (!DuplicateTokenEx(token, TOKEN_QUERY, NULL, SecurityIdentification, TokenImpersonation, &copy))
        return ERROR_ACCESS_DENIED;

    if (!query(copy, TokenUser, (PVOID *)&user)) goto done;
    if (!AllocateAndInitializeSid(&nt, 1, SECURITY_ANONYMOUS_LOGON_RID, 0, 0, 0, 0, 0, 0, 0, &anonymous) ||
        !AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &administrators))
    { error = GetLastError(); goto done; }
    if (EqualSid(user->User.Sid, anonymous)) goto done;
    if (IsTokenRestricted(copy)) goto done;
    /* a caller below Medium integrity (a sandboxed process: protected-mode browser, a renderer) is refused for every operation,
     * Wait and Cancel included: what it installs would run at Medium (finding H4). Windows 10 does the same: a Low-integrity
     * Add, Stage or Provision is refused with 0x80070005 before the package is looked at (measured, kopus18 round 13). */
    {
        TOKEN_MANDATORY_LABEL *label = NULL;
        BOOL medium = FALSE;

        if (query(copy, TokenIntegrityLevel, (PVOID *)&label))
        {
            PSID sid = label->Label.Sid;

            if (IsValidSid(sid) && *GetSidSubAuthorityCount(sid) > 0)
                medium = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1) >= SECURITY_MANDATORY_MEDIUM_RID;
            HeapFree(GetProcessHeap(), 0, label);
        }
        if (!medium) goto done;     /* no integrity level at all: refused too */
    }
    length = sizeof(app_container);
    if (GetTokenInformation(copy, TokenIsAppContainer, &app_container, sizeof(app_container), &length) && app_container) goto done;
    if (!CheckTokenMembership(copy, administrators, &member)) member = FALSE;
    if (query(copy, TokenGroups, (PVOID *)&groups))
    {
        DWORD i;

        for (i = 0; i < groups->GroupCount; i++)
            if (EqualSid(groups->Groups[i].Sid, administrators)) account = TRUE;
    }

    length = GetLengthSid(user->User.Sid);
    caller->user = HeapAlloc(GetProcessHeap(), 0, length);
    if (!caller->user) { error = ERROR_OUTOFMEMORY; goto done; }
    CopySid(length, caller->user, user->User.Sid);
    caller->administrator = member;
    caller->admin_account = account;
    caller->token = copy;
    copy = NULL;
    error = ERROR_SUCCESS;
done:
    if (copy) CloseHandle(copy);
    if (anonymous) FreeSid(anonymous);
    if (administrators) FreeSid(administrators);
    HeapFree(GetProcessHeap(), 0, user);
    HeapFree(GetProcessHeap(), 0, groups);
    return error;
}

DWORD appx_caller_from_rpc(RPC_BINDING_HANDLE binding, struct appx_caller *caller)
{
    HANDLE token = NULL;
    DWORD error;

    memset(caller, 0, sizeof(*caller));
    if (RpcImpersonateClient(binding) != RPC_S_OK) return ERROR_ACCESS_DENIED;
    /* as ourselves: the token of an identify-level caller opens too, and is refused by its level */
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY | TOKEN_DUPLICATE, TRUE, &token))
        token = NULL;
    RpcRevertToSelf();
    if (!token) return ERROR_ACCESS_DENIED;
    error = appx_caller_from_token(token, caller);
    CloseHandle(token);
    return error;
}

void appx_caller_free(struct appx_caller *caller)
{
    if (caller->token) CloseHandle(caller->token);
    HeapFree(GetProcessHeap(), 0, caller->user);
    memset(caller, 0, sizeof(*caller));
}

BOOL appx_caller_may(const struct appx_caller *caller, DWORD kind)
{
    switch (kind)
    {
    case APPXSVC_OP_ADD:
    case APPXSVC_OP_STAGE:
    case APPXSVC_OP_REGISTER:
    case APPXSVC_OP_REMOVE:
        return TRUE;
    case APPXSVC_OP_PROVISION:
    case APPXSVC_OP_DEPROVISION:
    case APPXSVC_OP_REMOVE_ALL_USERS:
        return caller->administrator;
    default:
        return FALSE;
    }
}
