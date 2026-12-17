/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the service does with a verified package: write it to disk, register it for a user, remove it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * These functions run in the LocalSystem service. Their input is a package a user chose (names, sizes, bytes) and
 * strings a caller gave: every path component is checked before it is used, a reparse point is never followed, an
 * object is created with its final security (no create-then-restrict window), and nothing here parses package bytes.
 */

#ifndef APPXDEPLOY_H
#define APPXDEPLOY_H

#include "appxhost.h"

/* Where things live. The service passes its own; the tests pass directories of their own. */
struct appx_env
{
    const WCHAR *root;          /* the package root, an absolute DOS path (%ProgramFiles%\WindowsApps); exists, prepared */
    const WCHAR *staging;       /* the staging directory, a directory directly below ROOT that only SYSTEM can write */
    const WCHAR *store;         /* the registry store below HKLM (appx_store_open); NULL: APPX_STORE_ROOT */
    /* Crash simulation for the tests, and nothing else: called at every step of an operation with the step's name;
     * FALSE ends the operation at once with ERROR_PROCESS_ABORTED and without any cleanup, as a killed service would
     * end. The service's env sets it to NULL; no registry value, file, environment variable or call argument reaches it,
     * only a program that builds its own struct appx_env. */
    BOOL (*step_hook)(void *context, const char *step);
    void *step_context;
    /* For the tests, which run as an administrator and not as SYSTEM: the package directory gives the administrators full
     * control instead of read, so that the test can write into it and delete it (the writer creates without backup intent,
     * so the file system checks the directory's DACL for an administrator's process; the delete path uses backup intent). Everything else about the owner and the DACL is the service's.
     * Set only by a program that builds its own struct appx_env: the service's env has FALSE here, constant, and no
     * registry value, file, environment variable, RPC argument or call reaches it. */
    BOOL test_administrators;
};

/* ---- the writer: a verified package, file by file, into the package directory ----
 *
 * One writer is one package. appx_writer_begin creates the directory <STAGING>\{operation-guid}.dir with the package
 * directory's final owner and DACL (DESIGN 2.3.1: owner SYSTEM, protected, SYSTEM full, Administrators, Users and
 * ALL APPLICATION PACKAGES read and execute, inherited by everything below). The sink functions take what the
 * worker's reader gives (struct appxhost_sink: file_begin, data, file_end) and write the files in table order, each
 * created relative to an open handle of its parent with FILE_CREATE and FILE_OPEN_REPARSE_POINT; a name that meets
 * an existing reparse point, or is not what the table says, ends the writer. appx_writer_commit renames the finished
 * directory (no replace, same volume) to <ROOT>\FULL_NAME. appx_writer_abort deletes whatever the writer made.
 *
 * TABLE (and every path in it) must stay valid until commit or abort. FULL_NAME is the package full name the SERVICE
 * computed; the writer refuses anything that is not a single file name of the characters a full name has.
 * [Content_Types].xml is not written (Windows does not keep it); every other footprint part is. The empty directory
 * microsoft.system.package.metadata is created at commit (Windows' own folder; P02).
 *
 * Errors, in *ERROR_CODE of the sinks and as the return value of the others: ERROR_INSTALL_OUT_OF_DISK_SPACE (the disk
 * is full), ERROR_INSTALL_INVALID_PACKAGE (a name the rules refuse), ERROR_INSTALL_FAILED (out of order, more or fewer
 * bytes than the table says, a reparse point met, another system error), ERROR_ALREADY_EXISTS (commit: the package
 * directory is there; the caller decides, DESIGN 2.4), ERROR_CANCELLED never (the caller cancels by calling abort).
 */
struct appx_writer;

DWORD appx_writer_begin(const struct appx_env *env, const GUID *operation, const WCHAR *full_name,
                        const struct appxrec_table *table, struct appx_writer **writer);
BOOL appx_writer_file_begin(void *writer, DWORD index, DWORD *error_code);
BOOL appx_writer_data(void *writer, DWORD index, const BYTE *data, DWORD length, DWORD *error_code);
BOOL appx_writer_file_end(void *writer, DWORD index, DWORD *error_code);
DWORD appx_writer_commit(struct appx_writer *writer);
void appx_writer_abort(struct appx_writer *writer);
/* closes what the writer holds and leaves what it made in place (a crash simulation of the tests; not for the service) */
void appx_writer_abandon(struct appx_writer *writer);
/* the name of the staging directory ("{guid}.dir"), for the journal and the tests */
const WCHAR *appx_writer_name(const struct appx_writer *writer);

