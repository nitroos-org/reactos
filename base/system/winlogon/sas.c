/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Winlogon
 * FILE:            base/system/winlogon/sas.c
 * PURPOSE:         Secure Attention Sequence
 * PROGRAMMERS:     Thomas Weidenmueller (w3seek@users.sourceforge.net)
 *                  Hervé Poussineau (hpoussin@reactos.org)
 *                  Arnav Bhatt (arnavbhatt288@gmail.com)
 * UPDATE HISTORY:
 *                  Created 28/03/2004
 */

/* INCLUDES *****************************************************************/

#include "winlogon.h"

#include <subsys/csr/csr.h>

#define WIN32_LEAN_AND_MEAN
#include <aclapi.h>
#include <mmsystem.h>
#include <userenv.h>
#include <ndk/setypes.h>
#include <ndk/sefuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>

/* GLOBALS ******************************************************************/

#define WINLOGON_SAS_CLASS L"SAS Window class"
#define WINLOGON_SAS_TITLE L"SAS window"

#define IDHK_CTRL_ALT_DEL   0
#define IDHK_CTRL_SHIFT_ESC 1
#define IDHK_WIN_L          2
#define IDHK_WIN_U          3

// #define EWX_FLAGS_MASK  0x00000014
// #define EWX_ACTION_MASK ~EWX_FLAGS_MASK

// FIXME: At the moment we use this value (select the lowbyte flags and some highbytes ones).
// It should be set such that it makes winlogon accepting only valid flags.
#define EWX_ACTION_MASK 0x5C0F

typedef struct tagLOGOFF_SHUTDOWN_DATA
{
    UINT Flags;
    PWLSESSION Session;
    BOOL UserLogoff; /* the user asked to log off (not the logoff that starts a shutdown) */
    HANDLE StopThread;      /* An earlier logoff is still being stopped, or NULL */
    BOOL Cancelled;  /* a program refused, or the asking was stopped */
} LOGOFF_SHUTDOWN_DATA, *PLOGOFF_SHUTDOWN_DATA;

static BOOL ExitReactOSInProgress = FALSE;

LUID LuidNone = {0, 0};

typedef struct tagLOGON_SOUND_DATA
{
    HANDLE UserToken;
    BOOL IsStartup;
} LOGON_SOUND_DATA, *PLOGON_SOUND_DATA;

/* FUNCTIONS ****************************************************************/

/*
 * The logon of an interactive session records its name in the user's volatile environment, where
 * CreateEnvironmentBlock finds it: 'Volatile Environment\<session id>' with SESSIONNAME = Console
 * (the interactive session is the console session) and an empty CLIENTNAME, as on Windows.
 */
static VOID
CreateSessionVolatileEnvironment(
    IN PWLSESSION Session)
{
    static const WCHAR SessionName[] = L"Console";
    static const WCHAR ClientName[] = L"";
    WCHAR KeyName[32];
    WCHAR ProfilePath[MAX_PATH];
    HKEY hKeyCurrentUser, hKeyVolatileEnv, hKeySession;

    if (WlSessionId == 0 || !Session->UserToken)
        return;

    if (!ImpersonateLoggedOnUser(Session->UserToken))
    {
        ERR("ImpersonateLoggedOnUser() failed with error %lu\n", GetLastError());
        return;
    }

    if (RegOpenCurrentUser(KEY_CREATE_SUB_KEY, &hKeyCurrentUser) == ERROR_SUCCESS)
    {
        if (RegCreateKeyExW(hKeyCurrentUser, L"Volatile Environment", 0, NULL, REG_OPTION_VOLATILE,
                            KEY_CREATE_SUB_KEY | KEY_SET_VALUE, NULL, &hKeyVolatileEnv, NULL) == ERROR_SUCCESS)
        {
            /* The profile folder names HOMEDRIVE (the drive with its colon) and HOMEPATH (the rest of the path) */
            DWORD cchProfile = ARRAYSIZE(ProfilePath);
            if (GetUserProfileDirectoryW(Session->UserToken, ProfilePath, &cchProfile) &&
                wcslen(ProfilePath) > 2 && ProfilePath[1] == L':')
            {
                WCHAR HomeDrive[3] = {ProfilePath[0], ProfilePath[1], UNICODE_NULL};

                RegSetValueExW(hKeyVolatileEnv, L"HOMEDRIVE", 0, REG_SZ, (const BYTE*)HomeDrive, sizeof(HomeDrive));
                RegSetValueExW(hKeyVolatileEnv, L"HOMEPATH", 0, REG_SZ, (const BYTE*)(ProfilePath + 2),
                               (wcslen(ProfilePath + 2) + 1) * sizeof(WCHAR));
            }

            StringCchPrintfW(KeyName, ARRAYSIZE(KeyName), L"%lu", WlSessionId);
            if (RegCreateKeyExW(hKeyVolatileEnv, KeyName, 0, NULL, REG_OPTION_VOLATILE,
                                KEY_SET_VALUE, NULL, &hKeySession, NULL) == ERROR_SUCCESS)
            {
                RegSetValueExW(hKeySession, L"SESSIONNAME", 0, REG_SZ, (const BYTE*)SessionName, sizeof(SessionName));
                RegSetValueExW(hKeySession, L"CLIENTNAME", 0, REG_SZ, (const BYTE*)ClientName, sizeof(ClientName));
                RegCloseKey(hKeySession);
            }
            RegCloseKey(hKeyVolatileEnv);
        }
        RegCloseKey(hKeyCurrentUser);
    }

    RevertToSelf();
}

static BOOL
StartTaskManager(
    IN OUT PWLSESSION Session)
{
    LPVOID lpEnvironment;
    BOOL ret;

    if (!Session->Gina.Functions.WlxStartApplication)
        return FALSE;

    if (!CreateEnvironmentBlock(
        &lpEnvironment,
        Session->UserToken,
        TRUE))
    {
        return FALSE;
    }

    ret = Session->Gina.Functions.WlxStartApplication(
        Session->Gina.Context,
        L"Default",
        lpEnvironment,
        L"taskmgr.exe");

    DestroyEnvironmentBlock(lpEnvironment);
    return ret;
}

static BOOL
StartUserShell(
    IN OUT PWLSESSION Session)
{
    LPVOID lpEnvironment = NULL;
    BOOLEAN Old;
    BOOL ret;

    /* Create environment block for the user */
    if (!CreateEnvironmentBlock(&lpEnvironment, Session->UserToken, TRUE))
    {
        WARN("WL: CreateEnvironmentBlock() failed\n");
        return FALSE;
    }

    /* Get privilege */
    /* FIXME: who should do it? winlogon or gina? */
    /* FIXME: reverting to lower privileges after creating user shell? */
    RtlAdjustPrivilege(SE_ASSIGNPRIMARYTOKEN_PRIVILEGE, TRUE, FALSE, &Old);

    ret = Session->Gina.Functions.WlxActivateUserShell(
                Session->Gina.Context,
                L"Default",
                NULL, /* FIXME */
                lpEnvironment);

    DestroyEnvironmentBlock(lpEnvironment);
    return ret;
}


BOOL
SetDefaultLanguage(
    IN PWLSESSION Session)
{
    BOOL ret = FALSE;
    BOOL UserProfile;
    LONG rc;
    HKEY UserKey, hKey = NULL;
    LPCWSTR SubKey, ValueName;
    DWORD dwType, dwSize;
    LPWSTR Value = NULL;
    UNICODE_STRING ValueString;
    NTSTATUS Status;
    LCID Lcid;

    UserProfile = (Session && Session->UserToken);

    if (UserProfile && !ImpersonateLoggedOnUser(Session->UserToken))
    {
        ERR("WL: ImpersonateLoggedOnUser() failed with error %lu\n", GetLastError());
        return FALSE;
        // FIXME: ... or use the default language of the system??
        // UserProfile = FALSE;
    }

    if (UserProfile)
    {
        rc = RegOpenCurrentUser(MAXIMUM_ALLOWED, &UserKey);
        if (rc != ERROR_SUCCESS)
        {
            TRACE("RegOpenCurrentUser() failed with error %lu\n", rc);
            goto cleanup;
        }

        SubKey = L"Control Panel\\International";
        ValueName = L"Locale";
    }
    else
    {
        UserKey = NULL;
        SubKey = L"System\\CurrentControlSet\\Control\\Nls\\Language";
        ValueName = L"Default";
    }

    rc = RegOpenKeyExW(UserKey ? UserKey : HKEY_LOCAL_MACHINE,
                       SubKey,
                       0,
                       KEY_READ,
                       &hKey);

    if (UserKey)
        RegCloseKey(UserKey);

    if (rc != ERROR_SUCCESS)
    {
        TRACE("RegOpenKeyEx() failed with error %lu\n", rc);
        /* A user hive without locale settings (a new or an empty one): the locale stays the system's default */
        if (UserProfile && (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND))
            ret = TRUE;
        goto cleanup;
    }

    rc = RegQueryValueExW(hKey,
                          ValueName,
                          NULL,
                          &dwType,
                          NULL,
                          &dwSize);
    if (rc != ERROR_SUCCESS)
    {
        TRACE("RegQueryValueEx() failed with error %lu\n", rc);
        /* The same when the key is there but not the value */
        if (UserProfile && (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND))
            ret = TRUE;
        goto cleanup;
    }
    else if (dwType != REG_SZ)
    {
        TRACE("Wrong type for %S\\%S registry entry (got 0x%lx, expected 0x%x)\n",
            SubKey, ValueName, dwType, REG_SZ);
        /* A user's setting that is no locale at all: the locale stays the system's default */
        if (UserProfile)
            ret = TRUE;
        goto cleanup;
    }

    Value = HeapAlloc(GetProcessHeap(), 0, dwSize);
    if (!Value)
    {
        TRACE("HeapAlloc() failed\n");
        goto cleanup;
    }
    rc = RegQueryValueExW(hKey,
                          ValueName,
                          NULL,
                          NULL,
                          (LPBYTE)Value,
                          &dwSize);
    if (rc != ERROR_SUCCESS)
    {
        TRACE("RegQueryValueEx() failed with error %lu\n", rc);
        goto cleanup;
    }

    /* Convert Value to a Lcid */
    ValueString.Length = ValueString.MaximumLength = (USHORT)dwSize;
    ValueString.Buffer = Value;
    Status = RtlUnicodeStringToInteger(&ValueString, 16, (PULONG)&Lcid);
    if (!NT_SUCCESS(Status))
    {
        TRACE("RtlUnicodeStringToInteger() failed with status 0x%08lx\n", Status);
        if (UserProfile)
            ret = TRUE;
        goto cleanup;
    }

    TRACE("%s language is 0x%08lx\n",
        UserProfile ? "User" : "System", Lcid);
    Status = NtSetDefaultLocale(UserProfile, Lcid);
    if (!NT_SUCCESS(Status))
    {
        TRACE("NtSetDefaultLocale() failed with status 0x%08lx\n", Status);
        goto cleanup;
    }

    ret = TRUE;

cleanup:
    if (Value)
        HeapFree(GetProcessHeap(), 0, Value);

    if (hKey)
        RegCloseKey(hKey);

    if (UserProfile)
        RevertToSelf();

    return ret;
}

