/*
 * PROJECT:     ReactOS-Nitro Optional Features / Addon Manager (FEATMGMT-01)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared engine for the optional-feature catalog, state tracking,
 *              and reversible enable/disable (first slice: OS-features tier).
 * COPYRIGHT:   Copyright 2026 Tomas Srnka
 */

#ifndef _FEATMGR_H_
#define _FEATMGR_H_

#include <windows.h>
#include <stdio.h>

/* The environment variables FEATMGR_* are test hooks (they name another catalogue, a stand-in for Scoop, a timing
 * file): they exist in checked builds only. GetEnvironmentVariableW's result: the length, 0 = not set. */
#if DBG
#define FmTestEnv(Name, Buffer, Cch) GetEnvironmentVariableW((Name), (Buffer), (Cch))
#else
#define FmTestEnv(Name, Buffer, Cch) ((DWORD)0)
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define FM_MAX_ID    64
#define FM_MAX_NAME  128
#define FM_MAX_DESC  512
#define FM_MAX_VER   32
#define FM_MAX_DEPS  256

/* Two-tier model (see design doc): OS features vs additional software. */
typedef enum _FM_TIER
{
    FM_TIER_OS = 0,       /* optional OS component/subsystem/driver */
    FM_TIER_SOFTWARE = 1  /* installable app/package (RAPPS-successor tier) */
} FM_TIER;

/* Installed-state, DISM /Get-Features-like, persisted in the registry. */
typedef enum _FM_STATE
{
    FM_STATE_NOT_INSTALLED = 0, /* known in catalog, never enabled */
    FM_STATE_ENABLED = 1,       /* payload applied, reversible undo recorded */
    FM_STATE_DISABLED = 2       /* previously enabled, now reverted */
} FM_STATE;

typedef struct _FM_FEATURE
{
    WCHAR   Id[FM_MAX_ID];
    WCHAR   Name[FM_MAX_NAME];
    WCHAR   Description[FM_MAX_DESC];
    WCHAR   Version[FM_MAX_VER];
    WCHAR   Dependencies[FM_MAX_DEPS];
    WCHAR   ManifestPath[MAX_PATH];
    FM_TIER Tier;
    FM_STATE State;
    BOOL    Removable;           /* Removable=0 in catalog: base component, disable refused */
    BOOL    PayloadAvailable;    /* every declared payload source present on disk */
    WCHAR   InstallDate[32];     /* UTC ISO-8601 of last enable, "" if never */
    BOOL    PendingReboot;       /* disabled but some component awaits reboot-delete */
    WCHAR   Provider[16];        /* software tier: [Install] Provider= "native" | "command" | "scoop" | "component"; "" for OS tier */
    WCHAR   Source[32];          /* software tier display source: "rapps" (native entries from the RAPPS catalog), "native", "command", "scoop/<bucket>"; "" for OS tier */
    WCHAR   App[48];             /* Provider=scoop: [Scoop] App (the Scoop app name) */
    WCHAR   Detect[128];         /* software tier: raw [Install] DetectPath (installed iff the path exists) */
    WCHAR   Group[48];           /* [Feature] Group: the parent node of the Turn-features-on-or-off tree ("" = by tier) */
    WCHAR   Bucket[24];          /* Provider=scoop: the bucket the entry came from */
    WCHAR   Homepage[160];       /* Provider=scoop: [Scoop] Homepage (truncated) */
    WCHAR   License[48];         /* Provider=scoop: [Scoop] License */
    BOOL    Verified;            /* Provider=scoop: the manifest has a hash Scoop can check the download against */
    WCHAR   InstalledVersion[FM_MAX_VER]; /* "" unless installed. Scoop: apps\<app>\current\manifest.json;
                                           * others: the Version recorded when featmgr enabled it */
    BOOL    UpdateAvailable;     /* Provider=scoop, installed, and the imported catalog has a newer version */
    WCHAR   RegName[96];         /* Provider=native: [Rapps] RegName (else UninstallName): the Uninstall key / DisplayName that says it is installed */
    BOOL    Hosted;              /* OS tier: the payload is not staged; enable downloads it ([Download], engine.c) */
    BOOL    BuiltIn;             /* OS tier: the image itself carries it ([Feature] BuiltInFile=), no featmgr record:
                                  * shown Enabled, not removable here */
    WCHAR   Unavailable[256];    /* !PayloadAvailable: why, for the UI ("" = the payload is simply not staged) */
    BOOL    FirstBootDefault;    /* [Feature] FirstBootDefault=1: optfeatures /firstboot turns it on (like a Default=1 component), shows Notice once afterwards */
    WCHAR   Notice[768];         /* [Feature] Notice=: text shown before the feature is turned on (GUI: OK/Cancel box,
                                  * CLI/log: printed first); "\n" in the manifest is a line break. "" = none */
    BOOL    NoticeConfirm;       /* [Feature] NoticeConfirm=1: the Notice must be confirmed: the window asks (OK/Cancel) as for any Notice, and
                                  * featmgr /enable does nothing unless /accept-notice is on the command line */
} FM_FEATURE;