/* The Win32 error a system call's NTSTATUS becomes in this service's answers (the disk-full ones become
 * ERROR_INSTALL_OUT_OF_DISK_SPACE). */
DWORD appx_error_from_status(LONG status);

/* ---- deleting ---- */

/* Deletes the directory (or file) NAME directly below the directory PARENT (an absolute DOS path) and everything below
 * it, depth first. A reparse point is deleted as itself and never entered. ERROR_SUCCESS also when it is not there. */
DWORD appx_delete_tree(const WCHAR *parent, const WCHAR *name);
/* A package full name (and a family name, a SID string used as a key name, an application id): letters, digits, '.',
 * '_', '-' and, for a SID, nothing else; not starting with '.'; at most 200 units. */
BOOL appx_valid_name(const WCHAR *name);
/* Renames <ROOT>\FULL_NAME to <STAGING>\{ID}.del (NAME_OUT: that name) without replacing anything; ERROR_FILE_NOT_FOUND:
 * there is no such directory; another error: it stays and the caller deletes in place. */
DWORD appx_dir_retire(const struct appx_env *env, const WCHAR *full_name, const GUID *id, WCHAR name_out[48]);

/* Deletes everything in the staging directory (start-up recovery, DESIGN 2.4.5) and leaves the directory */
DWORD appx_staging_clean(const struct appx_env *env);

/* ---- the package and user records (DESIGN 2.4) ----
 *
 *   Packages\<FullName>        Family, Name, PublisherId, Publisher, Version (QWORD), Architecture, ResourceId, Directory,
 *                              SignedDigest (BINARY), SignerThumbprint, SignerSubject, StagedTime, StagedBy (the SID string of the caller
 *                              who staged it), StagedBytes (QWORD: the sum of the file sizes), State (written LAST)
 *     Applications\<AppId>     Executable, DisplayName, Protocols (MULTI_SZ), Aliases (MULTI_SZ "<alias>|<executable>"),
                              AppListEntry (DWORD, only written as 0: the manifest says "none"; absent: listed)
 *   Users\<SID>\<FullName>     State, RegisteredTime, Artifacts (MULTI_SZ: "lnk:<file name>", "proto:<scheme>", "alias:<name>|<hash>")
 *
 * Every name that becomes a key name is checked here again (appx_valid_name); a display name is only ever a value. A
 * package key without State is not a package (a crash cut the commit): queries say it is not there and recovery
 * deletes it. */
#define APPX_PKG_STAGED             1
#define APPX_PKG_REMOVING           2
#define APPX_USER_REGISTERED        1
#define APPX_USER_PENDING_UNREG     2
#define APPX_USER_REGISTERING       3       /* not written any more (a key cut by a crash is read as 3: a removal) */
#define APPX_USER_PENDING_REG       4       /* the machine part is done, the user's own side is pending */

struct appx_pkg_commit_info
{
    const WCHAR *full_name;
    const WCHAR *family_name;           /* Name_PublisherId; the service computed both */
    const struct appxrec_package *package;
    BOOL manifest_derived;              /* PACKAGE is the service's own summary of the signed manifest: its startup tasks are recorded */
    const BYTE *digest;                 /* the verified signed digest of the package (DESIGN 2.2 step 4) */
    DWORD digest_length;
    const WCHAR *signer_thumbprint, *signer_subject;
    const WCHAR *staged_by;             /* the caller's SID string (a valid one), recorded as StagedBy; NULL: not recorded (older records have none) */
    ULONGLONG staged_bytes;             /* the sum of the file sizes of the package, recorded as StagedBytes */
};

/* ERROR_ALREADY_EXISTS: a record of that full name is there; ERROR_PACKAGES_IN_USE: it is there with State 2 (removal
 * pending); the caller decides with appx_pkg_same_digest */