BOOL
PlaySoundRoutine(
    IN LPCWSTR FileName,
    IN UINT bLogon,
    IN UINT Flags)
{
    typedef BOOL (WINAPI *PLAYSOUNDW)(LPCWSTR,HMODULE,DWORD);
    typedef UINT (WINAPI *WAVEOUTGETNUMDEVS)(VOID);
    PLAYSOUNDW Play;
    WAVEOUTGETNUMDEVS waveOutGetNumDevs;
    UINT NumDevs;
    HMODULE hLibrary;
    BOOL Ret = FALSE;

    hLibrary = LoadLibraryW(L"winmm.dll");
    if (!hLibrary)
        return FALSE;

    waveOutGetNumDevs = (WAVEOUTGETNUMDEVS)GetProcAddress(hLibrary, "waveOutGetNumDevs");
    Play = (PLAYSOUNDW)GetProcAddress(hLibrary, "PlaySoundW");

    _SEH2_TRY
    {
        if (waveOutGetNumDevs)
        {
            NumDevs = waveOutGetNumDevs();
            if (!NumDevs)
            {
                if (!bLogon)
                    Beep(440, 125);
                _SEH2_LEAVE;
            }
        }

        if (Play)
            Ret = Play(FileName, NULL, Flags);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ERR("WL: Exception while playing sound '%S', Status 0x%08lx\n",
            FileName ? FileName : L"(n/a)", _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    FreeLibrary(hLibrary);

    return Ret;
}

static
DWORD
WINAPI
PlayLogonSoundThread(
    _In_ LPVOID lpParameter)
{
    PLOGON_SOUND_DATA SoundData = (PLOGON_SOUND_DATA)lpParameter;
    SERVICE_STATUS_PROCESS Info;
    DWORD dwSize;
    ULONG Index = 0;
    SC_HANDLE hSCManager, hService;

    /* Open the service manager */
    hSCManager = OpenSCManager(NULL, NULL, SC_MANAGER_CONNECT);
    if (!hSCManager)
    {
        ERR("OpenSCManager failed (%x)\n", GetLastError());
        goto Cleanup;
    }

    /* Open the wdmaud service */
    hService = OpenServiceW(hSCManager, L"wdmaud", GENERIC_READ);
    if (!hService)
    {
        /* The service is not installed */
        TRACE("Failed to open wdmaud service (%x)\n", GetLastError());
        CloseServiceHandle(hSCManager);
        goto Cleanup;
    }

    /* Wait for wdmaud to start */
    do
    {
        if (!QueryServiceStatusEx(hService, SC_STATUS_PROCESS_INFO, (LPBYTE)&Info, sizeof(SERVICE_STATUS_PROCESS), &dwSize))
        {
            TRACE("QueryServiceStatusEx failed (%x)\n", GetLastError());
            break;
        }

        if (Info.dwCurrentState == SERVICE_RUNNING)
            break;

        Sleep(1000);

    } while (Index++ < 20);

    CloseServiceHandle(hService);
    CloseServiceHandle(hSCManager);

    /* If wdmaud is not running exit */
    if (Info.dwCurrentState != SERVICE_RUNNING)
    {
        WARN("wdmaud has not started!\n");
        goto Cleanup;
    }

    /* Sound subsystem is running. Play logon sound. */
    TRACE("Playing %s sound\n", SoundData->IsStartup ? "startup" : "logon");
    if (!ImpersonateLoggedOnUser(SoundData->UserToken))
    {
        ERR("ImpersonateLoggedOnUser failed (%x)\n", GetLastError());
    }
    else
    {
        PlaySoundRoutine(SoundData->IsStartup ? L"SystemStart" : L"WindowsLogon",
                         TRUE,
                         SND_ALIAS | SND_NODEFAULT);
        RevertToSelf();
    }

Cleanup:
    HeapFree(GetProcessHeap(), 0, SoundData);
    return 0;
}

static
VOID
PlayLogonSound(
    _In_ PWLSESSION Session)
{
    PLOGON_SOUND_DATA SoundData;
    HANDLE hThread;

    SoundData = HeapAlloc(GetProcessHeap(), 0, sizeof(LOGON_SOUND_DATA));
    if (!SoundData)
        return;

    SoundData->UserToken = Session->UserToken;
    SoundData->IsStartup = IsFirstLogon(Session);

    hThread = CreateThread(NULL, 0, PlayLogonSoundThread, SoundData, 0, NULL);
    if (!hThread)
    {
        HeapFree(GetProcessHeap(), 0, SoundData);
        return;
    }
    CloseHandle(hThread);
}

static
VOID
PlayLogoffShutdownSound(
    _In_ PWLSESSION Session,
    _In_ BOOL bShutdown)
{
    if (!ImpersonateLoggedOnUser(Session->UserToken))
        return;

    /* NOTE: Logoff and shutdown sounds play synchronously */
    PlaySoundRoutine(bShutdown ? L"SystemExit" : L"WindowsLogoff",
                     FALSE,
                     SND_ALIAS | SND_NODEFAULT);

    RevertToSelf();
}

static
BOOL
PlayEventSound(
    _In_ PWLSESSION Session,
    _In_ LPCWSTR EventName)
{
    BOOL bRet;

    if (!ImpersonateLoggedOnUser(Session->UserToken))
        return FALSE;

    bRet = PlaySoundRoutine(EventName, FALSE, SND_ALIAS | SND_ASYNC | SND_NODEFAULT);

    RevertToSelf();

    return bRet;
}

static
VOID
CloseAllConnections(
    _In_ PWLSESSION Session)
{
    if (!Session->UserToken || !ImpersonateLoggedOnUser(Session->UserToken))
        return;
    WNetClearConnections(NULL);
    RevertToSelf();
}

/**
 * @brief
 * Frees the Profile information structure (WLX_PROFILE_V1_0
 * or WLX_PROFILE_V2_0) allocated by the GINA.
 **/
static VOID
FreeWlxProfileInfo(
    _Inout_ PVOID Profile)
{
    PWLX_PROFILE_V2_0 pProfile = (PWLX_PROFILE_V2_0)Profile;

    if (pProfile->dwType != WLX_PROFILE_TYPE_V1_0
     && pProfile->dwType != WLX_PROFILE_TYPE_V2_0)
    {
        ERR("WL: Wrong profile info\n");
        return;
    }

    if (pProfile->pszProfile)
        LocalFree(pProfile->pszProfile);
    if (pProfile->dwType >= WLX_PROFILE_TYPE_V2_0)
    {
        if (pProfile->pszPolicy)
            LocalFree(pProfile->pszPolicy);
        if (pProfile->pszNetworkDefaultUserProfile)
            LocalFree(pProfile->pszNetworkDefaultUserProfile);
        if (pProfile->pszServerName)
            LocalFree(pProfile->pszServerName);
        if (pProfile->pszEnvironment)
            LocalFree(pProfile->pszEnvironment);
    }
}

/**
 * @brief
 * Frees the MPR information structure allocated by the GINA.
 *
 * @note
 * Currently used only in HandleLogon(), but will also be used
 * by WlxChangePasswordNotify(Ex) once implemented.
 **/
static VOID
FreeWlxMprInfo(
    _Inout_ PWLX_MPR_NOTIFY_INFO MprNotifyInfo)
{
    if (MprNotifyInfo->pszUserName)
        LocalFree(MprNotifyInfo->pszUserName);
    if (MprNotifyInfo->pszDomain)
        LocalFree(MprNotifyInfo->pszDomain);
    if (MprNotifyInfo->pszPassword)
    {
        /* Zero out the password buffer before freeing it */
        SIZE_T pwdLen = (wcslen(MprNotifyInfo->pszPassword) + 1) * sizeof(WCHAR);
        SecureZeroMemory(MprNotifyInfo->pszPassword, pwdLen);
        LocalFree(MprNotifyInfo->pszPassword);
    }
    if (MprNotifyInfo->pszOldPassword)
    {
        /* Zero out the password buffer before freeing it */
        SIZE_T pwdLen = (wcslen(MprNotifyInfo->pszOldPassword) + 1) * sizeof(WCHAR);
        SecureZeroMemory(MprNotifyInfo->pszOldPassword, pwdLen);
        LocalFree(MprNotifyInfo->pszOldPassword);
    }
}

/*
 * The named-object directories of a session other than 0 (\Sessions\<n>\BaseNamedObjects and
 * \Sessions\<n>\AppContainerNamedObjects) give the user who is logged on in the session the entries Windows
 * gives them (measured on Windows 10 22H2, session 1): the user full access, the logon SID query, traverse,
 * create object and subdirectory, read control, and full access inherited by what is created in them.
 * Without them the user can create no named object in its own session. They are given at logon and taken
 * away at logoff (the next logon in the session is another logon). Session 0 is never changed.
 */
static
BOOL
WlIsLogonEntry(
    _In_ PACE_HEADER Ace,
    _In_ PSID UserSid,
    _In_ PSID LogonSid)
{
    PSID AceSid;

    if (Ace->AceType != ACCESS_ALLOWED_ACE_TYPE)
        return FALSE;
    AceSid = (PSID)&((PACCESS_ALLOWED_ACE)Ace)->SidStart;
    return RtlEqualSid(AceSid, UserSid) || RtlEqualSid(AceSid, LogonSid);
}

/*
 * The Secondary Logon service changes the same two DACLs (an entry for the logon of a program it starts in this
 * session), also by read, change, write. Both take this mutex of the session around their change, so that neither
 * loses the other's entry. It is in \Sessions\<n>\Windows, where only SYSTEM may create objects, and only SYSTEM
 * may open it. Returns the owned mutex, or NULL when it could not be had in time (the change is made anyway: a
 * lost entry is better than a logon that never completes).
 */
static
HANDLE
WlLockSessionNamespace(VOID)
{
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    UCHAR AclBuffer[sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE];
    PACL Dacl = (PACL)AclBuffer;
    SECURITY_DESCRIPTOR Sd;
    PSID SystemSid = NULL;
    WCHAR Path[64];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE Mutant = NULL;
    NTSTATUS Status;

    Status = RtlAllocateAndInitializeSid(&NtAuthority, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &SystemSid);
    if (NT_SUCCESS(Status))
        Status = RtlCreateAcl(Dacl, sizeof(AclBuffer), ACL_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, MUTANT_ALL_ACCESS, SystemSid);
    if (NT_SUCCESS(Status))
        Status = RtlCreateSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(&Sd, TRUE, Dacl, FALSE);
    if (NT_SUCCESS(Status))
    {
        StringCchPrintfW(Path, RTL_NUMBER_OF(Path), L"\\Sessions\\%lu\\Windows\\NamedObjectsAccessLock", WlSessionId);
        RtlInitUnicodeString(&Name, Path);
        InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_OPENIF, NULL, &Sd);
        Status = NtCreateMutant(&Mutant, MUTANT_ALL_ACCESS, &ObjectAttributes, FALSE);
    }
    if (SystemSid)
        RtlFreeSid(SystemSid);
    if (!NT_SUCCESS(Status))
    {
        ERR("WL: no lock for the named-object directories, Status 0x%08lx\n", Status);
        return NULL;
    }
    switch (WaitForSingleObject(Mutant, 30000))
    {
        case WAIT_OBJECT_0:
        case WAIT_ABANDONED:
            return Mutant;
        default:
            ERR("WL: the lock of the named-object directories is not free\n");
            NtClose(Mutant);
            return NULL;
    }
}

static
VOID
WlSetSessionNamespaceAccess(
    _In_ HANDLE UserToken,
    _In_ BOOL Grant)
{
    HANDLE Lock;
    static const PCWSTR Directories[] = { L"BaseNamedObjects", L"AppContainerNamedObjects" };
    const ACCESS_MASK LogonAccess = DIRECTORY_QUERY | DIRECTORY_TRAVERSE | DIRECTORY_CREATE_OBJECT |
                                    DIRECTORY_CREATE_SUBDIRECTORY | READ_CONTROL;
    UCHAR UserBuffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
    PTOKEN_GROUPS Groups = NULL;
    PSID UserSid, LogonSid = NULL;
    ULONG Length, i, d;
    NTSTATUS Status;

    if (WlSessionId == 0 || !UserToken)
        return;

    Status = NtQueryInformationToken(UserToken, TokenUser, User, sizeof(UserBuffer), &Length);
    if (!NT_SUCCESS(Status))
    {
        ERR("WL: no user of the logon token, Status 0x%08lx\n", Status);
        return;
    }
    UserSid = User->User.Sid;

    Status = NtQueryInformationToken(UserToken, TokenGroups, NULL, 0, &Length);
    if (Status == STATUS_BUFFER_TOO_SMALL)
    {
        Groups = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
        if (Groups)
            Status = NtQueryInformationToken(UserToken, TokenGroups, Groups, Length, &Length);
        else
            Status = STATUS_NO_MEMORY;
    }
    if (NT_SUCCESS(Status) && Groups)
    {
        for (i = 0; i < Groups->GroupCount; i++)
        {
            if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
            {
                LogonSid = Groups->Groups[i].Sid;
                break;
            }
        }
    }
    if (!LogonSid)
    {
        ERR("WL: no logon SID in the logon token, Status 0x%08lx\n", Status);
        goto Quit;
    }

    Lock = WlLockSessionNamespace();
    for (d = 0; d < RTL_NUMBER_OF(Directories); d++)
    {
        WCHAR Path[64];
        UNICODE_STRING Name;
        OBJECT_ATTRIBUTES ObjectAttributes;
        HANDLE Directory;
        PSECURITY_DESCRIPTOR OldSd = NULL;
        SECURITY_DESCRIPTOR NewSd;
        PACL OldDacl = NULL, NewDacl = NULL;
        BOOLEAN Present = FALSE, Defaulted;
        PACE_HEADER Ace;
        ULONG AclLength;

        StringCchPrintfW(Path, RTL_NUMBER_OF(Path), L"\\Sessions\\%lu\\%s", WlSessionId, Directories[d]);
        RtlInitUnicodeString(&Name, Path);
        InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtOpenDirectoryObject(&Directory, READ_CONTROL | WRITE_DAC, &ObjectAttributes);
        if (!NT_SUCCESS(Status))
        {
            ERR("WL: cannot open %S, Status 0x%08lx\n", Path, Status);
            continue;
        }

        Status = NtQuerySecurityObject(Directory, DACL_SECURITY_INFORMATION, NULL, 0, &Length);
        if (Status == STATUS_BUFFER_TOO_SMALL)
        {
            OldSd = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
            Status = OldSd ? NtQuerySecurityObject(Directory, DACL_SECURITY_INFORMATION, OldSd, Length, &Length)
                           : STATUS_NO_MEMORY;
        }
        if (NT_SUCCESS(Status))
            Status = RtlGetDaclSecurityDescriptor(OldSd, &Present, &OldDacl, &Defaulted);
        if (!NT_SUCCESS(Status) || !Present || !OldDacl)
        {
            ERR("WL: no DACL on %S, Status 0x%08lx\n", Path, Status);
            goto Next;
        }

        /*
         * The old entries, without any of this logon's, then this logon's when granting. The new list is sized for
         * exactly what it holds: the directory keeps the size it is given, so a list sized from the old one grew at
         * every logon and logoff until it no longer fitted in an ACL (then no logon got its entries).
         */
        AclLength = sizeof(ACL);
        for (i = 0; i < OldDacl->AceCount; i++)
        {
            if (NT_SUCCESS(RtlGetAce(OldDacl, i, (PVOID*)&Ace)) && !WlIsLogonEntry(Ace, UserSid, LogonSid))
                AclLength += Ace->AceSize;
        }
        if (Grant)
            AclLength += 3 * (sizeof(ACCESS_ALLOWED_ACE) - sizeof(ULONG)) + RtlLengthSid(UserSid) + 2 * RtlLengthSid(LogonSid);
        NewDacl = RtlAllocateHeap(RtlGetProcessHeap(), 0, AclLength);
        if (!NewDacl)
            goto Next;
        Status = RtlCreateAcl(NewDacl, AclLength, ACL_REVISION);
        for (i = 0; NT_SUCCESS(Status) && i < OldDacl->AceCount; i++)
        {
            if (!NT_SUCCESS(RtlGetAce(OldDacl, i, (PVOID*)&Ace)) || WlIsLogonEntry(Ace, UserSid, LogonSid))
                continue;
            Status = RtlAddAce(NewDacl, ACL_REVISION, MAXULONG, Ace, Ace->AceSize);
        }
        if (NT_SUCCESS(Status) && Grant)
        {
            Status = RtlAddAccessAllowedAceEx(NewDacl, ACL_REVISION, 0, DIRECTORY_ALL_ACCESS, UserSid);
            if (NT_SUCCESS(Status))
                Status = RtlAddAccessAllowedAceEx(NewDacl, ACL_REVISION,
                                                  OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | INHERIT_ONLY_ACE,
                                                  GENERIC_ALL, LogonSid);
            if (NT_SUCCESS(Status))
                Status = RtlAddAccessAllowedAceEx(NewDacl, ACL_REVISION, 0, LogonAccess, LogonSid);
        }
        if (NT_SUCCESS(Status))
            Status = RtlCreateSecurityDescriptor(&NewSd, SECURITY_DESCRIPTOR_REVISION);
        if (NT_SUCCESS(Status))
            Status = RtlSetDaclSecurityDescriptor(&NewSd, TRUE, NewDacl, FALSE);
        if (NT_SUCCESS(Status))
            Status = NtSetSecurityObject(Directory, DACL_SECURITY_INFORMATION, &NewSd);
        if (!NT_SUCCESS(Status))
            ERR("WL: cannot set the logon's access on %S, Status 0x%08lx\n", Path, Status);

Next:
        if (NewDacl) RtlFreeHeap(RtlGetProcessHeap(), 0, NewDacl);
        if (OldSd) RtlFreeHeap(RtlGetProcessHeap(), 0, OldSd);
        NtClose(Directory);
    }
    if (Lock)
    {
        NtReleaseMutant(Lock, NULL);
        NtClose(Lock);
    }

Quit:
    if (Groups) RtlFreeHeap(RtlGetProcessHeap(), 0, Groups);
}

static
BOOL
HandleLogon(
    IN OUT PWLSESSION Session)
{
    BOOL ret = FALSE;

    /*
     * The LSA gives the logon token the session of the process that asked for the logon, which is this one.
     * Setting it here again makes sure of it, whatever made the token, before anything runs with it: the shell,
     * the screen saver and every process of the user start in this session and not in session 0 (setting it needs
     * SeTcbPrivilege, which Winlogon holds). In session 0 there is nothing to set.
     */
    if (WlSessionId != 0 && Session->UserToken)
    {
        BOOLEAN Old;
        NTSTATUS Status;
        ULONG NewSessionId = WlSessionId;

        Status = RtlAdjustPrivilege(SE_TCB_PRIVILEGE, TRUE, FALSE, &Old);
        if (NT_SUCCESS(Status))
        {
            Status = NtSetInformationToken(Session->UserToken,
                                           TokenSessionId,
                                           &NewSessionId,
                                           sizeof(NewSessionId));
            RtlAdjustPrivilege(SE_TCB_PRIVILEGE, Old, FALSE, &Old);
        }
        if (!NT_SUCCESS(Status))
        {
            /* Never start the user's processes in another session */
            ERR("WL: cannot give the logon token session %lu, Status 0x%08lx\n", WlSessionId, Status);
            goto cleanup;
        }

        /* The user's named objects in this session */
        WlSetSessionNamespaceAccess(Session->UserToken, TRUE);
    }

    /* Loading personal settings */
    DisplayStatusMessage(Session, Session->WinlogonDesktop, IDS_LOADINGYOURPERSONALSETTINGS);

    Session->hProfileInfo = NULL;
    if (!(Session->Options & WLX_LOGON_OPT_NO_PROFILE))
    {
        HKEY hKey;
        LONG lError;
        BOOL bNoPopups = FALSE;
        PROFILEINFOW ProfileInfo;

        if (Session->Profile == NULL
         || (Session->Profile->dwType != WLX_PROFILE_TYPE_V1_0
          && Session->Profile->dwType != WLX_PROFILE_TYPE_V2_0))
        {
            ERR("WL: Wrong profile\n");
            goto cleanup;
        }

        /* Check whether error messages may be displayed when loading the user profile */
        lError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                               L"System\\CurrentControlSet\\Control\\Windows",
                               0,
                               KEY_QUERY_VALUE,
                               &hKey);
        if (lError == ERROR_SUCCESS)
        {
            DWORD dwValue, dwType, cbData = sizeof(dwValue);
            lError = RegQueryValueExW(hKey, L"NoPopupsOnBoot", NULL,
                                      &dwType, (PBYTE)&dwValue, &cbData);
            if ((lError == ERROR_SUCCESS) && (dwType == REG_DWORD) && (cbData == sizeof(dwValue)))
                bNoPopups = !!dwValue;

            RegCloseKey(hKey);
        }

        /* Load the user profile */
        ZeroMemory(&ProfileInfo, sizeof(ProfileInfo));
        ProfileInfo.dwSize = sizeof(ProfileInfo);
        if (bNoPopups)
            ProfileInfo.dwFlags |= PI_NOUI;
        ProfileInfo.lpUserName = Session->MprNotifyInfo.pszUserName;
        ProfileInfo.lpProfilePath = Session->Profile->pszProfile;
        if (Session->Profile->dwType >= WLX_PROFILE_TYPE_V2_0)
        {
            ProfileInfo.lpDefaultPath = Session->Profile->pszNetworkDefaultUserProfile;
            ProfileInfo.lpServerName = Session->Profile->pszServerName;
            ProfileInfo.lpPolicyPath = Session->Profile->pszPolicy;
        }

        if (!LoadUserProfileW(Session->UserToken, &ProfileInfo))
        {
            ERR("WL: LoadUserProfileW() failed\n");
            goto cleanup;
        }
        Session->hProfileInfo = ProfileInfo.hProfile;
    }

    /* Cache the username and domain */
    Session->UserName = WlStrDup(Session->MprNotifyInfo.pszUserName);
    Session->Domain = WlStrDup(Session->MprNotifyInfo.pszDomain);

    /* Create environment block for the user */
    if (!CreateUserEnvironment(Session))
    {
        WARN("WL: CreateUserEnvironment() failed\n");
        goto cleanup;
    }

    /* Name the session in the user's volatile environment */
    CreateSessionVolatileEnvironment(Session);

    /* Enable per-user settings */
    DisplayStatusMessage(Session, Session->WinlogonDesktop, IDS_APPLYINGYOURPERSONALSETTINGS);
    UpdatePerUserSystemParameters(0, TRUE);

    /* Set default user language */
    if (!SetDefaultLanguage(Session))
    {
        WARN("WL: SetDefaultLanguage() failed\n");
        goto cleanup;
    }

    /* Allow winsta and desktop access for this session */
    if (!AllowAccessOnSession(Session))
    {
        WARN("WL: AllowAccessOnSession() failed to give winsta & desktop access for this session\n");
        goto cleanup;
    }

    CallNotificationDlls(Session, LogonHandler);

    /* The user's remembered network drives are restored by the shell, in the background, with
     * mpr's rules (WNetRestoreConnectionW: a drive remembered with another user name is left for
     * the user, no password being stored). Not here: this connected every remembered drive with
     * the logged-on user's own identity, whatever user it was remembered with, and held up the
     * logon for the connect time of every server that was away */

    /* Start the user shell */
    CallNotificationDlls(Session, StartShellHandler);
    if (!StartUserShell(Session))
    {
        //WCHAR StatusMsg[256];
        WARN("WL: WlxActivateUserShell() failed\n");
        //LoadStringW(hAppInstance, IDS_FAILEDACTIVATEUSERSHELL, StatusMsg, ARRAYSIZE(StatusMsg));
        //MessageBoxW(0, StatusMsg, NULL, MB_ICONERROR);
        goto cleanup;
    }
    CallNotificationDlls(Session, PostShellHandler);

    if (!InitializeScreenSaver(Session))
        WARN("WL: Failed to initialize screen saver\n");

    /* Logon has succeeded. Play sound. */
    PlayLogonSound(Session);

    /* NOTE: The logon timestamp has to be set after calling PlayLogonSound
     * to correctly detect the startup event (first logon) */
    SetLogonTimestamp(Session);
    ret = TRUE;

cleanup:
    if (Session->Profile)
    {
        FreeWlxProfileInfo(Session->Profile);
        LocalFree(Session->Profile);
        Session->Profile = NULL;
    }
    FreeWlxMprInfo(&Session->MprNotifyInfo);
    ZeroMemory(&Session->MprNotifyInfo, sizeof(Session->MprNotifyInfo));

    RemoveStatusMessage(Session);

    if (!ret)
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Session->UserName);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Session->Domain);
        Session->UserName = Session->Domain = NULL;

        if (Session->hProfileInfo)
            UnloadUserProfile(Session->UserToken, Session->hProfileInfo);
        Session->hProfileInfo = NULL;

        /* Restore default system parameters */
        UpdatePerUserSystemParameters(0, FALSE);

        /* The window station and the desktop are no longer this logon's */
        RevokeAccessOnSession(Session);
        SetWindowStationUser(Session->InteractiveWindowStation,
                             &LuidNone, NULL, 0);

        /* The session's named objects are no longer this logon's */
        WlSetSessionNamespaceAccess(Session->UserToken, FALSE);

        /* Switch back to default SYSTEM user */
        CloseHandle(Session->UserToken);
        Session->UserToken = NULL;
        Session->LogonId = LuidNone;
    }
    else // if (ret)
    {
        SwitchDesktop(Session->ApplicationDesktop);
        Session->LogonState = STATE_LOGGED_ON;
    }
    return ret;
}