/* Catalog / layout helpers. featmgr root = %SystemRoot%\Featmgr */
BOOL   FmGetRootDir(LPWSTR buf, DWORD cch);
BOOL   FmGetCatalogDir(LPWSTR buf, DWORD cch);
BOOL   FmGetPayloadDir(LPCWSTR id, LPWSTR buf, DWORD cch);
/* Software-tier catalog cache: %SystemRoot%\Featmgr\Catalog\Software (generated by FmImportRapps) */
BOOL   FmGetSoftwareCatalogDir(LPWSTR buf, DWORD cch);

/* Enumerate the whole catalog, merged with persisted state.
 * Returns count; caller frees *outArr with FmFree(). */
int    FmEnumFeatures(FM_FEATURE **outArr);
void   FmFree(FM_FEATURE *arr);

/* Look up one feature (catalog + state merged). */
BOOL   FmFindFeature(LPCWSTR id, FM_FEATURE *out);
FM_STATE FmGetState(LPCWSTR id);

/* TRUE when the feature needs (FeaturesNeed; with includeOwn also: is the installed form of) an optional component that
 * setup left out; comp gets the component id. Always FALSE on a system installed without a [Components] section. */
BOOL   FmBlockedByLeftOutComponent(LPCWSTR featureId, BOOL includeOwn, LPWSTR comp, DWORD cchComp);

/* TRUE when the 32-bit side (SysWOW64, the 32-bit registry view) is installed: payload files for SysWOW64 and registry
 * lines in Wow6432Node of a catalog entry are skipped when it is not (setup left out wow64). */
BOOL   FmWow64SidePresent(void);

/* Reversible operations. log may be NULL; progress is written there. */
HRESULT FmEnable(LPCWSTR id, FILE *log);
/* Records that the notice of feature ID was confirmed by the user, for the next FmEnable of it (one operation). A feature
 * with NoticeConfirm=1 is refused by FmEnable, as a dependency of another one too, without it. */
void FmConfirmNotice(LPCWSTR id);
HRESULT FmDisable(LPCWSTR id, FILE *log);   /* refuses while enabled dependents exist */

#define FM_DISABLE_CASCADE 0x1   /* also disable enabled features that depend on id */
#define FM_DISABLE_FORCE   0x2   /* software tier: mark disabled even if the uninstaller fails */
HRESULT FmDisableEx(LPCWSTR id, DWORD flags, FILE *log);

/* Uninstall = disable + forget: the persisted record is deleted, so the
 * feature returns to NotInstalled (DISM /Remove-Feature /Remove analogue).
 * If a component is still pending reboot-delete the record is kept (Disabled). */
HRESULT FmUninstall(LPCWSTR id, FILE *log);
HRESULT FmUninstallEx(LPCWSTR id, DWORD flags, FILE *log);   /* flags as FmDisableEx */

/* Enabled features whose Dependencies name id (comma-separated into buf). */
int     FmGetDependents(LPCWSTR id, LPWSTR buf, DWORD cch);

/* ---- operating system components (oscomp.c) -------------------------------
 * Setup records every optional component of the installation under HKLM\SOFTWARE\ReactOS\Nitro\Components (answer file
 * [Components], or a choice on the setup page). They are listed as features (group "Components"); one that was left out
 * is turned on by copying it from the installation medium: a CD/DVD drive, or the folder / drive given with /source:
 * (FmOsCompSetSource). A component is taken out again with "featmgr /disable <component>", which reads what the component owns
 * from the same medium (FmOsCompDisable); a system installed with everything has no record, one is made on the first removal. */
void   FmOsCompSetSource(LPCWSTR source);
void   FmOsCompSetForce(BOOL force);   /* /force: add from a medium that is not the one the system came from */
BOOL   FmOsCompIsComponent(LPCWSTR id);
BOOL   FmOsCompFind(LPCWSTR id, FM_FEATURE *out);
int    FmOsCompList(FM_FEATURE *out, int max);
HRESULT FmOsCompEnable(LPCWSTR id, FILE *log);
BOOL   FmOsCompDisableApplies(LPCWSTR id);   /* "/disable id" names a component (the record, or the medium when there is no record) */
HRESULT FmOsCompDisable(LPCWSTR id, DWORD flags, FILE *log);   /* flags as FmDisableEx (FM_DISABLE_CASCADE) */