DWORD appx_pkg_commit(const struct appx_env *env, const struct appx_pkg_commit_info *info);
/* ERROR_FILE_NOT_FOUND when there is no package record with a State. FAMILY gets Family (FAMILY_UNITS units). */
DWORD appx_pkg_query(const struct appx_env *env, const WCHAR *full_name, DWORD *state, ULONGLONG *version, WCHAR *family,
                     DWORD family_units);
/* *SAME: the record's SignedDigest is these bytes (DESIGN 2.4 "Same full name") */
DWORD appx_pkg_same_digest(const struct appx_env *env, const WCHAR *full_name, const BYTE *digest, DWORD length, BOOL *same);
/* Another full name of FAMILY with a higher version: ERROR_PACKAGE_ALREADY_EXISTS (15611, "remove it first"); with a lower
 * one: ERROR_INSTALL_PACKAGE_DOWNGRADE (15622); the record of FULL_NAME itself does not count. */
DWORD appx_pkg_check_family(const struct appx_env *env, const WCHAR *family, ULONGLONG version, const WCHAR *full_name);
DWORD appx_pkg_set_state(const struct appx_env *env, const WCHAR *full_name, DWORD state);
DWORD appx_pkg_delete(const struct appx_env *env, const WCHAR *full_name);
/* *IN_USE: a Users\<SID>\<FullName> key in State 1 (registered; a pending or half-made one does not count) or Provisioned\<Family> = FullName names the package */
DWORD appx_pkg_in_use(const struct appx_env *env, const WCHAR *full_name, const WCHAR *family, BOOL *in_use);
/* *PROVISIONED: Provisioned\<FAMILY> = FULL_NAME (the part of appx_pkg_in_use that the provisioning is) */
DWORD appx_pkg_provisioned(const struct appx_env *env, const WCHAR *full_name, const WCHAR *family, BOOL *provisioned);

/* ---- what a standard user may keep staged, and the sweep of what nobody registered (quota.c) ----
 *
 * A package is charged to the user who staged it (StagedBy) while its State is 1, no user key of it is registered or pending, and no
 * provisioning names it. The charge is worked out from the records every time (no counter in the store). A standard user (not an elevated
 * administrator) that stages a new package is refused with ERROR_INSTALL_OUT_OF_DISK_SPACE beyond APPX_QUOTA_PACKAGES packages or
 * min(APPX_QUOTA_BYTES_MAX, a tenth of the staging volume) bytes, after the packages of that user that are old enough were swept. Records
 * without StagedBy (staged before) are charged to nobody. */
#define APPX_QUOTA_PACKAGES         16
#define APPX_QUOTA_BYTES_MAX        (8ULL * 1024 * 1024 * 1024)
#define APPX_QUOTA_VOLUME_DIVISOR   10
#define APPX_SWEEP_AGE              (7ULL * 24 * 3600 * 10000000ULL)        /* 100 ns units */
#define APPX_SWEEP_PERIOD_MS        (6UL * 3600 * 1000)
#define APPX_SWEEP_BATCH            64
DWORD appx_pkg_charge(const struct appx_env *env, const WCHAR *sid, DWORD *count, ULONGLONG *bytes);
ULONGLONG appx_quota_limit_bytes(const struct appx_env *env);
/* ERROR_SUCCESS, or ERROR_INSTALL_OUT_OF_DISK_SPACE when a package of NEW_BYTES would go beyond the limit of SID (after its own old packages were swept) */
DWORD appx_quota_check(const struct appx_env *env, const WCHAR *sid, ULONGLONG new_bytes);
/* Removes (through the removal path of appx_pkg_remove_files) at most MAX packages that are staged, older than APPX_SWEEP_AGE (a record with no
 * time counts as old, a time in the future as new), that no user has registered or has pending in any way, that no provisioning names and that
 * no journal entry names. ONLY_SID: only packages that this user staged; NULL: all. STOP: a handle that ends the pass when it is set (may be
 * NULL). The caller holds the lock every operation runs under. Hooks: sweep-begun, sweep-removed (after each), sweep-done. */
DWORD appx_sweep(const struct appx_env *env, const WCHAR *only_sid, DWORD max, HANDLE stop, DWORD *removed);

/* Deletes the key PARENT\\SUB and everything below it (ERROR_SUCCESS when it is not there) */
DWORD appx_reg_delete_tree(HKEY parent, const WCHAR *sub);