/* The thread that stops a logoff, until it is known to have ended. For the thread of the SAS window only */
static HANDLE StopThread = NULL;

static
DWORD
WINAPI
StopAskingThread(
    LPVOID Parameter)
{
    HANDLE EarlierThread = Parameter;

    if (EarlierThread)
    {
        WaitForSingleObject(EarlierThread, INFINITE);
        CloseHandle(EarlierThread);
    }
    if (!ExitWindowsEx(EWX_CALLER_WINLOGON | EWX_STOP_ASKING, 0))
        ERR("Unable to stop the logoff, error %lu\n", GetLastError());
    return 0;
}

/*
 * Stops the asking of the programs, and those that refused learn that the session goes on. They can take
 * their time to answer that: not in this thread, which has to see Ctrl+Alt+Del. The next logoff waits until
 * it is done. With bAgain FALSE nothing happens while the last call is still at work.
 */
static
VOID
StopAsking(
    _In_ BOOL bAgain)
{
    HANDLE EarlierThread;

    if (StopThread && WaitForSingleObject(StopThread, 0) == WAIT_OBJECT_0)
    {
        CloseHandle(StopThread);
        StopThread = NULL;
    }
    if (StopThread && !bAgain)
        return;

    EarlierThread = StopThread;
    StopThread = CreateThread(NULL, 0, StopAskingThread, EarlierThread, 0, NULL);
    if (!StopThread)
        StopAskingThread(EarlierThread);
}