/* ---- software tier (design section 6, phases 1-2) ------------------------
 * Software features differ from OS features in where the payload comes from:
 * FmEnable on a Tier=software feature DOWNLOADS + RUNS an installer (install !=
 * enable of in-image bits) and FmDisable runs its uninstaller. State model is
 * unchanged: NotInstalled -> Enabled (== installed) -> Disabled (uninstalled,
 * record kept) -> NotInstalled (FmUninstall forgets). Providers ([Install] Provider=):
 *   native  - featmgr's own installer for RAPPS-format entries (native.c, natgen.c): download (wininet), verify SHA-256 else
 *             SHA-1, run the installer silently (MSI properties, Inno / NSIS switches, SilentParameters, or unpack a zip /
 *             cab: Installer=Generate / ExeInZip), and uninstall through the program's Uninstall key. "rapps" is the old
 *             spelling of this provider and is read as native.
 *   command - run [Install] Installer (relative to the Payload dir, or absolute) with
 *             SilentArgs; uninstall runs UninstallCmd. For local/controlled installers.
 */

/* On-demand RAPPS -> featmgr catalog converter. srcDir == NULL: featmgr's own copy of the online catalog
 * (%SystemRoot%\Featmgr\RappsDb\appdb, fetched by FmRappsFetchDb). Writes Software\rapps-<pkg>.ini manifests.
 * Returns number of entries written (<0 on error); *skipped (optional) = entries not
 * convertible. */
#define FM_IMPORT_ANYARCH 0x1  /* accept the generic URLDownload on non-x86 (RAPPS ignores it there) */
#define FM_IMPORT_CLEAN   0x2  /* first delete previously generated rapps-*.ini */
#define FM_IMPORT_REFETCH 0x4  /* default location: download the online catalog again first (FmRappsFetchDb) */
int    FmImportRapps(LPCWSTR srcDir, DWORD flags, int *skipped, FILE *log);

/* ---- Scoop (SCOOP-FEATMGR-01) ---------------------------------------------
 * Provider=scoop entries are generated from a Scoop bucket on disk and executed by shelling
 * out to "scoop install|uninstall <bucket>/<app>"; Scoop itself does downloads + hash checks. */
#define FM_SCOOP_TRUST      0x1  /* allow a bucket that is not an official one (main, extras) */
#define FM_SCOOP_CLEAN      0x2  /* first delete this bucket's previously generated entries */
#define FM_SCOOP_UNVERIFIED 0x4  /* also import manifests that carry no hash */
/* bucket NULL or "*": every official bucket that exists on disk. dirOverride: manifest directory
 * (tests). limit > 0 caps the entries written per bucket. Returns entries written; <0 on error
 * (-2: not supported on this architecture). */
int    FmImportScoop(LPCWSTR bucket, LPCWSTR dirOverride, DWORD flags, int limit, int *skipped, FILE *log);
int    FmScoopListBuckets(FILE *log);

/* ---- M2: version, update, buckets, search, per-bucket index ---------------------------------
 * Imported Scoop apps are stored as ONE index file per bucket (Catalog\Software\scoop-<bucket>.idx,
 * one tab-separated line per app) instead of one INI per app: enumerating thousands of tiny
 * files was the superlinear cost in M1. Per-app .ini files of older imports are still read. */
typedef BOOL (*FM_REC_CB)(void *ctx, const FM_FEATURE *f);
int    FmScoopIndexEnum(LPCWSTR swDir, FM_REC_CB cb, void *ctx);      /* every record of every index; returns count */
BOOL   FmScoopIndexFind(LPCWSTR swDir, LPCWSTR id, FM_FEATURE *out);
/* flags the bucket was imported with (so a refresh never widens the user's earlier consent) */
BOOL   FmScoopIndexInfo(LPCWSTR swDir, LPCWSTR bucket, DWORD *flags, int *limit);
int    FmCompareVersions(LPCWSTR a, LPCWSTR b);                       /* <0, 0, >0; 1.10 > 1.9, 1.0 > 1.0-beta */
BOOL   FmScoopInstalledVersion(LPCWSTR app, LPWSTR out, DWORD cch);
BOOL   FmScoopCommandArgs(LPCWSTR args, LPWSTR out, DWORD cch);       /* "scoop <args>"; args must be pre-validated */
BOOL   FmScoopValidUrl(LPCWSTR url);
/* NitroOS per-app defaults (scoopdefaults.c; TODO CONSOLE-condrv-device): after featmgr installed or updated app */
void   FmScoopAppDefaults(LPCWSTR app, FILE *log);
void   FmScoopAppDefaultsAll(FILE *log);        /* every app that has a default and is installed */
void   FmScoopAppDefaultsSeed(FILE *log);       /* every app that has a default, installed or not (see scoopdefaults.c) */
#define FM_BUCKET_MAX 24
typedef struct _FM_BUCKET { WCHAR Name[24]; WCHAR Url[160]; BOOL Added; } FM_BUCKET;
/* Scoop's own list ("scoop bucket known": apps\scoop\current\buckets.json, built-in names when it is absent) */
int    FmScoopKnownBuckets(FM_BUCKET *out, int max);
BOOL   FmScoopBucketIsKnown(LPCWSTR name);
/* Re-read the bucket manifests with the flags of its earlier import (after "scoop update"). */
int    FmScoopReimport(LPCWSTR bucket, FILE *log);
int    FmScoopReimportAll(FILE *log);
#define FM_BUCKET_TRUST 0x1      /* explicit consent for a bucket that is not on Scoop's known list (needs a url) */
HRESULT FmScoopAddBucket(LPCWSTR name, LPCWSTR url, DWORD flags, FILE *log);
/* Provider=scoop: "scoop update <app>", then refresh the app's bucket entries */
HRESULT FmUpdate(LPCWSTR id, FILE *log);
HRESULT FmUpdateAll(FILE *log);      /* "scoop update" (scoop + buckets), re-import, "scoop update *" */
/* case-insensitive search over name and description; empty text matches everything */
BOOL   FmMatchSearch(const FM_FEATURE *f, LPCWSTR text);
BOOL   FmScoopSupported(void);
BOOL   FmScoopRoot(LPWSTR buf, DWORD cch);
BOOL   FmScoopAppInstalled(LPCWSTR app);
BOOL   FmScoopUsable(void);
BOOL   FmScoopValidApp(LPCWSTR s);
BOOL   FmScoopValidBucket(LPCWSTR s);
BOOL   FmScoopCommand(LPCWSTR verb, LPCWSTR bucket, LPCWSTR app, LPWSTR out, DWORD cch);
void   FmScoopPrepareEnv(void);
/* The Scoop root (scooproot.c): nothing is run out of it, and SCOOP and PATH are not pointed at it, unless only
 * administrators can change it. A refusal leaves the folder as it is and sets the last message. */