/* ARTIFACTS: a MULTI_SZ of ARTIFACT_BYTES bytes (NULL: keep what is there; with a new key: none) */
DWORD appx_user_set(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name, DWORD state,
                    const WCHAR *artifacts, DWORD artifact_bytes);
/* *ARTIFACTS: a heap copy the caller frees with HeapFree (may be NULL with 0 bytes); ERROR_FILE_NOT_FOUND: no such key */
DWORD appx_user_get(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name, DWORD *state, WCHAR **artifacts,
                    DWORD *artifact_bytes);
DWORD appx_user_delete(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name);
/* Makes Registered\<SID>\<FullName> exist for exactly the Users keys in State 1 (the service's start) */
DWORD appx_registered_sync(const struct appx_env *env);
/* Calls CALLBACK for every SID that has a key for FULL_NAME (all Users\<SID>), with its State */
typedef BOOL (*appx_user_callback)(void *context, const WCHAR *sid, DWORD state);
DWORD appx_pkg_users(const struct appx_env *env, const WCHAR *full_name, appx_user_callback callback, void *context);
/* The same walk for a decision that must not miss a holder (the uninstall's choice of all users, and the file phase's "does anyone still use
 * the package"): a user key or package key that exists but cannot be opened is reported as a registered user. The walks that list, sweep or
 * mark users keep appx_pkg_users: a user that cannot be read is not listed and cannot be marked. */
DWORD appx_pkg_users_closed(const struct appx_env *env, const WCHAR *full_name, appx_user_callback callback, void *context);
/* Calls CALLBACK for every package key of SID, with its State (1 registered, 4 registration pending, 2 removal pending) */
typedef BOOL (*appx_pending_callback)(void *context, const WCHAR *full_name, DWORD state);
DWORD appx_user_keys(const struct appx_env *env, const WCHAR *sid, appx_pending_callback callback, void *context);
/* The Provisioned values the tests (and the provisioning step, later) write */
DWORD appx_provisioned_set(const struct appx_env *env, const WCHAR *family, const WCHAR *full_name);
/* ERROR_FILE_NOT_FOUND: the family is not provisioned */
DWORD appx_provisioned_get(const struct appx_env *env, const WCHAR *family, WCHAR *full_name, DWORD units);
DWORD appx_provisioned_delete(const struct appx_env *env, const WCHAR *family);       /* ERROR_SUCCESS when it is not there */
typedef BOOL (*appx_provisioned_callback)(void *context, const WCHAR *family, const WCHAR *full_name);
DWORD appx_provisioned_enum(const struct appx_env *env, appx_provisioned_callback callback, void *context);
/* Deprovisioned\<Family> = the time (a later Stage of the family is not registered for new users) */
DWORD appx_deprovisioned_set(const struct appx_env *env, const WCHAR *family);
DWORD appx_deprovisioned_get(const struct appx_env *env, const WCHAR *family, BOOL *present);
DWORD appx_deprovisioned_delete(const struct appx_env *env, const WCHAR *family);
/* Removed\<SID>: the families a user removed from the provisioned set; the logon registration skips them */
DWORD appx_removed_set(const struct appx_env *env, const WCHAR *sid, const WCHAR *family);
DWORD appx_removed_get(const struct appx_env *env, const WCHAR *sid, const WCHAR *family, BOOL *present);
DWORD appx_removed_delete(const struct appx_env *env, const WCHAR *sid, const WCHAR *family);

/* Every package record that has a State (at most APPX_ENUM_MAX; the callback may change the store) */
#define APPX_ENUM_MAX 1024
struct appx_pkg_info
{
    WCHAR full_name[260], family[260];
    DWORD state;                        /* APPX_PKG_* */
    ULONGLONG version;
};
/* everything a query tells about a package record (strings cut at the sizes; ERROR_FILE_NOT_FOUND: no record with a State) */
struct appx_pkg_details
{
    WCHAR full_name[260], family[260], name[260], publisher[512], publisher_id[16], resource_id[100];
    DWORD state, architecture;          /* APPX_PKG_*, APPXPKG_ARCH_* */
    ULONGLONG version, staged_time;     /* version: four 16-bit parts; staged_time: a FILETIME */
};
DWORD appx_pkg_details(const struct appx_env *env, const WCHAR *full_name, struct appx_pkg_details *details);
/* Calls CALLBACK for every package of SID with its State in the user's key (1, 2 or 3), at most APPX_ENUM_MAX */
DWORD appx_user_packages(const struct appx_env *env, const WCHAR *sid, appx_pending_callback callback, void *context);
typedef BOOL (*appx_pkg_enum_callback)(void *context, const struct appx_pkg_info *info);
DWORD appx_pkg_enum(const struct appx_env *env, appx_pkg_enum_callback callback, void *context);