static
DWORD
WINAPI
LogoffShutdownThread(
    LPVOID Parameter)
{
    PLOGOFF_SHUTDOWN_DATA LSData = (PLOGOFF_SHUTDOWN_DATA)Parameter;
    HANDLE UserToken = LSData->Session->UserToken;
    DWORD ret = TRUE;
    UINT uFlags;

    /* Else it would stop this logoff */
    if (LSData->StopThread)
        WaitForSingleObject(LSData->StopThread, INFINITE);

    if (UserToken && !ImpersonateLoggedOnUser(UserToken))
    {
        ERR("ImpersonateLoggedOnUser() failed with error %lu\n", GetLastError());
        return FALSE;
    }

    // FIXME: To be really fixed: need to check what needs to be kept and what needs to be removed there.
    //
    // uFlags = EWX_INTERNAL_KILL_USER_APPS | (LSData->Flags & EWX_FLAGS_MASK) |
             // ((LSData->Flags & EWX_ACTION_MASK) == EWX_LOGOFF ? EWX_CALLER_WINLOGON_LOGOFF : 0);

    /* The windows are told ENDSESSION_LOGOFF for a logoff, not for the logoff that begins a shutdown */
    uFlags = EWX_CALLER_WINLOGON | (LSData->Flags & 0x0F) |
             (LSData->UserLogoff ? EWX_CALLER_WINLOGON_LOGOFF : 0);

    TRACE("In LogoffShutdownThread with uFlags == 0x%x; exit_in_progress == %s\n",
        uFlags, ExitReactOSInProgress ? "TRUE" : "FALSE");

    ExitReactOSInProgress = TRUE;

    /* Close processes of the interactive user */
    if (!ExitWindowsEx(uFlags, 0))
    {
        LSData->Cancelled = (GetLastError() == ERROR_OPERATION_ABORTED);
        ERR("Unable to kill user apps, error %lu\n", GetLastError());
        ret = FALSE;
    }

    if (UserToken)
        RevertToSelf();

    return ret;
}

/* The messages of the SAS window that wait until the asking is over */
typedef struct _KEPT_MESSAGES
{
    UINT Count;
    MSG Messages[16];
} KEPT_MESSAGES, *PKEPT_MESSAGES;

/*
 * Takes the pending hotkeys and SAS notifications and tells whether Ctrl+Alt+Del was among them.
 * All others are kept: to act on them now would start a screen saver, or lock the workstation,
 * in the middle of the logoff.
 */
static
BOOL
TakeCtrlAltDel(
    _In_ PWLSESSION Session,
    _Inout_ PKEPT_MESSAGES Kept)
{
    MSG Msg;
    BOOL bFound = FALSE;
    UINT i;

    /* One range for both messages: a second call would clear the wake bit of a hotkey that came in between */
    C_ASSERT(WM_HOTKEY < WLX_WM_SAS);
    while (PeekMessageW(&Msg, Session->SASWindow, WM_HOTKEY, WLX_WM_SAS, PM_REMOVE))
    {
        if ((Msg.message == WLX_WM_SAS && Msg.wParam == WLX_SAS_TYPE_CTRL_ALT_DEL) ||
            (Msg.message == WM_HOTKEY && Msg.wParam == IDHK_CTRL_ALT_DEL && Session->Gina.UseCtrlAltDelete))
        {
            bFound = TRUE;
            continue;
        }

        /* Once is enough for each of them */
        for (i = 0; i < Kept->Count; i++)
        {
            if (Kept->Messages[i].message == Msg.message && Kept->Messages[i].wParam == Msg.wParam)
                break;
        }
        if (i < Kept->Count)
            continue;
        if (Kept->Count == ARRAYSIZE(Kept->Messages))
        {
            ERR("Dropped message 0x%x (%Iu)\n", Msg.message, Msg.wParam);
            continue;
        }
        Kept->Messages[Kept->Count++] = Msg;
    }
    return bFound;
}

static
VOID
RepostKeptMessages(
    _In_ PWLSESSION Session,
    _In_ PKEPT_MESSAGES Kept)
{
    UINT i;

    for (i = 0; i < Kept->Count; i++)
        PostMessageW(Session->SASWindow, Kept->Messages[i].message, Kept->Messages[i].wParam, Kept->Messages[i].lParam);
}

/* The user is back: as after the end of a screen saver, one that was due in the meantime does not start */
static
VOID
UserIsBack(
    _In_ PWLSESSION Session)
{
    Session->LastScreenSaverEnd = GetTickCount();
    Session->bScreenSaverRan = TRUE;
}

/*
 * The programs of the user are asked on the desktop of the user, and each of them can take its time and
 * show what it likes there. Ctrl+Alt+Del leads to the Winlogon desktop at any time: here it also stops the
 * logoff, and the Logged-On SAS dialog follows. When the programs have all been ended by then, the logoff
 * goes on. Returns whether Ctrl+Alt+Del was pressed.
 */
static
BOOL
WaitForAskingThread(
    _In_ PWLSESSION Session,
    _In_ HANDLE hThread)
{
    KEPT_MESSAGES Kept;
    BOOL bCtrlAltDel = FALSE;
    DWORD dwWait;

    Kept.Count = 0;

    do
    {
        if (TakeCtrlAltDel(Session, &Kept) && !bCtrlAltDel)
        {
            bCtrlAltDel = TRUE;
            SwitchDesktop(Session->WinlogonDesktop);
        }

        /* Again and again: the thread may only be about to start asking */
        if (bCtrlAltDel)
            StopAsking(FALSE);

        dwWait = MsgWaitForMultipleObjects(1, &hThread, FALSE, bCtrlAltDel ? 250 : INFINITE,
                                           QS_HOTKEY | QS_POSTMESSAGE);
    } while (dwWait == WAIT_OBJECT_0 + 1 || dwWait == WAIT_TIMEOUT);

    if (dwWait != WAIT_OBJECT_0)
        WaitForSingleObject(hThread, INFINITE);

    if (bCtrlAltDel)
    {
        UserIsBack(Session);
        PostMessageW(Session->SASWindow, WLX_WM_SAS, WLX_SAS_TYPE_CTRL_ALT_DEL, 0);
    }
    RepostKeptMessages(Session, &Kept);
    return bCtrlAltDel;
}

typedef struct _HOLDUP_CONTEXT
{
    KEPT_MESSAGES Kept;
    BOOL bLogoff;       /* The screen is that of a logoff */
    BOOL bShutdown;     /* It ends for a shutdown */
} HOLDUP_CONTEXT, *PHOLDUP_CONTEXT;

/*
 * PHOLDUP_INTERRUPTED: Ctrl+Alt+Del, or a forced InitiateSystemShutdown(Ex) during a logoff. That shutdown
 * does not wait for the answer. Its message is the next one for the SAS window.
 */
static
BOOL
IsHoldUpInterrupted(
    _In_ PWLSESSION Session,
    _Inout_ PVOID Parameter)
{
    PHOLDUP_CONTEXT Context = Parameter;

    if (TakeCtrlAltDel(Session, &Context->Kept))
        return TRUE;

    Context->bShutdown = Context->bLogoff && CarryOutSystemShutdown();
    return Context->bShutdown;
}

/*
 * A program has refused. Shows on the Winlogon desktop which programs are open, and returns whether they are
 * to be ended. If not, the user is back on the own desktop, or at the Logged-On SAS dialog after Ctrl+Alt+Del.
 * When a shutdown takes the place of the logoff, the Winlogon desktop stays until that is carried out.
 * The programs that refused wait until the logoff is stopped or forced.
 */
static
BOOL
AskToEndPrograms(
    _In_ PWLSESSION Session,
    _In_ DWORD wlxAction)
{
    HOLDUP_CONTEXT Context;
    INT Answer;

    Context.Kept.Count = 0;
    Context.bLogoff = WLX_LOGGINGOFF(wlxAction);
    Context.bShutdown = FALSE;
    SwitchDesktop(Session->WinlogonDesktop);
    LogoffScreenShown(Context.bLogoff);
    Answer = AskAboutHoldUp(Session, wlxAction, IsHoldUpInterrupted, &Context);
    LogoffScreenShown(FALSE);

    if (Answer == HOLDUP_INTERRUPTED && !Context.bShutdown)
        PostMessageW(Session->SASWindow, WLX_WM_SAS, WLX_SAS_TYPE_CTRL_ALT_DEL, 0);
    else if (Answer != HOLDUP_END && !Context.bShutdown)
        SwitchDesktop(Session->ApplicationDesktop);
    Session->bShutdownEndedLogoff = Context.bShutdown;
    if (Answer != HOLDUP_TIMEOUT)
        UserIsBack(Session);
    RepostKeptMessages(Session, &Context.Kept);
    return Answer == HOLDUP_END;
}