HRESULT FmScoopRootPrepare(FILE *log);   /* create the root when it is missing, then check it */
HRESULT FmScoopRootCheck(FILE *log);     /* check an existing root; a missing one is an error */
HRESULT FmScoopRootPublish(FILE *log);   /* check, then set the machine SCOOP variable and PATH */
HRESULT FmScoopRootUnpublish(FILE *log); /* before Scoop is removed: take the machine SCOOP variable and PATH back */
/* take the root out of the calling account's own SCOOP and PATH; root NULL: the one SCOOP names now */
void    FmScoopRootForgetUser(FILE *log, LPCWSTR root);
BOOL    FmScoopNoteLeftover(FILE *log);  /* says when PATH names a root that does not exist; TRUE then */
BOOL    FmScoopStandIn(LPWSTR buf, DWORD cch); /* checked builds: the test stand-in for Scoop, when one is usable */
BOOL   FmPwshPath(LPWSTR buf, DWORD cch);
BOOL   FmVolumeIsNtfs(LPCWSTR path, LPWSTR fs, DWORD cchFs);

BOOL   FmIniGetFast(LPCWSTR path, LPCWSTR sec, LPCWSTR key, LPWSTR out, DWORD cch);

/* Shared manifest writer (rapps_import.c) */
typedef struct _FM_OUTBUF { WCHAR *buf; size_t cap, len; BOOL fail; } FM_OUTBUF;
void   FmOutLine(FM_OUTBUF *o, LPCWSTR key, LPCWSTR val);   /* key "" => raw line */
BOOL   FmWriteManifest(LPCWSTR path, const FM_OUTBUF *o);

/* Last human-readable reason an operation failed (the engine's error text, plus the tail of
 * the installer's / Scoop's own output). Valid after FmEnable/FmDisable/FmUninstall returns. */
void   FmGetLastMessage(LPWSTR buf, DWORD cch);
void   FmSetLastMessage(LPCWSTR fmt, ...);

/* Changing features writes under %SystemRoot%\Featmgr, HKLM and System32, which only an administrator can do (there is no
 * UAC split token and the Run as verb never asks for credentials). FmIsAdministrator: the caller's token is in the
 * Administrators group (LocalSystem's is too). FmRequireAdministrator: S_OK for an administrator; otherwise nothing has
 * been created yet, the one explanation is in the log and in FmGetLastMessage, and ERROR_ACCESS_DENIED comes back. */
#define FM_NEED_ADMIN_TEXT L"You need to be an administrator to change features."
BOOL    FmIsAdministrator(void);
HRESULT FmRequireAdministrator(FILE *log);

/* An install changed the registry PATH (machine or user): programs already running, including the shell that
 * started us, keep the old one. FmTakePathChange returns TRUE once after such an install (and clears it);
 * name = the feature that did it. FmPathHint formats the user-facing text. When refreshenv ships in
 * system32 (FmRefreshEnvAvailable) a cmd or PowerShell parent is told to run "refreshenv" (it re-reads PATH
 * inside that shell); otherwise PowerShell gets a long command and cmd is told to open a new window.
 * FmRefreshedPath = the PATH a process started now would get (registry machine + user, then what the
 * current PATH has extra); it is what "featmgr /print-path" prints and refreshenv.cmd applies. */