/* ---- the machine part and the user part (EARLY-R37-IFACE4) ----
 *
 * The service never impersonates. The MACHINE part runs in the service as SYSTEM and writes only the store: the package
 * records, and Users\<SID>\<FullName> with a State: 1 registered, 4 registration pending (the user's own side is still to
 * do), 2 removal pending (the user's own side is still to go). Nothing machine-side trusts what the user side writes or
 * reports (identity, capabilities and the holders that keep the files all come from the machine records); the report
 * changes only the caller's own pending key. Users\<SID> has no access for the user: the service answers "my keys" for the
 * caller's SID (appx_user_keys, over RPC in the wiring).
 *
 * The USER part, appx_user_sync, runs in the user's own process with the user's own token: HKCU\Software\Classes (protocol
 * keys), the user's Start menu folder and HKCU\Software\Nitro\Appx\Registrations (what it wrote, recorded before each
 * write). It writes nothing else. Idempotent and crash-safe.
 *
 * TARGET: where the user's things are, opened in the calling thread as the current user (no impersonation inside). */
struct appx_user_target
{
    HKEY classes;                       /* the user's Software\Classes */
    HKEY records;                       /* the user's Software\Nitro\Appx\Registrations: the record of what the user part wrote */
    WCHAR programs[MAX_PATH];           /* the user's Start Menu\Programs folder, an absolute path */
    WCHAR apps[MAX_PATH];               /* the user's %LOCALAPPDATA%\Microsoft\WindowsApps (execution aliases); empty: none are made */
};
DWORD appx_user_target_open(struct appx_user_target *target);
void appx_user_target_close(struct appx_user_target *target);

/* what the user part learns from the machine and tells it: LIST calls back for every key of the caller's own SID with its
 * State; REPORT says the user side of FULL_NAME is done (OUTCOME) */
#define APPX_REPORT_REGISTERED      1
#define APPX_REPORT_REMOVED         2
struct appx_user_channel
{
    DWORD (*list)(void *context, appx_pending_callback callback, void *callback_context);
    DWORD (*report)(void *context, const WCHAR *full_name, DWORD outcome);
    void *context;
};
/* appx_user_sync: for every own key: 4 -> registers (link, protocols), reports REGISTERED; 1 -> checks the registration is
 * still there and repairs it (the logon function runs this for every user whether anything is pending or not); 2 or
 * anything else -> removes what the user's own record says it wrote (only what is still what was written), reports REMOVED.
 * Packages the machine does not hold as staged are skipped. The first error is returned, the rest are still tried. */
DWORD appx_user_sync(const struct appx_env *env, const WCHAR *sid, const struct appx_user_target *target,
                     const struct appx_user_channel *channel);

/* The machine part of "report": only the key of SID itself. REGISTERED: State 4 becomes 1 (a package that is staged); REMOVED:
 * a key that is not a holder (not 1, not 4) is deleted. Anything else is ignored (ERROR_SUCCESS); a key is never created. */
DWORD appx_machine_report(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name, DWORD outcome);

/* Journaled: operation OP. The machine part of registering the staged package FULL_NAME for SID: its key in State 4 (a key in
 * State 1 or 4 stays). ERROR_FILE_NOT_FOUND: no such package; ERROR_PACKAGES_IN_USE: its removal is pending. */
DWORD appx_op_register(const struct appx_env *env, const GUID *op, const WCHAR *sid, const WCHAR *full_name,
                       BOOL caller_administrator);
/* Journaled. ALL_USERS is for an elevated administrator only: the CALLER (the RPC wiring) must gate it with appx_caller_may.
 * The machine part of removing the registration of SID: its key goes to State 2; then, if nothing holds
 * (State 1 or 4) or provisions the package any more, the files (DESIGN 2.9). ALL_USERS (the caller is an elevated
 * administrator): every other user's key goes to State 2 too and the Provisioned entry goes; their own sides are cleaned at
 * their next appx_user_sync. A package the user has no key for: ERROR_FILE_NOT_FOUND when ALL_USERS is FALSE. Files in use
 * are renamed away and deleted at the next start; the result is still ERROR_SUCCESS. */