static
NTSTATUS
RunLogoffShutdownThread(
    _In_ PWLSESSION Session,
    _In_opt_ PSECURITY_ATTRIBUTES psa,
    _In_ DWORD wlxAction,
    _In_ BOOL bUserLogoff)
{
    PCSTR pDescName;
    PLOGOFF_SHUTDOWN_DATA LSData;
    HANDLE hThread;
    DWORD dwExitCode;
    BOOL bCtrlAltDel = FALSE;
    BOOL bCancelled;

    /* Validate the action */
    if (WLX_LOGGINGOFF(wlxAction))
    {
        pDescName = "Logoff";
    }
    else if (WLX_SHUTTINGDOWN(wlxAction))
    {
        pDescName = "Shutdown";
    }
    else
    {
        ASSERT(FALSE);
        return STATUS_INVALID_PARAMETER;
    }

    /* Prepare data for the logoff/shutdown thread */
    LSData = HeapAlloc(GetProcessHeap(), 0, sizeof(*LSData));
    if (!LSData)
    {
        ERR("Failed to allocate %s thread data\n", pDescName);
        return STATUS_NO_MEMORY;
    }

    /* Set the flags accordingly */
    if (WLX_LOGGINGOFF(wlxAction))
    {
        LSData->Flags = EWX_LOGOFF;
        if (wlxAction == WLX_SAS_ACTION_FORCE_LOGOFF)
            LSData->Flags |= EWX_FORCE;
    }
    else // if (WLX_SHUTTINGDOWN(wlxAction))
    {
        /* Because we are shutting down the OS, force processes termination too */
        LSData->Flags = EWX_SHUTDOWN | EWX_FORCE;
        if (wlxAction == WLX_SAS_ACTION_SHUTDOWN_POWER_OFF)
            LSData->Flags |= EWX_POWEROFF;
        else if (wlxAction == WLX_SAS_ACTION_SHUTDOWN_REBOOT)
            LSData->Flags |= EWX_REBOOT;
    }

    LSData->Session = Session;
    LSData->UserLogoff = bUserLogoff;
    LSData->StopThread = NULL;
    if (StopThread &&
        !DuplicateHandle(GetCurrentProcess(), StopThread, GetCurrentProcess(), &LSData->StopThread, SYNCHRONIZE, FALSE, 0))
    {
        ERR("Unable to wait for the end of the last logoff, error %lu\n", GetLastError());
        LSData->StopThread = NULL;
    }
    LSData->Cancelled = FALSE;

    /* Run the logoff/shutdown thread */
    hThread = CreateThread(psa, 0, LogoffShutdownThread, LSData, 0, NULL);
    if (!hThread)
    {
        ERR("Unable to create %s thread, error %lu\n", pDescName, GetLastError());
        if (LSData->StopThread)
            CloseHandle(LSData->StopThread);
        HeapFree(GetProcessHeap(), 0, LSData);
        return STATUS_UNSUCCESSFUL;
    }
    if (!(LSData->Flags & EWX_FORCE) && Session->LogonState == STATE_LOGGED_ON)
        bCtrlAltDel = WaitForAskingThread(Session, hThread);
    else
        WaitForSingleObject(hThread, INFINITE);
    if (LSData->StopThread)
        CloseHandle(LSData->StopThread);
    bCancelled = LSData->Cancelled;
    HeapFree(GetProcessHeap(), 0, LSData);
    if (!GetExitCodeThread(hThread, &dwExitCode))
    {
        ERR("Unable to get %s thread exit code (error %lu)\n", pDescName, GetLastError());
        CloseHandle(hThread);
        return STATUS_UNSUCCESSFUL;
    }
    CloseHandle(hThread);
    if (dwExitCode == 0)
    {
        ERR("%s thread returned failure\n", pDescName);
        /* After Ctrl+Alt+Del the user has chosen already */
        return (bCancelled && !bCtrlAltDel) ? STATUS_CANCELLED : STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

static
DWORD
WINAPI
KillComProcesses(
    LPVOID Parameter)
{
    HANDLE UserToken = (HANDLE)Parameter;
    DWORD ret = TRUE;

    TRACE("In KillComProcesses\n");

    if (UserToken && !ImpersonateLoggedOnUser(UserToken))
    {
        ERR("ImpersonateLoggedOnUser() failed with error %lu\n", GetLastError());
        return FALSE;
    }

    /* Attempt to kill remaining processes. No notifications needed. */
    if (!ExitWindowsEx(EWX_CALLER_WINLOGON | EWX_NONOTIFY | EWX_FORCE | EWX_LOGOFF, 0))
    {
        ERR("Unable to kill COM apps, error %lu\n", GetLastError());
        ret = FALSE;
    }

    if (UserToken)
        RevertToSelf();

    return ret;
}

/* The most rounds and the longest time that a logoff spends on processes that keep coming or do not go */
#define END_PROCESSES_MAX_ROUNDS    20
#define END_PROCESSES_MAX_WAIT      5000

/**
 * @brief
 * Whether the machine stops when this process is ended, as csrss and winlogon are.
 * A process that cannot be asked counts as one.
 */
static
BOOL
IsCriticalProcess(
    _In_ HANDLE ProcessHandle)
{
    ULONG BreakOnTermination;
    NTSTATUS Status;

    Status = NtQueryInformationProcess(ProcessHandle,
                                       ProcessBreakOnTermination,
                                       &BreakOnTermination,
                                       sizeof(BreakOnTermination),
                                       NULL);
    return !NT_SUCCESS(Status) || BreakOnTermination;
}

static
PSYSTEM_PROCESS_INFORMATION
QueryProcessList(VOID)
{
    PSYSTEM_PROCESS_INFORMATION List;
    ULONG Size = 0x10000, Needed;
    NTSTATUS Status;

    for (;;)
    {
        List = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
        if (!List)
            return NULL;

        Status = NtQuerySystemInformation(SystemProcessInformation, List, Size, &Needed);
        if (NT_SUCCESS(Status))
            return List;

        RtlFreeHeap(RtlGetProcessHeap(), 0, List);
        if (Status != STATUS_INFO_LENGTH_MISMATCH || Size >= 0x4000000)
        {
            ERR("Cannot list the processes, Status 0x%08lx\n", Status);
            return NULL;
        }
        Size *= 2;
    }
}

/**
 * @brief
 * Ends what is left of the session's programs once the logoff was carried out: programs that csrss
 * does not know, whose logon it could not read, or that were started meanwhile, whatever account they
 * run under, the system included. What stays is this process, the csrss of the session, which is critical
 * only for the console session, and processes that the machine cannot do without. Other sessions are not
 * touched.
 */
static
VOID
EndSessionProcesses(VOID)
{
    PSYSTEM_PROCESS_INFORMATION List, Process;
    HANDLE Handles[MAXIMUM_WAIT_OBJECTS];
    DWORD Start = GetTickCount(), Elapsed;
    ULONG Round, Count, i;
    BOOLEAN DebugWasEnabled = FALSE;
    NTSTATUS PrivilegeStatus, Status;

    /* No user logs on to the session of the services: whatever account a program has there, it is a service */
    if (WlSessionId == 0)
        return;

    /* A program may have denied the system the access to its process */
    PrivilegeStatus = RtlAdjustPrivilege(SE_DEBUG_PRIVILEGE, TRUE, FALSE, &DebugWasEnabled);

    for (Round = 0; Round < END_PROCESSES_MAX_ROUNDS; Round++)
    {
        List = QueryProcessList();
        if (!List)
            break;

        Count = 0;
        for (Process = List;
             Count < RTL_NUMBER_OF(Handles);
             Process = (PSYSTEM_PROCESS_INFORMATION)((PUCHAR)Process + Process->NextEntryOffset))
        {
            /* The idle process and processes that have ended but are still referenced have nothing to end */
            if (Process->SessionId == WlSessionId &&
                Process->UniqueProcessId != NULL &&
                HandleToUlong(Process->UniqueProcessId) != GetCurrentProcessId() &&
                Process->UniqueProcessId != CsrGetProcessId() &&
                Process->NumberOfThreads != 0)
            {
                HANDLE ProcessHandle = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE,
                                                   FALSE,
                                                   HandleToUlong(Process->UniqueProcessId));

                if (!ProcessHandle)
                {
                    WARN("Cannot open process %p (%wZ), left in the session (error code %lu)\n",
                         Process->UniqueProcessId, &Process->ImageName, GetLastError());
                }
                else
                {
                    if (WaitForSingleObject(ProcessHandle, 0) == WAIT_OBJECT_0 ||
                        IsCriticalProcess(ProcessHandle))
                    {
                        CloseHandle(ProcessHandle);
                    }
                    else
                    {
                        WARN("Ending process %p (%wZ), still in the session\n",
                             Process->UniqueProcessId, &Process->ImageName);
                        Status = NtTerminateProcess(ProcessHandle, DBG_TERMINATE_PROCESS);
                        if (!NT_SUCCESS(Status))
                            ERR("Cannot end process %p, Status 0x%08lx\n", Process->UniqueProcessId, Status);
                        Handles[Count++] = ProcessHandle;
                    }
                }
            }

            if (Process->NextEntryOffset == 0)
                break;
        }
        RtlFreeHeap(RtlGetProcessHeap(), 0, List);

        if (Count == 0)
            break;

        Elapsed = GetTickCount() - Start;
        WaitForMultipleObjects(Count,
                               Handles,
                               TRUE,
                               Elapsed < END_PROCESSES_MAX_WAIT ? END_PROCESSES_MAX_WAIT - Elapsed : 0);
        for (i = 0; i < Count; i++)
            CloseHandle(Handles[i]);

        if (GetTickCount() - Start >= END_PROCESSES_MAX_WAIT)
        {
            ERR("Processes of the session are left after the logoff\n");
            break;
        }
    }

    if (NT_SUCCESS(PrivilegeStatus) && !DebugWasEnabled)
        RtlAdjustPrivilege(SE_DEBUG_PRIVILEGE, FALSE, FALSE, &DebugWasEnabled);
}


static
NTSTATUS
CreateLogoffSecurityAttributes(
    OUT PSECURITY_ATTRIBUTES* ppsa)
{
    /* The following code is not working yet and messy */
    /* Still, it gives some ideas about data types and functions involved and */
    /* required to set up a SECURITY_DESCRIPTOR for a SECURITY_ATTRIBUTES */
    /* instance for a thread, to allow that  thread to ImpersonateLoggedOnUser(). */
    /* Specifically THREAD_SET_THREAD_TOKEN is required. */
    PSECURITY_DESCRIPTOR SecurityDescriptor = NULL;
    PSECURITY_ATTRIBUTES psa = 0;
    BYTE* pMem;
    PACL pACL;
    EXPLICIT_ACCESS Access;
    PSID pEveryoneSID = NULL;
    static SID_IDENTIFIER_AUTHORITY WorldAuthority = { SECURITY_WORLD_SID_AUTHORITY };

    *ppsa = NULL;

    // Let's first try to enumerate what kind of data we need for this to ever work:
    // 1.  The Winlogon SID, to be able to give it THREAD_SET_THREAD_TOKEN.
    // 2.  The users SID (the user trying to logoff, or rather shut down the system).
    // 3.  At least two EXPLICIT_ACCESS instances:
    // 3.1 One for Winlogon itself, giving it the rights
    //     required to THREAD_SET_THREAD_TOKEN (as it's needed to successfully call
    //     ImpersonateLoggedOnUser).
    // 3.2 One for the user, to allow *that* thread to perform its work.
    // 4.  An ACL to hold the these EXPLICIT_ACCESS ACE's.
    // 5.  A SECURITY_DESCRIPTOR to hold the ACL, and finally.
    // 6.  A SECURITY_ATTRIBUTES instance to pull all of this required stuff
    //     together, to hand it to CreateThread.
    //
    // However, it seems struct LOGOFF_SHUTDOWN_DATA doesn't contain
    // these required SID's, why they'd have to be added.
    // The Winlogon's own SID should probably only be created once,
    // while the user's SID obviously must be created for each new user.
    // Might as well store it when the user logs on?

    if(!AllocateAndInitializeSid(&WorldAuthority,
                                 1,
                                 SECURITY_WORLD_RID,
                                 0, 0, 0, 0, 0, 0, 0,
                                 &pEveryoneSID))
    {
        ERR("Failed to initialize security descriptor for logoff thread!\n");
        return STATUS_UNSUCCESSFUL;
    }

    /* set up the required security attributes to be able to shut down */
    /* To save space and time, allocate a single block of memory holding */
    /* both SECURITY_ATTRIBUTES and SECURITY_DESCRIPTOR */
    pMem = HeapAlloc(GetProcessHeap(),
                     0,
                     sizeof(SECURITY_ATTRIBUTES) +
                     SECURITY_DESCRIPTOR_MIN_LENGTH +
                     sizeof(ACL));
    if (!pMem)
    {
        ERR("Failed to allocate memory for logoff security descriptor!\n");
        return STATUS_NO_MEMORY;
    }

    /* Note that the security descriptor needs to be in _absolute_ format, */
    /* meaning its members must be pointers to other structures, rather */
    /* than the relative format using offsets */
    psa = (PSECURITY_ATTRIBUTES)pMem;
    SecurityDescriptor = (PSECURITY_DESCRIPTOR)(pMem + sizeof(SECURITY_ATTRIBUTES));
    pACL = (PACL)(((PBYTE)SecurityDescriptor) + SECURITY_DESCRIPTOR_MIN_LENGTH);

    // Initialize an EXPLICIT_ACCESS structure for an ACE.
    // The ACE will allow this thread to log off (and shut down the system, currently).
    ZeroMemory(&Access, sizeof(Access));
    Access.grfAccessPermissions = THREAD_SET_THREAD_TOKEN;
    Access.grfAccessMode = SET_ACCESS; // GRANT_ACCESS?
    Access.grfInheritance = NO_INHERITANCE;
    Access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    Access.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    Access.Trustee.ptstrName = pEveryoneSID;

    if (SetEntriesInAcl(1, &Access, NULL, &pACL) != ERROR_SUCCESS)
    {
        ERR("Failed to set Access Rights for logoff thread. Logging out will most likely fail.\n");

        HeapFree(GetProcessHeap(), 0, pMem);
        return STATUS_UNSUCCESSFUL;
    }

    if (!InitializeSecurityDescriptor(SecurityDescriptor, SECURITY_DESCRIPTOR_REVISION))
    {
        ERR("Failed to initialize security descriptor for logoff thread!\n");
        HeapFree(GetProcessHeap(), 0, pMem);
        return STATUS_UNSUCCESSFUL;
    }

    if (!SetSecurityDescriptorDacl(SecurityDescriptor,
                                   TRUE,     // bDaclPresent flag
                                   pACL,
                                   FALSE))   // not a default DACL
    {
        ERR("SetSecurityDescriptorDacl Error %lu\n", GetLastError());
        HeapFree(GetProcessHeap(), 0, pMem);
        return STATUS_UNSUCCESSFUL;
    }

    psa->nLength = sizeof(SECURITY_ATTRIBUTES);
    psa->lpSecurityDescriptor = SecurityDescriptor;
    psa->bInheritHandle = FALSE;

    *ppsa = psa;

    return STATUS_SUCCESS;
}

static
VOID
DestroyLogoffSecurityAttributes(
    IN PSECURITY_ATTRIBUTES psa)
{
    if (psa)
    {
        HeapFree(GetProcessHeap(), 0, psa);
    }
}


static
NTSTATUS
HandleLogoff(
    _Inout_ PWLSESSION Session,
    _In_ DWORD wlxAction)
{
    PSECURITY_ATTRIBUTES psa;
    HANDLE hThread;
    NTSTATUS Status;

    Status = CreateLogoffSecurityAttributes(&psa);
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to create Logoff security descriptor. Status 0x%08lx\n", Status);
        return Status;
    }

    /* Run the Logoff thread. Log off as well if we are
     * invoked as part of a shutdown operation. */
    Status = RunLogoffShutdownThread(Session, psa,
                                     WLX_LOGGINGOFF(wlxAction)
                                        ? wlxAction
                                        : (Session->ForceLogoff
                                            ? WLX_SAS_ACTION_FORCE_LOGOFF
                                            : WLX_SAS_ACTION_LOGOFF),
                                     WLX_LOGGINGOFF(wlxAction));

    /*
     * The user can end the programs that refused, and all others with them. Not when the
     * workstation is locked: whoever sits there may not see the programs, nor end them.
     */
    if (Status == STATUS_CANCELLED &&
        Session->LogonState == STATE_LOGGED_ON &&
        AskToEndPrograms(Session, wlxAction))
    {
        Status = RunLogoffShutdownThread(Session, psa, WLX_SAS_ACTION_FORCE_LOGOFF, WLX_LOGGINGOFF(wlxAction));
    }
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to start the Logoff thread, Status 0x%08lx\n", Status);
        /* The programs that refused learn now that the session goes on */
        StopAsking(TRUE);
        DestroyLogoffSecurityAttributes(psa);
        return Status;
    }

    /* Invoke Logoff notifications on the application desktop */
    SwitchDesktop(Session->ApplicationDesktop);
    DisplayStatusMessage(Session, Session->ApplicationDesktop, IDS_LOGGINGOFF);
    CallNotificationDlls(Session, LogoffHandler);
    RemoveStatusMessage(Session);

    /* The remaining Logoff steps run on the Winlogon desktop */
    SwitchDesktop(Session->WinlogonDesktop);

    PlayLogoffShutdownSound(Session, WLX_SHUTTINGDOWN(wlxAction));

    /* Close all user network connections */
    DisplayStatusMessage(Session, Session->WinlogonDesktop, IDS_CLOSINGNETWORKCONNECTIONS);
    CloseAllConnections(Session);
    // TODO: Do any other user-specific network-related cleaning:
    // user-added NetAPI message aliases; user cached credentials (remote login)...

    SetWindowStationUser(Session->InteractiveWindowStation,
                         &LuidNone, NULL, 0);

    /* The screen saver thread impersonates the user: end it before the token and profile go */
    TerminateScreenSaverThread(Session);

    /* Kill remaining COM processes that may have been started by logoff scripts */
    hThread = CreateThread(psa, 0, KillComProcesses, (PVOID)Session->UserToken, 0, NULL);
    if (hThread)
    {
        WaitForSingleObject(hThread, INFINITE);
        CloseHandle(hThread);
    }

    /* We're done with the SECURITY_DESCRIPTOR */
    DestroyLogoffSecurityAttributes(psa);

    /* Nothing of the session may stay for the next user, nor hold a profile */
    EndSessionProcesses();

    DisplayStatusMessage(Session, Session->WinlogonDesktop, IDS_SAVEYOURSETTINGS);

    RtlFreeHeap(RtlGetProcessHeap(), 0, Session->UserName);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Session->Domain);
    Session->UserName = Session->Domain = NULL;

    if (Session->hProfileInfo)
        UnloadUserProfile(Session->UserToken, Session->hProfileInfo);
    Session->hProfileInfo = NULL;

    /* Restore default system parameters */
    UpdatePerUserSystemParameters(0, FALSE);

    /* The window station and the desktop are no longer this logon's */
    RevokeAccessOnSession(Session);

    /* The session's named objects are no longer this logon's */
    WlSetSessionNamespaceAccess(Session->UserToken, FALSE);

    /* Switch back to default SYSTEM user */
    CloseHandle(Session->UserToken);
    Session->UserToken = NULL;
    Session->LogonId = LuidNone;

    Session->LogonState = STATE_LOGGED_OFF;

    return STATUS_SUCCESS;
}