#define FM_SHELL_OTHER      0
#define FM_SHELL_CMD        1
#define FM_SHELL_POWERSHELL 2
BOOL   FmTakePathChange(LPWSTR name, DWORD cch);
BOOL   FmRefreshEnvAvailable(void);
BOOL   FmRefreshedPath(WCHAR *out, DWORD cch);
void   FmPathHint(LPCWSTR name, int shell, LPWSTR out, DWORD cch);

/* Same as FmGetDependents, over an already loaded array (no catalog rescan). */
int    FmGetDependentsIn(const FM_FEATURE *arr, int n, LPCWSTR id, LPWSTR buf, DWORD cch);

/* Progress and cancel for a long operation (the GUI's worker thread; the CLI never calls these, so
 * it behaves as before). FmOpBegin runs on the UI thread before the worker starts: it clears a
 * previous cancel and installs the progress sink. The sink is called ON THE WORKER THREAD: it must
 * only copy the text and post a message. FM_PROG_STEP names the current step; FM_PROG_OUTPUT is the
 * newest line the child (installer, script, Scoop) printed. FmOpCancel (any thread) terminates the
 * running child process tree and makes the operation return HRESULT_FROM_WIN32(ERROR_CANCELLED). */
typedef enum { FM_PROG_STEP, FM_PROG_OUTPUT,
               FM_PROG_PHASE,    /* text = decimal FM_PHASE_*: the stage of the Installing additional components window */
               FM_PROG_BYTES     /* text = "<done> <total>" decimal bytes of the download in progress (total 0 = unknown) */
} FM_PROG_KIND;
#define FM_PHASE_SEARCH   1      /* searching for required files */
#define FM_PHASE_DOWNLOAD 2      /* downloading required files (includes verifying the checksum) */
#define FM_PHASE_APPLY    3      /* applying changes (the installer / uninstaller runs) */
typedef void (*FM_PROGRESS_FN)(FM_PROG_KIND kind, LPCWSTR text, void *ctx);
void   FmOpBegin(FM_PROGRESS_FN fn, void *ctx);
void   FmOpEnd(void);
void   FmOpCancel(void);
BOOL   FmOpCancelled(void);
HANDLE FmOpCancelHandle(void);          /* manual-reset event set by FmOpCancel; NULL when not armed */
BOOL   FmOpMayBeMsi(void);              /* the running child is, or may start, a Windows Installer package */
void   FmOpStep(LPCWSTR fmt, ...);      /* report a step (no-op without a sink) */
void   FmOpPhase(int phase);            /* FM_PHASE_* (no-op without a sink) */
void   FmOpBytes(ULONGLONG done, ULONGLONG total);   /* download progress (no-op without a sink) */
/* TRUE once after an install or removal that asked for a restart (installer exit code 3010 / 1641); clears the flag */
BOOL   FmTakeRebootNeeded(void);

/* ---- component list (components.ini) --------------------------------------------------------------
 * One data file, %SystemRoot%\Featmgr\Catalog\components.ini (override: FEATMGR_COMPONENTS), one [section] per component:
 * the download (Url, Sha256, SizeBytes, FileName), how to see that it is installed (DetectReg / DetectFile), how
 * to install it (Install, %FILE% = the verified download) and remove it (Uninstall[.amd64|.x86]). A catalog
 * entry with [Install] Provider=component and the same Id installs through it: featmgr downloads the file itself
 * (wininet), refuses it unless its SHA-256 matches, then runs Install. Default=1 components are what the
 * first-boot installer (optfeatures /firstboot) installs. Microsoft files are never bundled. */