DWORD appx_op_remove(const struct appx_env *env, const GUID *op, const WCHAR *sid, const WCHAR *full_name, BOOL all_users,
                     BOOL caller_administrator);   /* both: a package with extras needs an elevated administrator (APPX_E_ELEVATION_REQUIRED) */
/* The removal of an uninstall (Programs and Features): for an elevated administrator whom no other user shares the package with (no other key
 * in State 1 or 4; a key marked for removal and a Removed marker hold nothing) it is the removal for all users, so the Provisioned entry,
 * the files, the service and the rules go; for anybody else, and for an administrator while another user holds the package, it is
 * appx_op_remove for the caller only, with every rule of that call. The decision and the removal are one queue step. */
DWORD appx_op_uninstall(const struct appx_env *env, const GUID *op, const WCHAR *sid, const WCHAR *full_name, BOOL caller_administrator);
/* Removes the package files and record of FULL_NAME when nothing uses it (no key, no Provisioned entry): file phase
 * as DESIGN 2.9. ERROR_PACKAGES_IN_USE when something does. */
DWORD appx_pkg_remove_files(const struct appx_env *env, const WCHAR *full_name);

/* ---- provisioning for all users and the logon registration (step 3a) ----
 *
 * Provision and Deprovision are for an elevated administrator (CALLER_ADMINISTRATOR, the queue's flag): Provision of a
 * standard user ERROR_ACCESS_DENIED (measured 0x80070005), Deprovision APPX_E_ELEVATION_REQUIRED (0x80073D19). Provision
 * takes a FAMILY name: the highest staged package of the family (APPX_E_PACKAGE_NOT_FOUND 0x80073CF1: none, W37-06; Deprovision
 * of a family that is not provisioned gives the same to an administrator and to a standard user, before the elevation check), writes Provisioned\<Family>
 * = full name, clears Deprovisioned\<Family> and gives the caller a registration key (State 4: the caller's user part follows) at once; if that fails the
 * provisioning is given back. Deprovision writes Deprovisioned\<Family> then deletes Provisioned\<Family> (success when the
 * family is not provisioned); registrations stay. Journaled (APPXSVC_OP_PROVISION / DEPROVISION, target = the family).
 * The hooks: provision: journal-begun, provision-recorded, provision-stepped, deprovisioned-cleared ; deprovision: journal-begun, deprovision-marked, deprovision-deleted.
 *
 * appx_machine_logon: the machine part of the per-logon function (the user part is appx_user_sync, which the child runs
 * after it, for every user, pending or not). For SID: every provisioned package whose record is staged and of its family,
 * that SID has no key for and has not removed (Removed\<SID>\<Family>) and that is not deprovisioned, gets a key in State 4
 * with appx_op_register (one journal entry each). Never touches another SID. The first error is returned, the rest are
 * still tried. */
#define APPX_E_ELEVATION_REQUIRED   15641L      /* 0x80073D19 as an HRESULT */
#define APPX_E_PACKAGE_NOT_FOUND    15601L      /* 0x80073CF1: a family not staged (Provision) or not provisioned (Deprovision), W37-06 */
#define APPX_LOGON_MAX              64
DWORD appx_op_provision(const struct appx_env *env, const GUID *op, BOOL caller_administrator, const WCHAR *sid,
                        const WCHAR *family);
DWORD appx_op_deprovision(const struct appx_env *env, const GUID *op, BOOL caller_administrator, const WCHAR *sid,
                          const WCHAR *family);
DWORD appx_machine_logon(const struct appx_env *env, const WCHAR *sid);

