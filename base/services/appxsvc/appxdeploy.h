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
     * control instead of read, so that the test can write into it and delete it (the file system checks the directory's
     * DACL for the caller even with SeRestorePrivilege). Everything else about the owner and the DACL is the service's.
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
 *                              SignedDigest (BINARY), SignerThumbprint, SignerSubject, StagedTime, State (written LAST)
 *     Applications\<AppId>     Executable, DisplayName, Protocols (MULTI_SZ)
 *   Users\<SID>\<FullName>     State, RegisteredTime, Artifacts (MULTI_SZ: "lnk:<file name>", "proto:<scheme>")
 *
 * Every name that becomes a key name is checked here again (appx_valid_name); a display name is only ever a value. A
 * package key without State is not a package (a crash cut the commit): queries say it is not there and recovery
 * deletes it. */
#define APPX_PKG_STAGED             1
#define APPX_PKG_REMOVING           2
#define APPX_USER_REGISTERED        1
#define APPX_USER_PENDING_UNREG     2
#define APPX_USER_REGISTERING       3

struct appx_pkg_commit_info
{
    const WCHAR *full_name;
    const WCHAR *family_name;           /* Name_PublisherId; the service computed both */
    const struct appxrec_package *package;
    const BYTE *digest;                 /* the verified signed digest of the package (DESIGN 2.2 step 4) */
    DWORD digest_length;
    const WCHAR *signer_thumbprint, *signer_subject;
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

/* Deletes the key PARENT\\SUB and everything below it (ERROR_SUCCESS when it is not there) */
DWORD appx_reg_delete_tree(HKEY parent, const WCHAR *sub);

/* ARTIFACTS: a MULTI_SZ of ARTIFACT_BYTES bytes (NULL: keep what is there; with a new key: none) */
DWORD appx_user_set(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name, DWORD state,
                    const WCHAR *artifacts, DWORD artifact_bytes);
/* *ARTIFACTS: a heap copy the caller frees with HeapFree (may be NULL with 0 bytes); ERROR_FILE_NOT_FOUND: no such key */
DWORD appx_user_get(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name, DWORD *state, WCHAR **artifacts,
                    DWORD *artifact_bytes);
DWORD appx_user_delete(const struct appx_env *env, const WCHAR *sid, const WCHAR *full_name);
/* Calls CALLBACK for every SID that has a key for FULL_NAME (all Users\<SID>), with its State */
typedef BOOL (*appx_user_callback)(void *context, const WCHAR *sid, DWORD state);
DWORD appx_pkg_users(const struct appx_env *env, const WCHAR *full_name, appx_user_callback callback, void *context);
/* Calls CALLBACK for every package of SID that has State 2 or 3 (pending cleanup) */
typedef BOOL (*appx_pending_callback)(void *context, const WCHAR *full_name, DWORD state);
DWORD appx_user_pending(const struct appx_env *env, const WCHAR *sid, appx_pending_callback callback, void *context);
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
typedef BOOL (*appx_pkg_enum_callback)(void *context, const struct appx_pkg_info *info);
DWORD appx_pkg_enum(const struct appx_env *env, appx_pkg_enum_callback callback, void *context);

/* ---- registration for one user (DESIGN 2.6), written while impersonating that user ----
 *
 * A Start menu link per application (file name: the display name if it is one file name, else the application id;
 * target the package's executable; System.AppUserModel.ID = <family>!<AppId>) and a protocol key under the user's classes
 * per Protocol (default "URL:<scheme>", "URL Protocol", shell\open\command = "<exe>" "%1"). A protocol key that exists
 * and is not this package's is left alone and the protocol is not registered (the operation still succeeds). What is to
 * be written is recorded in the user's key BEFORE it is written, and what is recorded is deleted at removal only if it is
 * still what this package wrote (the link's AUMID, the key's command). Nothing of a display name, a Parameters attribute,
 * an extension's own Executable or a trigger is used.
 *
 * TOKEN: an impersonation token of the user; every write below the user's hive and profile runs with it set on the
 * thread. TARGET says where those are; appx_user_target_open finds them for TOKEN (HKCU\Software\Classes and the
 * Start Menu\Programs folder), a test builds its own. */
struct appx_user_target
{
    HKEY classes;                       /* the user's Software\Classes, opened with KEY_ALL_ACCESS while impersonating */
    WCHAR programs[MAX_PATH];           /* the user's Start Menu\Programs folder, an absolute path */
};
DWORD appx_user_target_open(HANDLE token, struct appx_user_target *target);
void appx_user_target_close(struct appx_user_target *target);

/* The two halves of appx_op_register and appx_op_remove without the journal: they write and delete the artifacts and the
 * user's key (the steps of the journaled operations). */
DWORD appx_user_register(const struct appx_env *env, HANDLE token, const WCHAR *sid, const WCHAR *full_name,
                         const struct appx_user_target *target);
DWORD appx_user_unregister(const struct appx_env *env, HANDLE token, const WCHAR *sid, const WCHAR *full_name,
                           const struct appx_user_target *target);

/* Journaled: operation OP. Registers the staged package FULL_NAME for SID. ERROR_SUCCESS also when it is registered
 * already. ERROR_FILE_NOT_FOUND: no such package; ERROR_PACKAGES_IN_USE: its removal is pending. */
DWORD appx_op_register(const struct appx_env *env, const GUID *op, HANDLE token, const WCHAR *sid, const WCHAR *full_name,
                       const struct appx_user_target *target);
/* Journaled. Removes the registration of SID (its artifacts, its user key); then, if nothing registers or provisions the
 * package any more, the files (DESIGN 2.9). ALL_USERS (the caller is an elevated administrator): every other user's key
 * is marked pending-unregister first, so the files can go; their artifacts are removed at that user's next call of
 * appx_op_unregister_pending. A package the user has no key for: ERROR_FILE_NOT_FOUND when SID is not registered and
 * ALL_USERS is FALSE. Files in use are renamed away and deleted at the next start; the result is still ERROR_SUCCESS. */
DWORD appx_op_remove(const struct appx_env *env, const GUID *op, HANDLE token, const WCHAR *sid, const WCHAR *full_name,
                     BOOL all_users, const struct appx_user_target *target);
/* Cleans up what a crash or another user's removal left for SID (State 2 and 3 keys): its artifacts under TOKEN, then
 * the key. The artifacts are all the record needs, the package record may be gone already. */
DWORD appx_op_unregister_pending(const struct appx_env *env, HANDLE token, const WCHAR *sid, const struct appx_user_target *target);
/* Removes the package files and record of FULL_NAME when nothing uses it (no key, no Provisioned entry): file phase
 * as DESIGN 2.9. ERROR_PACKAGES_IN_USE when something does. */
DWORD appx_pkg_remove_files(const struct appx_env *env, const WCHAR *full_name);

/* ---- provisioning for all users and the logon registration (step 3a) ----
 *
 * Provision and Deprovision are for an elevated administrator (CALLER_ADMINISTRATOR, the queue's flag): Provision of a
 * standard user ERROR_ACCESS_DENIED (measured 0x80070005), Deprovision APPX_E_ELEVATION_REQUIRED (0x80073D19). Provision
 * takes a FAMILY name: the highest staged package of the family (ERROR_FILE_NOT_FOUND: none), writes Provisioned\<Family>
 * = full name, clears Deprovisioned\<Family> and registers the caller (TOKEN, TARGET) at once; if that fails the
 * provisioning is given back. Deprovision writes Deprovisioned\<Family> then deletes Provisioned\<Family> (success when the
 * family is not provisioned); registrations stay. Journaled (APPXSVC_OP_PROVISION / DEPROVISION, target = the family).
 * The hooks: provision: journal-begun, provision-recorded, provision-stepped, deprovisioned-cleared (+ user-registering,
 * artifacts-written of the registration); deprovision: journal-begun, deprovision-marked, deprovision-deleted.
 *
 * appx_op_register_pending_provisioned: what the per-logon child calls. For the user whose token it is given: first
 * appx_op_unregister_pending, then every provisioned package whose record is staged and of its family, that the user does
 * not have a key for and has not removed (Removed\<SID>\<Family>) and that is not deprovisioned, is registered with
 * appx_op_register (one journal entry each). The first error is returned, the rest are still tried. */
#define APPX_E_ELEVATION_REQUIRED   15641L      /* 0x80073D19 as an HRESULT */
#define APPX_LOGON_MAX              64
DWORD appx_op_provision(const struct appx_env *env, const GUID *op, BOOL caller_administrator, HANDLE token, const WCHAR *sid,
                        const WCHAR *family, const struct appx_user_target *target);
DWORD appx_op_deprovision(const struct appx_env *env, const GUID *op, BOOL caller_administrator, const WCHAR *sid,
                          const WCHAR *family);
DWORD appx_op_register_pending_provisioned(const struct appx_env *env, HANDLE token, const WCHAR *sid,
                                           const struct appx_user_target *target);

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
 * the root, commits the package record, and for ADD registers the caller (TOKEN, TARGET); if that fails and nobody else
 * uses the package, the package this operation staged is removed again. It frees the operation. After a "crash" of the step
 * hook (ERROR_PROCESS_ABORTED) nothing is cleaned and the operation is freed. */
struct appx_add;
struct appx_add_input
{
    DWORD kind;                         /* APPXSVC_OP_ADD or APPXSVC_OP_STAGE */
    const WCHAR *sid;                   /* the caller's SID string (the journal's user) */
    const BYTE *digest;                 /* the verified signed digest of the package file */
    DWORD digest_length;
    const WCHAR *signer_thumbprint, *signer_subject;
};
DWORD appx_add_begin(const struct appx_env *env, const GUID *op, const struct appx_add_input *input, struct appx_add **add);
BOOL appx_add_table(void *add, const struct appxrec_package *package, const struct appxrec_table *table, DWORD *error_code);
BOOL appx_add_file_begin(void *add, DWORD index, DWORD *error_code);
BOOL appx_add_data(void *add, DWORD index, const BYTE *data, DWORD length, DWORD *error_code);
BOOL appx_add_file_end(void *add, DWORD index, DWORD *error_code);
DWORD appx_add_finish(struct appx_add *add, DWORD reader_result, HANDLE token, const struct appx_user_target *target);
void appx_add_abort(struct appx_add *add);
/* NULL before appx_add_table succeeded */
const WCHAR *appx_add_full_name(const struct appx_add *add);
const WCHAR *appx_add_family_name(const struct appx_add *add);
/* The names (exported for the tests and for Find*): the publisher id of a publisher string (13 letters), and the full and
 * family name of a manifest summary. */
DWORD appx_publisher_id(const WCHAR *publisher, WCHAR out[14]);
DWORD appx_package_names(const struct appxrec_package *package, WCHAR *full, DWORD full_units, WCHAR *family, DWORD family_units);

#endif