typedef struct _FM_COMPONENT
{
    WCHAR    Id[FM_MAX_ID];
    WCHAR    Name[FM_MAX_NAME];
    WCHAR    Url[512];
    WCHAR    Sha256[72];
    WCHAR    Sha1[48];           /* native provider: RAPPS entries that only publish SHA-1 (checked when Sha256 is empty, else in addition) */
    WCHAR    LocalFile[MAX_PATH];/* native provider: a file already on this system (the image's payload); used, once its hash matches, instead of a download */
    BOOL     LocalDrop;          /* native provider: [Rapps] LocalInstallerDrop=1: delete LocalFile after a successful install (see FmNativeDropStaged) */
    BOOL     AllowHttp;          /* native provider: plain http is allowed because the hash is checked (RAPPS entries); components stay https-only */
    WCHAR    FileName[96];
    WCHAR    DetectReg[320];     /* HKLM\key|value|>=N  (or just key|value: the value exists) */
    WCHAR    DetectFile[MAX_PATH];
    WCHAR    Install[1024];
    WCHAR    Uninstall[1024];    /* the .amd64 / .x86 line of this build, else Uninstall */
    ULONGLONG Size;
    ULONGLONG NeedFree;          /* NeedFreeBytes: free bytes the system volume needs before the install runs (0 = only the package-size rule) */
    ULONGLONG NeedCommit;        /* NeedCommitBytes: commit (RAM + page file, not yet charged) the install needs while it runs (0 = not checked) */
    BOOL     Default;            /* installed by the first-boot installer */
    BOOL     ArchOk;             /* Arch= lists this build's architecture */
    ULONGLONG MaxSize;           /* > 0: the download is aborted once it is larger (hosted packs: the pinned size) */
    WCHAR    Cleanup[1024];       /* Also= components: run after every package's Uninstall line succeeded (Gecko: its two MSIs share a component, each leaves files) */
    WCHAR    Also[FM_MAX_ID];    /* another section of the list that belongs to this one (Wine Gecko: the 64-bit package after the 32-bit one) */
    WCHAR    SignedBy[96];       /* SignedBy=: no pinned hash; the file must carry a valid Authenticode signature whose signer certificate has this display name */
    WCHAR    Hosts[192];         /* Hosts=: ";"-separated exact host names; the address the download ends at (after redirects) must be https on one of them */
    WCHAR    UninstallReg[320];  /* UninstallReg=HKLM\key|value: the uninstall command the product registered (REG_SZ); read when the feature is turned off and run instead of the recorded line; the product must be gone afterwards */
    WCHAR    UninstallUnder[MAX_PATH]; /* UninstallUnder=: the registered command must start with a quoted path below this folder (%vars% expanded) */
    WCHAR    UninstallHint[256]; /* UninstallHint=: a sentence added to the message when the registered uninstaller fails */
    WCHAR    FinalName[64];      /* FinalName=: the file name the final address ends in (the vendor's documented installer name) */
} FM_COMPONENT;
BOOL   FmCompLoad(LPCWSTR id, FM_COMPONENT *c);
int    FmCompEnum(FM_COMPONENT **outArr);          /* every component of the file; caller frees with FmCompFree */
void   FmCompFree(FM_COMPONENT *arr);
BOOL   FmCompDetect(const FM_COMPONENT *c);        /* TRUE: installed (DetectReg or DetectFile holds, and so does that of every Also= piece of this build) */
BOOL   FmCompDetectOne(const FM_COMPONENT *c);     /* the component's own rule only (no Also= pieces) */
/* A product of that display name (prefix) that is installed at some other place: its Uninstall key (either registry
 * view) has an InstallLocation that exists. TRUE and dir/ver filled for the most recently written one. */
BOOL   FmFindExistingInstall(LPCWSTR name, WCHAR *dir, size_t dirCch, WCHAR *ver, size_t verCch);
/* Also=<id>: the next piece of a multi-package component. TRUE and *next filled when c names one that this build's
 * architecture lists (Arch=); a piece without a detect rule or with a missing section ends the chain (FALSE). */
BOOL   FmCompNext(const FM_COMPONENT *c, FM_COMPONENT *next);
ULONGLONG FmCompTotalSize(const FM_COMPONENT *c);  /* Size of c and of its Also= pieces */
/* Download c->Url into %SystemRoot%\Featmgr\Downloads and verify it. A copy already there that matches is reused.
 * Reports FM_PHASE_DOWNLOAD / FM_PROG_BYTES; honours FmOpCancel (the partial file is deleted). Never returns S_OK for
 * a file whose SHA-256 differs (the file is deleted). path = the verified file. */
HRESULT FmCompDownload(const FM_COMPONENT *c, LPWSTR path, DWORD cch, FILE *log);
/* Lower-case hex digest of a file (alg CALG_SHA1 or CALG_SHA_256); FALSE on any error or cancel. */
BOOL   FmFileHashHex(LPCWSTR path, ALG_ID alg, WCHAR *hex, DWORD cch);
/* Download url to dest (replaced atomically, partial file deleted on failure). pinned: HTTPS only, and the server's
 * certificate chain must end in a pinned root (the ISRG roots rapps.reactos.org uses; the same pin rapps had).
 * maxBytes bounds the file. Honours FmOpCancel. */
HRESULT FmDownloadFile(LPCWSTR url, LPCWSTR dest, BOOL pinned, ULONGLONG maxBytes, FILE *log);
BOOL   FmMakeSecureDir(LPCWSTR dir);               /* a folder with full access for SYSTEM and Administrators only; an existing one must belong to them */
BOOL   FmNetProbe(LPCWSTR url, DWORD timeoutMs);   /* TRUE: the server answered (the network is up) */
BOOL   FmArchListed(LPCWSTR list);                 /* "x86,amd64" (i386 = x86) lists this build's architecture; "" = all */
BOOL   FmFileSha256(LPCWSTR path, WCHAR hex[65]);  /* lower-case hex SHA-256 of a file */
BOOL   FmHostedProbeUrl(LPCWSTR manifest, LPWSTR out, DWORD cch);   /* hosted pack base address (https), for the network probe */
ULONGLONG FmHostedDownloadSize(LPCWSTR manifest);  /* OS-tier hosted pack: bytes its [Download] files add up to */
/* UninstallReg=: the product's own registered uninstall command, when it is there and starts inside UninstallUnder */
BOOL   FmCompRegisteredUninstall(const FM_COMPONENT *c, LPWSTR out, DWORD cch);
void   FmCompInstallLine(const FM_COMPONENT *c, LPCWSTR file, LPWSTR out, DWORD cch);   /* Install with %FILE% filled in */

