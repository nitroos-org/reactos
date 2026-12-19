/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     appx_apitest: helpers shared by the MSIX deployment acceptance tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Nothing in this module is a stored package, certificate or key: the package writer builds every
 * package at run time (own zip writer, own block map, SignerSignEx2 with a throw-away certificate that
 * the test creates and removes). The expected values of the tests are measured Windows 10 22H2 rows
 * (row ids P00b ... P27) and name the row in the message of each check.
 */

#ifndef APPXLIB_H
#define APPXLIB_H

/* the architecture of the test packages: the one of this build (a 32-bit system refuses x64 packages) */
#ifdef _WIN64
#define APPX_BUILD_ARCH "x64"
#else
#define APPX_BUILD_ARCH "x86"
#endif

#define WIN32_NO_STATUS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <wincrypt.h>
#include <winsvc.h>
#include <winnls.h>
#include <sddl.h>
#include <lm.h>
#include <userenv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Who makes the call: the test itself (elevated administrator) or one of two throw-away standard users */
typedef enum { CALLER_ADMIN = 0, CALLER_STD = 1, CALLER_STD2 = 2 } CALLER;

typedef enum
{
    OP_ADD = 1,           /* AddPackageAsync(file) */
    OP_STAGE,             /* StagePackageAsync(file) */
    OP_PROVISION,         /* ProvisionPackageForAllUsersAsync(family) */
    OP_DEPROVISION,       /* DeprovisionPackageForAllUsersAsync(family) */
    OP_REMOVE,            /* RemovePackageAsync(full name) */
    OP_REMOVE_ALL,        /* RemovePackageWithOptionsAsync(full name, RemoveForAllUsers) */
    OP_FIND,              /* FindPackagesByUserSecurityIdPackageFamilyName(own SID, family) */
    OP_START,             /* CreateProcess of an execution alias (environment variables expanded), left running */
    OP_FILEOPS,           /* file operations on a package folder: arg = path of app.exe; results in fe[] */
    OP_LOGON,             /* the per-logon function of the caller (appxdeploymentclient AppxLogonSync); found = the protocol orm5probe is registered for the caller */
    OP_FIND_FULL,         /* FindPackageByPackageFullName(full name): found = the package object came back */
    OP_FIND_FAMILY,       /* FindPackagesByPackageFamilyName(family): found = the list is not empty */
    OP_FIND_NAME,         /* FindPackagesByNamePublisher(name, publisher), arg = "name|publisher": found = the list is not empty */
    OP_ALIAS,             /* what the caller's alias folder holds for arg = "<alias>|<family>": the al* fields */
    OP_KILL,              /* terminate the process with the id in arg (decimal) as the caller who owns it and wait for it: found = it is gone */
    OP_ALIVE,             /* is the process with the id in arg (decimal) running: found; asked as the caller, who owns it */
    OP_ALIAS_START        /* CreateProcess of a copy of the alias in a scratch folder, arg = "<c|o|f>|<alias>|<family>" (c: as it is,
                           * o: the target is a copy of this program outside the package folder, f: another family name, u/l/a/t/d: a flaw in the target
                           * string; w: write the caller's alias as a copy in the folder every user reads, r: start that copy, D: delete it): pid or callHr */
} DEPLOY_OP;

typedef struct
{
    BOOL     done;         /* the operation ran to an end in the worker */
    HRESULT  code;         /* effective code: call failure, else the ErrorCode of an Error operation, else 0 */
    HRESULT  callHr;       /* what the Add/Stage/... call returned */
    int      status;       /* IAsyncInfo status: 0 started, 1 completed, 2 canceled, 3 error */
    HRESULT  errorCode;    /* IAsyncInfo::ErrorCode */
    HRESULT  extended;     /* DeploymentResult::ExtendedErrorCode */
    BOOL     haveResult;   /* GetResults returned an object */
    BOOL     textEmpty;    /* DeploymentResult::ErrorText is empty */
    BOOL     activityId;   /* DeploymentResult::ActivityId is not the null GUID */
    DWORD    progressCalls;
    DWORD    maxPercent;
    DWORD    firstState;   /* state of the first progress call */
    DWORD    lastState;
    DWORD    lastPercent;
    BOOL     monotonic;    /* percentages never went down inside one state */
    BOOL     found;        /* OP_FIND: the package is registered for the caller */
    DWORD    pid;          /* OP_START */
    DWORD    elapsed;      /* ms */
    int      statusAfterCancel; /* IAsyncInfo status right after Cancel returned, -1 when no cancel */
    DWORD    fe[5];        /* OP_FILEOPS: Win32 errors of: open for read, open for write, create file, create directory, delete app.exe */
    /* OP_ALIAS: the alias file in %LOCALAPPDATA%\Microsoft\WindowsApps (attributes 0xFFFFFFFF = not there) and its twin below
     * the family's folder; als = the strings of the reparse data (family, AUMID, target, type) */
    DWORD    alAttr, alSize, alOpenErr, alTag, alVersion, alStrings, alTwinAttr, alTwinTag, alTwinSame, alDirAttr;
    WCHAR    als[4][320];
} DEPLOY;