static
INT_PTR
CALLBACK
ShutdownComputerWindowProc(
    IN HWND hwndDlg,
    IN UINT uMsg,
    IN WPARAM wParam,
    IN LPARAM lParam)
{
    UNREFERENCED_PARAMETER(lParam);

    switch (uMsg)
    {
        case WM_COMMAND:
        {
            switch (LOWORD(wParam))
            {
                case IDC_BTNSHTDOWNCOMPUTER:
                    EndDialog(hwndDlg, IDC_BTNSHTDOWNCOMPUTER);
                    return TRUE;
            }
            break;
        }
        case WM_INITDIALOG:
        {
            /* Remove the Close menu item */
            DeleteMenu(GetSystemMenu(hwndDlg, FALSE), SC_CLOSE, MF_BYCOMMAND);
            return TRUE;
        }
    }
    return FALSE;
}

static
VOID
UninitializeSAS(
    IN OUT PWLSESSION Session)
{
    if (Session->SASWindow)
    {
        DestroyWindow(Session->SASWindow);
        Session->SASWindow = NULL;
    }
    if (Session->hEndOfScreenSaverThread)
        SetEvent(Session->hEndOfScreenSaverThread);
    UnregisterClassW(WINLOGON_SAS_CLASS, hAppInstance);
}

NTSTATUS
HandleShutdown(
    IN OUT PWLSESSION Session,
    IN DWORD wlxAction)
{
    NTSTATUS Status;
    UINT uMsgId;
    BOOLEAN Old;

    /* Display the appropriate shutdown or reboot message */
    if (wlxAction == WLX_SAS_ACTION_SHUTDOWN_REBOOT)
        uMsgId = IDS_REACTOSISRESTARTING;
    else
        uMsgId = IDS_REACTOSISSHUTTINGDOWN;

    // SwitchDesktop(Session->WinlogonDesktop);
    DisplayStatusMessage(Session, Session->WinlogonDesktop, uMsgId);

    /* Invoke Shutdown notifications and notify GINA */
    CallNotificationDlls(Session, ShutdownHandler);
    Session->Gina.Functions.WlxShutdown(Session->Gina.Context, wlxAction);

    /* Run the shutdown thread. *IGNORE* all failures as we want to force shutting down! */
    Status = RunLogoffShutdownThread(Session, NULL, wlxAction, FALSE);
    if (!NT_SUCCESS(Status))
        ERR("Failed to start the Shutdown thread, Status 0x%08lx\n", Status);

    /* Show again the shutdown message */
    // SwitchDesktop(Session->WinlogonDesktop); // Re-enable if you notice the desktop may have switched to something else.
    DisplayStatusMessage(Session, Session->WinlogonDesktop, uMsgId);

    /* Session 0's processes and services are ended by session 0's Winlogon */
    WlShutdownSession0();

    /* Destroy SAS window */
    UninitializeSAS(Session);

    /* Now we can shut down NT */
    ERR("Shutting down NT...\n");
    RtlAdjustPrivilege(SE_SHUTDOWN_PRIVILEGE, TRUE, FALSE, &Old);
    if (wlxAction == WLX_SAS_ACTION_SHUTDOWN_REBOOT)
    {
        NtShutdownSystem(ShutdownReboot);
    }
    else
    {
        if (FALSE)
        {
            /* FIXME - only show this dialog if it's a shutdown and the computer doesn't support APM */
            DialogBox(hAppInstance, MAKEINTRESOURCE(IDD_SHUTDOWNCOMPUTER),
                      GetDesktopWindow(), ShutdownComputerWindowProc);
        }
        if (wlxAction == WLX_SAS_ACTION_SHUTDOWN_POWER_OFF)
            NtShutdownSystem(ShutdownPowerOff);
        else // if (wlxAction == WLX_SAS_ACTION_SHUTDOWN)
            NtShutdownSystem(ShutdownNoReboot);
    }
    RtlAdjustPrivilege(SE_SHUTDOWN_PRIVILEGE, Old, FALSE, &Old);
    return STATUS_SUCCESS;
}