/* ---- native install path for RAPPS-format entries (native.c, natgen.c, rappsdb.c) ----------------------------------
 * [Install] Provider=native (the old spelling "rapps" is read as native). An entry carries what a RAPPS entry carried:
 * [Source] Artifact / ArtifactSHA256 / ArtifactSHA1 / SizeBytes; [Rapps] Installer (Generate | ExeInZip | Inno | NSIS),
 * SilentParameters, MsiProperties, SaveAs, RegName, UninstallName, UninstallCmd[.amd64|.x86], LocalInstaller (a file in
 * the feature's payload folder, used first when its hash matches); [Generate] / [ExeInZip] as in the RAPPS format. */
#define FM_FK_NONE 0
#define FM_FK_MSI  1
#define FM_FK_EXE  2
#define FM_FK_CAB  3
#define FM_FK_ZIP  4
BOOL   FmNativeIsProvider(LPCWSTR provider);
BOOL   FmFeatmgrExePath(LPWSTR out, DWORD cch);
BOOL   FmProgramOfLine(LPWSTR *cmd, LPWSTR prog, DWORD cch);   /* full path of the program that a command line gives by its bare name; empty: the line has the full path; *cmd is moved past leading blanks (engine.c) */
void   FmNativeInvalidate(void);                       /* forget the installed-programs snapshot (after an install, uninstall, refresh) */
BOOL   FmNativeIsInstalled(LPCWSTR regName, LPCWSTR name);
BOOL   FmNativePlan(const FM_FEATURE *f, FM_COMPONENT *c);
BOOL   FmNativeAvailable(const FM_FEATURE *f);
BOOL   FmNativeDropStaged(const FM_FEATURE *f, const FM_COMPONENT *c, FILE *log);   /* delete the staged installer once Windows Installer holds its own copy */
HRESULT FmNativeInstallLine(const FM_FEATURE *f, LPCWSTR file, LPWSTR out, DWORD cch);
BOOL   FmNativeUninstallLine(const FM_FEATURE *f, LPWSTR out, DWORD cch);
int    FmNativeFileKind(LPCWSTR path);                 /* FM_FK_* */
int    FmNativeGuessInstaller(LPCWSTR path);           /* 0 unknown, 1 Inno Setup, 2 NSIS */
LPCWSTR FmNativeSilentSwitches(int type);
int    FmNativeUninstallMain(int argc, WCHAR **argv);  /* featmgr /nat-uninstall <regname|-> <name> <tag> */
int    FmNativeInstallMain(int argc, WCHAR **argv);    /* featmgr /nat-install <id> <file>  (natgen.c, featmgr.exe only) */
int    FmZipMain(int argc, WCHAR **argv);              /* featmgr /zip-install <id> <zip> | /zip-uninstall <id>  (zipinst.c, featmgr.exe only) */
BOOL   FmMachinePathAdd(LPCWSTR entry, BOOL probe, DWORD *added, LPWSTR text, DWORD cchText);   /* machine PATH: add a folder, or only say what would be added (zipinst.c) */
BOOL   FmMachinePathRemove(LPCWSTR text);              /* ...and take out the exact text that was added */
BOOL   FmCompFilePath(LPWSTR out, DWORD cch);          /* the component list (components.ini) */
/* The RAPPS online catalog, fetched by featmgr itself: the same address rapps used (rappmgr2.cab), certificate-pinned, the
 * entries (*.txt) extracted into %SystemRoot%\Featmgr\RappsDb\appdb. */