/* ---- the package's machine-wide parts (step 3c, extras.c; note EARLY-R37-3C.md) ----
 *
 * A package with a service or firewall rules is installed (Stage or Add) only for an elevated administrator
 * (appx_add_input.caller_administrator); a standard user gets APPX_E_ELEVATION_REQUIRED from appx_add_table before anything is
 * written. What the package will make is recorded in its package record (values Services, FirewallRules, StartupTasks, as
 * MULTI_SZ) with the record; after the record is committed appx_extras_install makes it: a service per record (image path
 * "<root>\<full name>\<exe>", Manual or Disabled, the declared account), a rule per record through INetFwPolicy2 (the
 * program only). A service name that exists fails the install (ERROR_SERVICE_EXISTS, before anything is written, and again
 * at CreateService); the package is then removed again. appx_extras_remove (called by the file phase before the files go) deletes
 * what is still the recorded thing and nothing else. Startup tasks are recorded and never run.
 * Hooks: service-created, rule-added, add-extras-installed, extras-removed. */
DWORD appx_extras_precheck(const struct appx_env *env, const struct appxrec_package *package);
DWORD appx_extras_install(const struct appx_env *env, const WCHAR *full_name);
DWORD appx_extras_remove(const struct appx_env *env, const WCHAR *full_name);
/* starts the package's auto-start services after a registration (a failure is not reported) */
void appx_extras_start(const struct appx_env *env, const WCHAR *full_name);
/* A package that is staged already is added again (same digest) with its signed manifest read by the service: the extras record the package
 * has must be the one DERIVED gives. When it is not, only what differs is changed: what the old record has and the manifest does not
 * declare is removed (administrator only: APPX_E_ELEVATION_REQUIRED before anything is touched, a standard user never removes a
 * machine-wide service or rule), the record is rewritten and what it names is made (a rule with other ports is made again, a service that
 * is unchanged is left running). OP's journal entry is set to APPX_JSTEP_RECONCILE first, so a cut is finished by appx_recover through
 * appx_extras_converge, and a failure writes the old record back. Hooks: extras-reconcile-begun, extras-reconcile-removed, extras-reconciled. */
#define APPX_JSTEP_RECONCILE 8
DWORD appx_extras_reconcile(const struct appx_env *env, const WCHAR *full_name, const struct appxrec_package *derived, BOOL administrator,
                            const GUID *op);
/* the machine is made what the record says (safe to repeat) */
DWORD appx_extras_converge(const struct appx_env *env, const WCHAR *full_name);
BOOL appx_extras_present(const struct appx_env *env, const WCHAR *full_name);

/* ---- the queries (step 3b) ----
 *
 * appx_find answers one query for a caller (CALLER_SID, CALLER_ADMINISTRATOR: the queue's values). KIND:
 *   APPX_FIND_ALL        every package: administrator only (ERROR_ACCESS_DENIED, measured P24)
 *   APPX_FIND_USER       VALUE = a SID: the packages that user has (State 1 or 2); another user's SID needs an
 *                        administrator (ERROR_ACCESS_DENIED, measured P24); the answer lists that user only
 *   APPX_FIND_FAMILY     VALUE = a family name; APPX_FIND_FULL_NAME: VALUE = a full name (no match: success, no call)
 * What a caller sees is in find.c (a standard user: own packages through APPX_FIND_USER only; W37-07). Packages in State 2
 * are never listed. CALLBACK returns FALSE to stop. The struct appx_found is valid during the call only. */
#define APPX_FIND_ALL           1
#define APPX_FIND_USER          2
#define APPX_FIND_FAMILY        3
#define APPX_FIND_FULL_NAME     4
#define APPX_FIND_MAX_USERS     16
struct appx_find_query
{
    DWORD kind;
    const WCHAR *value;
    const WCHAR *caller_sid;
    BOOL caller_administrator;
};
struct appx_found_user
{
    WCHAR sid[190];
    DWORD state;                        /* APPX_USER_REGISTERED or APPX_USER_PENDING_UNREG */
};
struct appx_found
{
    struct appx_pkg_details details;
    BOOL provisioned;                   /* Provisioned\<Family> names this package */
    DWORD user_count;                   /* all that the caller may see; users[] has the first APPX_FIND_MAX_USERS */
    struct appx_found_user users[APPX_FIND_MAX_USERS];
};
typedef BOOL (*appx_find_callback)(void *context, const struct appx_found *found);
DWORD appx_find(const struct appx_env *env, const struct appx_find_query *query, appx_find_callback callback, void *context);
/* The provisioned families and their packages: administrator only (ERROR_ACCESS_DENIED; measured W37-07a/b) */
DWORD appx_find_provisioned(const struct appx_env *env, BOOL caller_administrator, appx_provisioned_callback callback, void *context);

