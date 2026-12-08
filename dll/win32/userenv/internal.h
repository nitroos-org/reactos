/*
 *  ReactOS kernel
 *  Copyright (C) 2004 ReactOS Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS system libraries
 * FILE:            dll/win32/userenv/internal.h
 * PURPOSE:         internal stuff
 * PROGRAMMER:      Eric Kohl
 */

#ifndef _INTERNAL_H
#define _INTERNAL_H

/* directory.c */
BOOL
CopyDirectory(LPCWSTR lpDestinationPath,
              LPCWSTR lpSourcePath);

BOOL
CreateDirectoryPath(LPCWSTR lpPathName,
                    LPSECURITY_ATTRIBUTES lpSecurityAttributes);

BOOL
RemoveDirectoryPath(LPCWSTR lpPathName);

VOID
CreateLegacyProfileJunctions(
    _In_ PCWSTR pszProfilePath);

VOID
CreateLegacyProgramDataJunctions(
    _In_ PCWSTR pszProgramDataPath,
    _In_ PCWSTR pszPublicPath,
    _In_ PCWSTR pszProfilesPath);

/* profacl.c */
typedef enum _PROFILE_DIR_KIND
{
    ProfileDirUsers,    /* The profiles directory and the Default profile */
    ProfileDirPublic,
    ProfileDirProgramData,  /* C:\ProgramData: Users read, and add files and directories */
    ProfileDirProgramDataMicrosoft, /* C:\ProgramData\Microsoft (Start Menu, Startup, Templates): Users read only */
    ProfileDirPublicDesktop,        /* C:\Users\Public\Desktop: users read only */
    ProfileDirSystem,       /* Windows, Program Files: Users and application packages read only */
    ProfileDirTemp,         /* Windows\Temp */
    ProfileDirRecycleRoot,  /* the folder of the recycle bins of the system volume: users add folders, nothing else */
    ProfileDirRoot,         /* the root of the system volume */
    ProfileDirConfig,       /* Windows\System32\config: SYSTEM and Administrators only */
    ProfileDirBootFile,     /* A boot file in the root of the system partition: Users read only */
    ProfileDirUser,     /* The profile of a user: SYSTEM, Administrators and that user */
    ProfileDirSystemProfile /* The profile of LocalSystem: SYSTEM and Administrators only */
} PROFILE_DIR_KIND;

VOID
SecureLegacyJunctionsInFolder(
    _In_ PCWSTR pszFolder);

VOID
SecureRecycleBinRoot(
    _In_ PCWSTR pszRoot);

BOOL
CreateSecuredProfileDir(
    _In_ PCWSTR pszPath,
    _In_ PROFILE_DIR_KIND Kind,
    _In_opt_ PSID pUserSid);

BOOL
WINAPI
SecureSystemDirectories(VOID);

BOOL
SecureLegacyUsersJunction(
    _In_ PCWSTR pszLink,
    _In_ PCWSTR pszProfilesPath);

BOOL
WINAPI
CreateProgramFilesDirectory(
    _In_ PCWSTR pszPath);

BOOL
SetLowIntegrityProfileFolder(
    _In_ PCWSTR pszProfilePath);

BOOL
WINAPI
SecureRegistryKeys(VOID);

BOOL
WINAPI
UpgradeNetworkCatalog(VOID);

VOID
SecureExistingProfileDirectory(
    _In_ PCWSTR pszPath,
    _In_ PROFILE_DIR_KIND Kind,
    _In_opt_ PSID pUserSid,
    _In_ BOOL bRecurse);

/* misc.c */

extern SID_IDENTIFIER_AUTHORITY LocalSystemAuthority;
extern SID_IDENTIFIER_AUTHORITY WorldAuthority;

typedef struct _DYN_FUNCS
{
  HMODULE hModule;
  union
  {
    PVOID foo;
    struct
    {
      HRESULT (WINAPI *CoInitialize)(LPVOID pvReserved);
      HRESULT (WINAPI *CoCreateInstance)(REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext, REFIID riid, LPVOID * ppv);
      HRESULT (WINAPI *CoUninitialize)(VOID);
    };
  } fn;
} DYN_FUNCS, *PDYN_FUNCS;

typedef struct _DYN_MODULE
{
  LPWSTR Library;    /* dll file name */
  LPSTR Functions[]; /* function names */
} DYN_MODULE, *PDYN_MODULE;

extern DYN_MODULE DynOle32;

BOOL
LoadDynamicImports(PDYN_MODULE Module,
                   PDYN_FUNCS DynFuncs);

VOID
UnloadDynamicImports(PDYN_FUNCS DynFuncs);

LPWSTR
AppendBackslash(LPWSTR String);

PSECURITY_DESCRIPTOR
CreateDefaultSecurityDescriptor(VOID);


typedef struct _POLICY_VALUES
{
    PCWSTR ValueName;
    DWORD Type;
    PVOID Data;
    DWORD Length;
} POLICY_VALUES, *PPOLICY_VALUES;

LONG
GetPolicyValues(
    _In_ HKEY hRootKey,
    _Inout_ PPOLICY_VALUES QueryTable);

LONG
GetPolicyValue(
    _In_ HKEY hRootKey,
    _In_ PCWSTR ValueName,
    _In_ DWORD Type,
    _Out_opt_ PVOID pData,
    _Inout_opt_ PDWORD pcbData);


VOID
ReportErrorWorker(
    _In_ DWORD dwFlags,
    _In_ PCWSTR pszStr);

VOID
ReportErrorV(
    _In_ DWORD dwFlags,
    _In_ PCWSTR pszStr,
    _In_ va_list args);

VOID
__cdecl
ReportError(
    _In_ DWORD dwFlags,
    _In_ PCWSTR pszStr,
    ...);

/* profile.c */
BOOL
AppendSystemPostfix(LPWSTR lpName,
                    DWORD dwMaxLength);

/* registry.c */
BOOL
CreateUserHive(LPCWSTR lpKeyName,
               LPCWSTR lpProfilePath);

/* setup.c */
BOOL
UpdateUsersShellFolderSettings(LPCWSTR lpUserProfilePath,
                               HKEY hUserKey);

/* sid.c */
BOOL
GetUserSidStringFromToken(HANDLE hToken,
                          PUNICODE_STRING SidString);

/* userenv.c */
extern HINSTANCE hInstance;

/* gpolicy.c */

VOID
InitializeGPNotifications(VOID);

VOID
UninitializeGPNotifications(VOID);

#endif /* _INTERNAL_H */