#define FM_RAPPS_DB_URL L"https://rapps.reactos.org/rappmgr2.cab"
BOOL   FmGetRappsDbDir(LPWSTR buf, DWORD cch);         /* ...\Featmgr\RappsDb\appdb */
BOOL   FmBadInstallRoot(LPCWSTR dir);                   /* system / profile folder, ancestor of one, drive root, or "..": never an install directory */
BOOL   FmCanonPath(LPCWSTR in, LPWSTR out, DWORD cch);   /* "X:\..." canonical: separators, 8.3 -> long, no ./../trailing space or dot */
BOOL   FmInstallDirOk(LPCWSTR dir, LPWSTR canon);      /* strictly below Program Files (x86) / LocalAppData\Programs, not protected; canon MAX_PATH */
BOOL   FmGenRegOk(LPCWSTR spec, BOOL tree);             /* a Generate DelReg key: the app's own key under HKCU\Software / HKLM\SOFTWARE */
BOOL   FmDeleteTree(LPCWSTR dir);                      /* recursive delete; a reparse point is removed, never entered */
#define FM_MAX_TREE_NAME 220                           /* the longest name of an archive entry */
BOOL   FmSafeTreeName(LPWSTR name);                    /* archive entry name check ('/' -> '\\'); FALSE: absolute, drive, stream, ".." */
BOOL   FmHasDeviceName(LPCWSTR path);                  /* some component is a DOS device name (NUL, CON, COM1, ..., also "NUL.txt") */
BOOL   FmLinkBelow(LPCWSTR base, LPCWSTR path, BOOL leaf);   /* a reparse point (junction / symlink) in a component of path below base (leaf: the last one too) */
/* folders kept open without FILE_SHARE_DELETE, so that they stay the folders that were checked while something is put into them */
typedef struct _FM_HELDDIRS { UINT count; HANDLE h[MAX_PATH / 2]; } FM_HELDDIRS;
HANDLE FmHoldDir(LPCWSTR dir);                          /* one folder; INVALID_HANDLE_VALUE: a link, or it cannot be opened */
BOOL   FmHeldDirOk(HANDLE h);
BOOL   FmHoldInstallDir(LPCWSTR dir, FM_HELDDIRS *held);   /* every folder of an install directory below its base */
BOOL   FmHeldDirsOk(const FM_HELDDIRS *held);
void   FmReleaseDirs(FM_HELDDIRS *held);
BOOL   FmMakeParents(LPCWSTR base, LPCWSTR rel);
BOOL   FmExtractCab(LPCWSTR cabFile, LPCWSTR outDir, BOOL tree, int *count);   /* CREATE_NEW into a directory the caller made */
HRESULT FmRappsFetchDb(LPCWSTR urlOverride, FILE *log);  /* download + extract; the old entries are replaced only when the new ones are complete */

/* ---- NitroOS shell defaults (shelldefaults.c) ---- */
#define FM_SHELL_ADOPT_BROWSER  0x1   /* Firefox is installed: make it the default browser (machine + current user) */
#define FM_SHELL_FORGET_BROWSER 0x2   /* Firefox is gone: the default browser goes back to Internet Explorer */
/* Make the desktop / Start shortcuts, the Firefox policies and (flags) the default browser match what is installed:
 * PowerShell 7 and Firefox when they are there, Command Prompt otherwise; no Internet Explorer entry. Idempotent. */
void   FmShellDefaults(DWORD flags, FILE *log);
void   FmFirefoxPoliciesIn(LPCWSTR ffDir, FILE *log);   /* merge the Preferences policy into <ffDir>\distribution\policies.json (Scoop firefox) */

/* ---- GUI pieces shared by optfeatures.exe (progwin.c, featwin.c, firstboot.c) ---- */
#define FM_JOB_INSTALL 0
#define FM_JOB_REMOVE  1
typedef struct _FM_JOB { WCHAR id[FM_MAX_ID]; WCHAR name[FM_MAX_NAME]; int action; } FM_JOB;
typedef struct _FM_UIRESULT { int ok, failed, cancelled; BOOL reboot; WCHAR firstError[512]; } FM_UIRESULT;
#define FM_UI_AUTOCLOSE 0x1      /* close by itself a few seconds after a fully successful run (first boot) */
/* The "Installing additional components" window: runs the jobs one after another on a worker thread, with the
 * four steps, an overall bar, "Show details" (a row per component and a live log), Cancel and Try again.
 * Modal over owner (may be NULL). Returns 0 when every job finished, 1 when one failed, 2 when cancelled. */
int    FmRunJobsUI(HWND owner, const FM_JOB *jobs, int n, DWORD flags, LPCWSTR logFile, FM_UIRESULT *res);
int    FmFeatTreeMain(HINSTANCE hInst, LPCWSTR cmd, int nShow);    /* "Turn NitroOS features on or off" */
int    FmFirstBootMain(HINSTANCE hInst, LPCWSTR cmd);              /* optfeatures /firstboot */
int    FmNeedMain(HINSTANCE hInst, LPCWSTR cmd);                   /* optfeatures /need:<id>: ask, then install one feature a program needs */
void   FmLogLine(LPCWSTR logFile, LPCWSTR fmt, ...);               /* UTC-stamped line appended to logFile */
BOOL   FmGetLogDir(LPWSTR buf, DWORD cch);                         /* %SystemRoot%\Featmgr\Logs (created) */

/* Utility: tier/state to display string. */
LPCWSTR FmTierStr(FM_TIER t);
LPCWSTR FmStateStr(FM_STATE s);

#ifdef __cplusplus
}
#endif

#endif /* _FEATMGR_H_ */