static
VOID
DoGenericAction(
    IN OUT PWLSESSION Session,
    IN DWORD wlxAction)
{
    switch (wlxAction)
    {
        case WLX_SAS_ACTION_LOGON: /* 0x01 */
            if (Session->LogonState == STATE_LOGGED_OFF_SAS)
            {
                if (!HandleLogon(Session))
                {
                    Session->LogonState = STATE_LOGGED_OFF;
                    Session->Gina.Functions.WlxDisplaySASNotice(Session->Gina.Context);
                }
            }
            break;
        case WLX_SAS_ACTION_PWD_CHANGED: /* 0x06 */
            /* The password was changed from the Logged-On SAS dialog: back to the application desktop, logged on */
            if (Session->LogonState == STATE_LOGGED_ON_SAS)
            {
                SwitchDesktop(Session->ApplicationDesktop);
                Session->LogonState = STATE_LOGGED_ON;
            }
            break;
        case WLX_SAS_ACTION_NONE: /* 0x02 */
            if (Session->LogonState == STATE_LOGGED_OFF_SAS)
            {
                Session->LogonState = STATE_LOGGED_OFF;
                Session->Gina.Functions.WlxDisplaySASNotice(Session->Gina.Context);
            }
            else if (Session->LogonState == STATE_LOGGED_ON_SAS)
            {
                Session->LogonState = STATE_LOGGED_ON;
            }
            else if (Session->LogonState == STATE_LOCKED_SAS)
            {
                Session->LogonState = STATE_LOCKED;
                Session->Gina.Functions.WlxDisplayLockedNotice(Session->Gina.Context);
            }
            break;
        case WLX_SAS_ACTION_LOCK_WKSTA: /* 0x03 */
            if ((Session->LogonState == STATE_LOGGED_ON) ||
                (Session->LogonState == STATE_LOGGED_ON_SAS))
            {
                if (Session->Gina.Functions.WlxIsLockOk(Session->Gina.Context))
                {
                    Session->LogonState = STATE_LOCKED;
                    SwitchDesktop(Session->WinlogonDesktop);
                    /* We may be on the Logged-On SAS dialog, in which case
                     * we need to close it if the lock action came via Win-L */
                    CloseAllDialogWindows();
                    CallNotificationDlls(Session, LockHandler);
                    Session->Gina.Functions.WlxDisplayLockedNotice(Session->Gina.Context);
                }
            }
            break;
        case WLX_SAS_ACTION_LOGOFF: /* 0x04 */
        case WLX_SAS_ACTION_SHUTDOWN: /* 0x05 */
        case WLX_SAS_ACTION_FORCE_LOGOFF: /* 0x09 */
        case WLX_SAS_ACTION_SHUTDOWN_POWER_OFF: /* 0x0a */
        case WLX_SAS_ACTION_SHUTDOWN_REBOOT: /* 0x0b */
            if ((Session->LogonState != STATE_INIT) &&
                (Session->LogonState != STATE_LOGGED_OFF) &&
                (Session->LogonState != STATE_LOGGED_OFF_SAS) &&
                (Session->LogonState != STATE_SHUT_DOWN))
            {
                ASSERT((Session->LogonState == STATE_LOGGED_ON) ||
                       (Session->LogonState == STATE_LOGGED_ON_SAS) ||
                       (Session->LogonState == STATE_LOCKED) ||
                       (Session->LogonState == STATE_LOCKED_SAS));

                if (!Session->Gina.Functions.WlxIsLogoffOk(Session->Gina.Context))
                    break;
                if (!NT_SUCCESS(HandleLogoff(Session, wlxAction)))
                {
                    RemoveStatusMessage(Session);
                    break;
                }
                Session->Gina.Functions.WlxLogoff(Session->Gina.Context);
            }
            if (WLX_SHUTTINGDOWN(wlxAction))
            {
                if (!NT_SUCCESS(HandleShutdown(Session, wlxAction)))
                {
                    RemoveStatusMessage(Session);
                    Session->LogonState = STATE_LOGGED_OFF;
                    Session->Gina.Functions.WlxDisplaySASNotice(Session->Gina.Context);
                }
            }
            else
            {
                RemoveStatusMessage(Session);
                Session->LogonState = STATE_LOGGED_OFF;
                Session->Gina.Functions.WlxDisplaySASNotice(Session->Gina.Context);
            }
            break;
        case WLX_SAS_ACTION_TASKLIST: /* 0x07 */
            if ((Session->LogonState == STATE_LOGGED_ON) ||
                (Session->LogonState == STATE_LOGGED_ON_SAS))
            {
                /* Start a Task-Manager instance on the application desktop.
                 * If the user pressed Ctrl-Shift-Esc while being on the
                 * Logged-On SAS dialog (on the Winlogon desktop), stay there. */
                StartTaskManager(Session);
            }
            break;
        case WLX_SAS_ACTION_UNLOCK_WKSTA: /* 0x08 */
            if ((Session->LogonState == STATE_LOCKED) ||
                (Session->LogonState == STATE_LOCKED_SAS))
            {
                CallNotificationDlls(Session, UnlockHandler);
                SwitchDesktop(Session->ApplicationDesktop);
                Session->LogonState = STATE_LOGGED_ON;
            }
            break;
        default:
            WARN("Unknown SAS action 0x%lx\n", wlxAction);
    }
}

static
VOID
DispatchSAS(
    IN OUT PWLSESSION Session,
    IN DWORD dwSasType)
{
    DWORD wlxAction = WLX_SAS_ACTION_NONE;
    PSID LogonSid = NULL; /* FIXME */
    BOOL bSecure = TRUE;

    switch (dwSasType)
    {
        case WLX_SAS_TYPE_CTRL_ALT_DEL:
            switch (Session->LogonState)
            {
                case STATE_INIT:
                    Session->LogonState = STATE_LOGGED_OFF;
                    Session->Gina.Functions.WlxDisplaySASNotice(Session->Gina.Context);
                    return;

                case STATE_LOGGED_OFF:
                    Session->LogonState = STATE_LOGGED_OFF_SAS;

                    CloseAllDialogWindows();

                    Session->Options = 0;

                    wlxAction = (DWORD)Session->Gina.Functions.WlxLoggedOutSAS(
                        Session->Gina.Context,
                        Session->SASAction,
                        &Session->LogonId,
                        LogonSid,
                        &Session->Options,
                        &Session->UserToken,
                        &Session->MprNotifyInfo,
                        (PVOID*)&Session->Profile);
                    break;

                case STATE_LOGGED_OFF_SAS:
                    /* Ignore SAS if we are already in an SAS state */
                    return;

                case STATE_LOGGED_ON:
                    Session->LogonState = STATE_LOGGED_ON_SAS;
                    SwitchDesktop(Session->WinlogonDesktop);
                    wlxAction = (DWORD)Session->Gina.Functions.WlxLoggedOnSAS(Session->Gina.Context, dwSasType, NULL);
                    if ((wlxAction == WLX_SAS_ACTION_NONE) ||
                        (wlxAction == WLX_SAS_ACTION_PWD_CHANGED) ||
                        (wlxAction == WLX_SAS_ACTION_TASKLIST) ||
                        WLX_LOGGINGOFF(wlxAction) ||
                        WLX_SHUTTINGDOWN(wlxAction))
                    {
                        /*
                         * If the user canceled (WLX_SAS_ACTION_NONE) the
                         * Logged-On SAS dialog, changed the password
                         * (WLX_SAS_ACTION_PWD_CHANGED: nothing else to do),
                         * or clicked on the Task-Manager
                         * button (WLX_SAS_ACTION_TASKLIST), switch back to
                         * the application desktop and return to log-on state.
                         * In the latter case, the Task-Manager is launched
                         * by DoGenericAction(WLX_SAS_ACTION_TASKLIST), which
                         * doesn't automatically do the switch back, because
                         * the user may have also pressed on Ctrl-Shift-Esc
                         * to start it while being on the Logged-On SAS dialog
                         * and wanting to stay there.
                         * A logoff or shutdown asks the programs of the user
                         * first. They may show a question of their own, and
                         * the user stays logged on if one of them refuses.
                         */
                        SwitchDesktop(Session->ApplicationDesktop);
                        Session->LogonState = STATE_LOGGED_ON;
                    }
                    break;

                case STATE_LOGGED_ON_SAS:
                    /* Ignore SAS if we are already in an SAS state */
                    return;

                case STATE_LOCKED:
                    Session->LogonState = STATE_LOCKED_SAS;

                    CloseAllDialogWindows();

                    wlxAction = (DWORD)Session->Gina.Functions.WlxWkstaLockedSAS(Session->Gina.Context, dwSasType);
                    break;

                case STATE_LOCKED_SAS:
                    /* Ignore SAS if we are already in an SAS state */
                    return;

                default:
                    return;
            }
            break;

        case WLX_SAS_TYPE_TIMEOUT:
            return;

        case WLX_SAS_TYPE_SCRNSVR_TIMEOUT:
            /*
             * The screen saver is the logged-on user's: it does not start when nobody is logged on or while a SAS
             * dialog is shown. It does start on a locked workstation (it runs on its own desktop, over the
             * lock screen, as on Windows) and returns to the lock screen.
             */
            if (Session->LogonState != STATE_LOGGED_ON &&
                Session->LogonState != STATE_LOCKED)
            {
                SetEvent(Session->hEndOfScreenSaver);
                return;
            }

            /*
             * Requests for a start that were queued while a screen saver was running (the idle timeout is
             * detected in two places) reach us right after it ended: the user has just woken it, do not
             * start it again. The same when the last saver ended by itself, or could not run, and there has
             * been no input since: the idle time is still over, but a saver that fails would be started
             * again every few seconds.
             */
            if (Session->bScreenSaverRan &&
                ((GetTickCount() - Session->LastScreenSaverEnd) < 2000 || NoInputSinceScreenSaver(Session)))
            {
                SetEvent(Session->hEndOfScreenSaver);
                return;
            }

            if (!Session->Gina.Functions.WlxScreenSaverNotify(Session->Gina.Context, &bSecure))
            {
                /* Skip start of screen saver */
                SetEvent(Session->hEndOfScreenSaver);
            }
            else
            {
                /* Runs the saver until it ends; when it was a password protected one, lock the workstation */
                if (StartScreenSaver(Session, bSecure))
                    wlxAction = WLX_SAS_ACTION_LOCK_WKSTA;
            }
            break;

        case WLX_SAS_TYPE_SCRNSVR_ACTIVITY:
            SetEvent(Session->hUserActivity);
            break;
    }

    DoGenericAction(Session, wlxAction);
}

static
BOOL
RegisterHotKeys(
    IN PWLSESSION Session,
    IN HWND hwndSAS)
{
    /* Register Ctrl+Alt+Del hotkey */
    if (!RegisterHotKey(hwndSAS, IDHK_CTRL_ALT_DEL, MOD_CONTROL | MOD_ALT, VK_DELETE))
    {
        ERR("WL: Unable to register Ctrl+Alt+Del hotkey\n");
        return FALSE;
    }

    /* Register Ctrl+Shift+Esc "Task Manager" hotkey (optional) */
    Session->TaskManHotkey = RegisterHotKey(hwndSAS, IDHK_CTRL_SHIFT_ESC, MOD_CONTROL | MOD_SHIFT, VK_ESCAPE);
    if (!Session->TaskManHotkey)
        WARN("WL: Unable to register Ctrl+Shift+Esc hotkey\n");

    /* Register Win+L "Lock Workstation" hotkey (optional) */
    Session->LockWkStaHotkey = RegisterHotKey(hwndSAS, IDHK_WIN_L, MOD_WIN, 'L');
    if (!Session->LockWkStaHotkey)
        WARN("WL: Unable to register Win+L hotkey\n");

    /* Register Win+U "Accessibility Utility" hotkey (optional) */
    Session->UtilManHotkey = RegisterHotKey(hwndSAS, IDHK_WIN_U, MOD_WIN, 'U');
    if (!Session->UtilManHotkey)
        WARN("WL: Unable to register Win+U hotkey\n");

    return TRUE;
}