/* ---- start-up recovery (DESIGN 2.4.5) ----
 * The journal entries (an add before its commit is undone, a removal after it finished, a registration cut in the
 * middle marks its user key pending), the packages in State 2, the staging directory, and the package directories that no
 * record names (listed under Orphans, never deleted). */
DWORD appx_recover(const struct appx_env *env);

/* ---- Stage and Add (DESIGN 2.2 steps 6-8, 2.4) ----
 *
 * The staging pipeline's table step calls appx_add_table with the worker's manifest summary and file table (which the
 * records reader has checked), the file sinks pass the bytes on, and appx_add_finish ends the operation after the reader
 * returned. appx_add_table computes the package full name and the family name from the manifest (the service never takes
 * a name from the worker's text), refuses a higher version of an installed family (15611) and a lower one (15622), reuses
 * a staged package with the same signed digest and refuses another digest under the same full name (15611-class
 * ERROR_PACKAGE_ALREADY_EXISTS), and writes the journal entry (kind ADD or STAGE, target the full name, the caller's SID).
 * The sink functions have the signatures of struct appxhost_sink with the struct appx_add as the context. PACKAGE and TABLE
 * stay valid until appx_add_finish or appx_add_abort returns (they belong to the reader's state).
 *
 * appx_add_finish(READER_RESULT = what the reader returned): on an error, aborts. Else renames the finished directory into
 * the root, commits the package record, and for ADD gives the caller a key in State 4; if that fails and nobody else
 * uses the package, the package this operation staged is removed again. It frees the operation. After a "crash" of the step
 * hook (ERROR_PROCESS_ABORTED) nothing is cleaned and the operation is freed. */
struct appx_add;
struct appxpkg_manifest;
struct appx_add_input
{
    DWORD kind;                         /* APPXSVC_OP_ADD or APPXSVC_OP_STAGE */
    const WCHAR *sid;                   /* the caller's SID string (the journal's user) */
    const BYTE *digest;                 /* the verified signed digest of the package file */
    DWORD digest_length;
    const WCHAR *signer_thumbprint, *signer_subject;
    BOOL caller_administrator;          /* the queue's flag: an elevated administrator (needed for a package with a service or firewall rules) */
};
DWORD appx_add_begin(const struct appx_env *env, const GUID *op, const struct appx_add_input *input, struct appx_add **add);
/* The signed manifest, parsed by the service itself (manifesttie.c): MANIFEST is the summary of the manifest bytes the pipeline has tied to
 * the signature, PACKAGE the worker's. ERROR_INSTALL_INVALID_PACKAGE when the manifest does not make a summary or when the two differ in
 * any field. Call it before appx_add_table; from then on the package is the one made from MANIFEST: its needs-elevation flag, its services,
 * firewall rules and startup tasks are recorded from it and nothing of those is taken from the worker. Without this call (the manifest could
 * not be read) a package with a service, firewall rules or a service capability is refused by appx_add_table and no startup task is recorded. */
DWORD appx_add_manifest(struct appx_add *add, const struct appxpkg_manifest *manifest, const struct appxrec_package *package);
BOOL appx_add_table(void *add, const struct appxrec_package *package, const struct appxrec_table *table, DWORD *error_code);
BOOL appx_add_file_begin(void *add, DWORD index, DWORD *error_code);
BOOL appx_add_data(void *add, DWORD index, const BYTE *data, DWORD length, DWORD *error_code);
BOOL appx_add_file_end(void *add, DWORD index, DWORD *error_code);
DWORD appx_add_finish(struct appx_add *add, DWORD reader_result);
void appx_add_abort(struct appx_add *add);
/* NULL before appx_add_table succeeded */
const WCHAR *appx_add_full_name(const struct appx_add *add);
const WCHAR *appx_add_family_name(const struct appx_add *add);
/* The names (exported for the tests and for Find*): the publisher id of a publisher string (13 letters), and the full and
 * family name of a manifest summary. */
DWORD appx_publisher_id(const WCHAR *publisher, WCHAR out[14]);
DWORD appx_package_names(const struct appxrec_package *package, WCHAR *full, DWORD full_units, WCHAR *family, DWORD family_units);

#endif