/* Package description; every string may be NULL for the T1 default. */
typedef struct
{
    const char *name;        /* identity name, default Orm5.Probe */
    const char *version;     /* default 1.0.0.0 */
    const char *arch;        /* default: the architecture of this build */
    const char *publisher;   /* default: the subject of the test certificate */
    const char *deps;        /* <Dependencies> body, default TargetDeviceFamily Windows.Desktop 10.0.17763.0 */
    const char *entry;       /* EntryPoint; (const char *)1 = none; default Windows.FullTrustApplication */
    const char *ext;         /* <Extensions> body of the first application, default none */
    const char *appAttr;     /* extra attributes of <Application>, e.g. uap10:RuntimeBehavior */
    const char *appName;     /* DisplayName of the first application's VisualElements, default orm5 */
    const char *visualAttr;  /* extra attributes of its <uap:VisualElements>, e.g. AppListEntry="none" (with a leading space) */
    const char *caps;        /* <Capabilities> body, default runFullTrust */
    const char *pkgext;      /* <Extensions> body at package level (windows.firewallRules ...), default none */
    const char *payload;     /* byte pattern of data\a.txt: one char, default 'x' */
    const char *extraName;   /* a second payload file: zip name (forward slashes) ... */
    const char *extraBlock;  /* ... and its block map name (backslashes), NULL = same as zip name */
    DWORD       extraSize;   /* ... and its size (pattern 'e') */
    DWORD       bigSize;     /* extra payload big.txt of this size (pattern 'q') */
    int         sign;        /* 0 unsigned, 1 signed with the main certificate, 2 with the certificate without code-signing EKU, 3 with the 80-second certificate */
    int         corruptBlock;/* the block map has a wrong hash for data\a.txt (signed over it) */
    int         tamper;      /* change one byte of the payload program (the byte 10 after the first "data/a.txt" of the file, as measured) after signing */
    int         noStarDefault;/* [Content_Types].xml without the Default Extension="*" entry */
    int         tag;         /* id used in the file name */
} PKGSPEC;

/* lifetime */
BOOL AppxInit(void);              /* work directory, WinRT, cleanup hook; FALSE: the rest cannot run */
void AppxCleanup(void);           /* removes everything the tests created; safe to call twice */

/* certificates: index 0 = main (code signing), 1 = no code-signing EKU, 2 = code signing, valid for APPX_EXPIRED_SIGNER_SECONDS only */
BOOL AppxCreateCert(int idx);
/* how long the short-lived signer certificate (index 2) is valid, in seconds; the expired-signer row waits this long and five seconds more */
#define APPX_EXPIRED_SIGNER_SECONDS (is_reactos() ? 20 : 80)
BOOL AppxTrust(int idx, const WCHAR *store);   /* L"Root" or L"TrustedPeople" in LocalMachine */
void AppxUntrust(int idx);
const char *AppxCertSubject(int idx);

/* users */
BOOL AppxCreateUsers(void);
BOOL AppxHaveUsers(void);

/* policy values under HKLM\SOFTWARE\Policies\Microsoft\Windows\Appx and ...\AppModelUnlock */
void AppxPolicy(BOOL unlockKey, const WCHAR *value, DWORD data);
void AppxPolicyReset(void);

/* package building */
BOOL AppxBuild(const PKGSPEC *spec, WCHAR *outPath, WCHAR *fullName, WCHAR *family);
void AppxPublisherId(const char *publisher, char *out14);
/* The signer is mssign32!SignerSignEx2 with the appx SIP: where it does not exist, signing fails and the
 * packages stay unsigned; this reports the last signing HRESULT. */
HRESULT AppxLastSignResult(void);

/* deployment */
void AppxDeploy(CALLER who, DEPLOY_OP op, const WCHAR *arg, DWORD opts, DWORD cancelMs, DEPLOY *out);
BOOL AppxRegistered(CALLER who, const WCHAR *family);
void AppxPurge(const WCHAR *fullName, const WCHAR *family);   /* admin: remove for all users, deprovision */
BOOL AppxFolderExists(const WCHAR *fullName);
void AppxFolderPath(const WCHAR *fullName, WCHAR *out);
void AppxKillPid(DWORD pid);
const WCHAR *AppxWorkDir(void);

/* the worker half: appx_apitest AppxWorker runs the jobs of the other process */
void AppxWorkerMain(void);

#define EXPECT_CODE(row, who, d, expected) \
    ok((d).code == (HRESULT)(expected), "%s %s: code 0x%08lx, expected 0x%08lx (call 0x%08lx, status %d, ErrorCode 0x%08lx, extended 0x%08lx)\n", \
       (row), (who) == CALLER_ADMIN ? "elevated" : "standard user", (ULONG)(d).code, (ULONG)(HRESULT)(expected), \
       (ULONG)(d).callHr, (d).status, (ULONG)(d).errorCode, (ULONG)(d).extended)

extern const char T1_EXT[];       /* protocol orm5probe, alias orm5probe.exe, file type .orm5 */
void AppxBuildSetWork(const WCHAR *dir);
void AppxCertCleanup(void);
void AppxNote(const WCHAR *full, const WCHAR *fam);

#endif