static
BOOL
UnregisterHotKeys(
    IN PWLSESSION Session,
    IN HWND hwndSAS)
{
    /* Unregister the hotkeys */
    UnregisterHotKey(hwndSAS, IDHK_CTRL_ALT_DEL);

    if (Session->TaskManHotkey)
        UnregisterHotKey(hwndSAS, IDHK_CTRL_SHIFT_ESC);

    if (Session->LockWkStaHotkey)
        UnregisterHotKey(hwndSAS, IDHK_WIN_L);

    if (Session->UtilManHotkey)
        UnregisterHotKey(hwndSAS, IDHK_WIN_U);

    return TRUE;
}

static
BOOL
HandleMessageBeep(
    _In_ PWLSESSION Session,
    _In_ UINT uType)
{
    LPWSTR EventName;

    switch (uType)
    {
        case 0xFFFFFFFF:
            EventName = NULL;
            break;
        case MB_OK:
            EventName = L"SystemDefault";
            break;
        case MB_ICONASTERISK:
            EventName = L"SystemAsterisk";
            break;
        case MB_ICONEXCLAMATION:
            EventName = L"SystemExclamation";
            break;
        case MB_ICONHAND:
            EventName = L"SystemHand";
            break;
        case MB_ICONQUESTION:
            EventName = L"SystemQuestion";
            break;
        default:
            WARN("Unhandled type %d\n", uType);
            EventName = L"SystemDefault";
    }

    return PlayEventSound(Session, EventName);
}

static
LRESULT
CALLBACK
SASWindowProc(
    IN HWND hwndDlg,
    IN UINT uMsg,
    IN WPARAM wParam,
    IN LPARAM lParam)
{
    PWLSESSION Session = (PWLSESSION)GetWindowLongPtr(hwndDlg, GWLP_USERDATA);

    switch (uMsg)
    {
        case WM_HOTKEY:
        {
            switch (wParam)
            {
                case IDHK_CTRL_ALT_DEL:
                {
                    TRACE("SAS: CONTROL+ALT+DELETE\n");
                    if (!Session->Gina.UseCtrlAltDelete)
                        break;
                    PostMessageW(Session->SASWindow, WLX_WM_SAS, WLX_SAS_TYPE_CTRL_ALT_DEL, 0);
                    return TRUE;
                }
                case IDHK_CTRL_SHIFT_ESC:
                {
                    TRACE("SAS: CONTROL+SHIFT+ESCAPE\n");
                    DoGenericAction(Session, WLX_SAS_ACTION_TASKLIST);
                    return TRUE;
                }
                case IDHK_WIN_L:
                {
                    TRACE("SAS: WIN+L\n");
                    PostMessageW(Session->SASWindow, WM_LOGONNOTIFY, LN_LOCK_WORKSTATION, 0);
                    return TRUE;
                }
                case IDHK_WIN_U:
                {
                    TRACE("SAS: WIN+U\n");
                    // PostMessageW(Session->SASWindow, WM_LOGONNOTIFY, LN_ACCESSIBILITY, 0);
                    return TRUE;
                }
            }
            break;
        }
        case WM_CREATE:
        {
            /* Get the session pointer from the create data */
            Session = (PWLSESSION)((LPCREATESTRUCT)lParam)->lpCreateParams;

            /* Save the Session pointer */
            SetWindowLongPtrW(hwndDlg, GWLP_USERDATA, (LONG_PTR)Session);
            if (GetSetupType())
                return TRUE;
            return RegisterHotKeys(Session, hwndDlg);
        }
        case WM_DESTROY:
        {
            if (!GetSetupType())
                UnregisterHotKeys(Session, hwndDlg);
            PostQuitMessage(0);
            return TRUE;
        }
        case WM_SETTINGCHANGE:
        {
            UINT uiAction = (UINT)wParam;
            if (uiAction == SPI_SETSCREENSAVETIMEOUT
             || uiAction == SPI_SETSCREENSAVEACTIVE)
            {
                SetEvent(Session->hScreenSaverParametersChanged);
            }
            return TRUE;
        }
        case WM_LOGONNOTIFY:
        {
            switch(wParam)
            {
                case LN_MESSAGE_BEEP:
                {
                    return HandleMessageBeep(Session, lParam);
                }
                case LN_SHELL_EXITED:
                {
                    /* lParam is the exit code */
                    if (lParam != 1 &&
                        Session->LogonState != STATE_LOGGED_OFF &&
                        Session->LogonState != STATE_LOGGED_OFF_SAS)
                    {
                        SetTimer(hwndDlg, 1, 1000, NULL);
                    }
                    break;
                }
                case LN_START_SCREENSAVE:
                {
                    DispatchSAS(Session, WLX_SAS_TYPE_SCRNSVR_TIMEOUT);
                    break;
                }
#if 0
                case LN_ACCESSIBILITY:
                {
                    ERR("LN_ACCESSIBILITY(lParam = %lu)\n", lParam);
                    break;
                }
#endif
                case LN_LOCK_WORKSTATION:
                {
                    DoGenericAction(Session, WLX_SAS_ACTION_LOCK_WKSTA);
                    break;
                }
                case LN_LOGOFF:
                {
                    UINT Flags = (UINT)lParam;
                    UINT Action = Flags & EWX_ACTION_MASK;
                    DWORD wlxAction;

                    TRACE("\tFlags : 0x%lx\n", lParam);

                    /*
                     * Our caller (USERSRV) should have added the shutdown flag
                     * when setting also poweroff or reboot.
                     */
                    if ((Action & (EWX_POWEROFF | EWX_REBOOT)) && !(Action & EWX_SHUTDOWN))
                    {
                        ERR("Missing EWX_SHUTDOWN flag for poweroff or reboot; action 0x%x\n", Action);
                        return STATUS_INVALID_PARAMETER;
                    }

                    // INVESTIGATE: Our HandleLogoff/HandleShutdown may instead
                    // take an EWX_* flags combination to determine what to do
                    // more precisely.
                    /* Map EWX_* flags to WLX_* actions and check for any unhandled flag */
                    if (Action & EWX_POWEROFF)
                    {
                        wlxAction = WLX_SAS_ACTION_SHUTDOWN_POWER_OFF;
                        Action &= ~(EWX_SHUTDOWN | EWX_POWEROFF | EWX_FORCE);
                    }
                    else if (Action & EWX_REBOOT)
                    {
                        wlxAction = WLX_SAS_ACTION_SHUTDOWN_REBOOT;
                        Action &= ~(EWX_SHUTDOWN | EWX_REBOOT | EWX_FORCE);
                    }
                    else if (Action & EWX_SHUTDOWN)
                    {
                        wlxAction = WLX_SAS_ACTION_SHUTDOWN;
                        Action &= ~(EWX_SHUTDOWN | EWX_FORCE);
                    }
                    else // EWX_LOGOFF
                    {
                        if (Action & EWX_FORCE)
                            wlxAction = WLX_SAS_ACTION_FORCE_LOGOFF;
                        else
                            wlxAction = WLX_SAS_ACTION_LOGOFF;
                        Action &= ~(EWX_LOGOFF | EWX_FORCE);
                    }
                    if (Action)
                        ERR("Unhandled EWX_* action flags: 0x%x\n", Action);

                    TRACE("In LN_LOGOFF, exit_in_progress == %s\n",
                        ExitReactOSInProgress ? "TRUE" : "FALSE");

                    /*
                     * In case a parallel shutdown request is done (while we are
                     * being to shut down) and it was not done by Winlogon itself,
                     * then just stop here.
                     */
#if 0
// This code is commented at the moment (even if it's correct) because
// our log-offs do not really work: the shell is restarted, no app is killed
// etc... and as a result you just get explorer opening "My Documents". And
// if you try now a shut down, it won't work because winlogon thinks it is
// still in the middle of a shutdown.
// Maybe we also need to reset ExitReactOSInProgress somewhere else??
                    if (ExitReactOSInProgress && (lParam & EWX_CALLER_WINLOGON) == 0)
                    {
                        break;
                    }
#endif
                    /*
                     * A shutdown starts with a logoff of the user. When the caller asked
                     * for EWX_FORCE that logoff must not wait for the applications to
                     * answer WM_QUERYENDSESSION: one that does not answer would keep
                     * the "End Now" dialog of the session manager open forever.
                     */
                    Session->ForceLogoff = !!(Flags & EWX_FORCE);

                    /* Now do the shutdown action proper */
                    DoGenericAction(Session, wlxAction);

                    Session->ForceLogoff = FALSE;
                    return 1;
                }
                case LN_LOGOFF_CANCELED:
                {
                    ERR("Logoff canceled! Before: exit_in_progress == %s; After: FALSE\n",
                        ExitReactOSInProgress ? "TRUE" : "FALSE");

                    ExitReactOSInProgress = FALSE;
                    return 1;
                }
                default:
                {
                    ERR("WM_LOGONNOTIFY case %d is unimplemented\n", wParam);
                }
            }
            return 0;
        }
        case WM_TIMER:
        {
            if (wParam == 1)
            {
                KillTimer(hwndDlg, 1);
                StartUserShell(Session);
            }
            break;
        }
        case WLX_WM_SAS:
        {
            DispatchSAS(Session, (DWORD)wParam);
            return TRUE;
        }
        case WLX_WM_SYSTEM_SHUTDOWN:
        {
            UINT Flags;

            if (TakeSystemShutdown(&Flags))
            {
                /* The programs that refused the logoff have some time to learn that it is over, before they are ended */
                if (HasShutdownEndedLogoff())
                    Sleep(1000);

                /* As for a program that calls ExitWindowsEx */
                SASWindowProc(hwndDlg, WM_LOGONNOTIFY, LN_LOGOFF, Flags);
                SystemShutdownEnded();
            }

            /* The shutdown that ended the logoff was aborted just before, or failed: the user goes on */
            if (Session->bShutdownEndedLogoff && Session->LogonState == STATE_LOGGED_ON)
                SwitchDesktop(Session->ApplicationDesktop);
            Session->bShutdownEndedLogoff = FALSE;
            return TRUE;
        }
    }

    return DefWindowProc(hwndDlg, uMsg, wParam, lParam);
}

BOOL
InitializeSAS(
    IN OUT PWLSESSION Session)
{
    WNDCLASSEXW swc;
    BOOL ret = FALSE;

    if (!SwitchDesktop(Session->WinlogonDesktop))
    {
        ERR("WL: Failed to switch to winlogon desktop\n");
        goto cleanup;
    }

    /* Register SAS window class */
    swc.cbSize = sizeof(WNDCLASSEXW);
    swc.style = CS_SAVEBITS;
    swc.lpfnWndProc = SASWindowProc;
    swc.cbClsExtra = 0;
    swc.cbWndExtra = 0;
    swc.hInstance = hAppInstance;
    swc.hIcon = NULL;
    swc.hCursor = NULL;
    swc.hbrBackground = NULL;
    swc.lpszMenuName = NULL;
    swc.lpszClassName = WINLOGON_SAS_CLASS;
    swc.hIconSm = NULL;
    if (RegisterClassExW(&swc) == 0)
    {
        ERR("WL: Failed to register SAS window class\n");
        goto cleanup;
    }

    /* Create invisible SAS window */
    Session->SASWindow = CreateWindowExW(
        0,
        WINLOGON_SAS_CLASS,
        WINLOGON_SAS_TITLE,
        WS_POPUP,
        0, 0, 0, 0, 0, 0,
        hAppInstance, Session);
    if (!Session->SASWindow)
    {
        ERR("WL: Failed to create SAS window\n");
        goto cleanup;
    }

    /* Register SAS window to receive SAS notifications */
    if (!SetLogonNotifyWindow(Session->SASWindow))
    {
        ERR("WL: Failed to register SAS window\n");
        goto cleanup;
    }

    if (!SetDefaultLanguage(NULL))
        return FALSE;

    ret = TRUE;

cleanup:
    if (!ret)
        UninitializeSAS(Session);
    return ret;
}
