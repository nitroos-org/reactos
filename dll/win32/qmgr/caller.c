/*
 * Queue Manager (BITS) caller identity
 *
 * The service runs as LocalSystem. A job belongs to the account that created
 * it: only that account (or an elevated administrator) may use it, and the
 * service touches files for a job only while impersonating the token that the
 * creator had at CreateJob.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winnt.h"
#include "rpc.h"
#define COBJMACROS
#include "qmgr.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(qmgr);

struct caller_facts
{
    union
    {
        TOKEN_USER user;
        BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } u;
    DWORD integrity;
    BOOL admin;
    BOOL restricted;
};

static BOOL get_token_facts(HANDLE token, struct caller_facts *facts)
{
    union
    {
        TOKEN_MANDATORY_LABEL label;
        BYTE buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    } integrity;
    BYTE admins[SECURITY_MAX_SID_SIZE];
    DWORD size;

    if (!GetTokenInformation(token, TokenUser, &facts->u, sizeof(facts->u), &size))
        return FALSE;
    if (!GetTokenInformation(token, TokenIntegrityLevel, &integrity, sizeof(integrity), &size))
        return FALSE;
    facts->integrity = *GetSidSubAuthority(integrity.label.Label.Sid,
                                           *GetSidSubAuthorityCount(integrity.label.Label.Sid) - 1);
    size = sizeof(admins);
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admins, &size))
        return FALSE;
    if (!CheckTokenMembership(token, admins, &facts->admin))
        return FALSE;
    facts->restricted = IsTokenRestricted(token);
    return TRUE;
}

/* The token of the client of the RPC call this thread is serving, as an impersonation token.
 * A call that did not come through RPC, or a client that lets the service only identify it,
 * gives no token. */
HRESULT get_caller_token(HANDLE *token)
{
    HANDLE thread_token;
    BOOL opened;
    DWORD error;

    *token = NULL;

    if (RpcImpersonateClient(NULL) != RPC_S_OK)
    {
        WARN("the caller cannot be impersonated\n");
        return E_ACCESSDENIED;
    }
    opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY | TOKEN_DUPLICATE, TRUE, &thread_token);
    error = GetLastError();
    if (RpcRevertToSelf() != RPC_S_OK)
        SetThreadToken(NULL, NULL);
    if (!opened)
    {
        WARN("no token of the caller: %lu\n", error);
        return E_ACCESSDENIED;
    }

    /* Fails for a token below the impersonation level */
    if (!DuplicateTokenEx(thread_token, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL,
                          SecurityImpersonation, TokenImpersonation, token))
    {
        WARN("the token of the caller cannot be used: %lu\n", GetLastError());
        CloseHandle(thread_token);
        *token = NULL;
        return E_ACCESSDENIED;
    }
    CloseHandle(thread_token);
    return S_OK;
}

BOOL token_is_elevated_admin(HANDLE token)
{
    struct caller_facts facts;

    return get_token_facts(token, &facts) && facts.admin && !facts.restricted &&
           facts.integrity >= SECURITY_MANDATORY_HIGH_RID;
}

/* Whether a caller may use a job whose files are handled with the owner token. An elevated
 * administrator may use every job. Anybody else must be the same user and must not hold
 * less than the owner token does, since whatever it asks of the job is done with that token. */
BOOL token_may_use_job(HANDLE caller, const BackgroundCopyJobImpl *job)
{
    struct caller_facts who, owner;

    if (token_is_elevated_admin(caller))
        return TRUE;
    if (!get_token_facts(caller, &who) || !get_token_facts(job->token, &owner))
        return FALSE;

    return EqualSid(who.u.user.User.Sid, owner.u.user.User.Sid) &&
           who.integrity >= owner.integrity &&
           (who.admin || !owner.admin) &&
           (!who.restricted || owner.restricted);
}

BOOL token_is_job_owner(HANDLE caller, const BackgroundCopyJobImpl *job)
{
    struct caller_facts who, owner;

    return get_token_facts(caller, &who) && get_token_facts(job->token, &owner) &&
           EqualSid(who.u.user.User.Sid, owner.u.user.User.Sid);
}

/* For every method of a job and of its files */
HRESULT job_check_caller(const BackgroundCopyJobImpl *job)
{
    HANDLE caller;
    HRESULT hr;

    if (FAILED(hr = get_caller_token(&caller)))
        return hr;
    if (!token_may_use_job(caller, job))
        hr = E_ACCESSDENIED;
    CloseHandle(caller);
    return hr;
}

/* Until job_revert, the thread acts as the owner of the job. A caller that fails must not go on; the last
 * error says why. Only file functions are called in between: a drive letter is one of the owner's then, so no
 * library may be loaded, and no network or COM call may be made for the owner. */
BOOL job_impersonate(const BackgroundCopyJobImpl *job)
{
    DWORD error;

    if (SetThreadToken(NULL, job->token))
        return TRUE;
    error = GetLastError();
    ERR("cannot act as the owner of job %p: %lu\n", job, error);
    SetLastError(error);
    return FALSE;
}

/* The last error stays that of the file function */
void job_revert(void)
{
    DWORD error = GetLastError();

    if (!SetThreadToken(NULL, NULL))
        ERR("cannot drop the owner's token: %lu\n", GetLastError());
    SetLastError(error);
}
