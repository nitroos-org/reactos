/*
 * Implementation of the Microsoft Installer (msi.dll)
 *
 * Copyright 2005 Aric Stewart for CodeWeavers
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

/*
 * Actions dealing with files:
 *
 * InstallFiles
 * DuplicateFiles
 * MoveFiles
 * PatchFiles
 * RemoveDuplicateFiles
 * RemoveFiles
 */

#include <stdarg.h>

#define COBJMACROS

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "fdi.h"
#include "msi.h"
#include "msidefs.h"
#include "msipriv.h"
#include "winuser.h"
#include "winreg.h"
#include "shlwapi.h"
#include "patchapi.h"
#include "aclapi.h"
#include "sddl.h"
#include "wine/debug.h"
#ifdef __REACTOS__
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/cmfuncs.h>
#else
#include "winternl.h"
#endif

WINE_DEFAULT_DEBUG_CHANNEL(msi);

BOOL msi_get_temp_file_name( MSIPACKAGE *package, const WCHAR *tmp_path, const WCHAR *prefix, WCHAR *tmp_filename )
{
    BOOL ret;
    msi_disable_fs_redirection( package );
    ret = GetTempFileNameW( tmp_path, prefix, 0, tmp_filename );
    msi_revert_fs_redirection( package );
    return ret;
}

HANDLE msi_create_file( MSIPACKAGE *package, const WCHAR *filename, DWORD access, DWORD sharing, DWORD creation,
                        DWORD flags )
{
    HANDLE handle;
    msi_disable_fs_redirection( package );
    handle = CreateFileW( filename, access, sharing, NULL, creation, flags, NULL );
    msi_revert_fs_redirection( package );
    return handle;
}

BOOL msi_copy_file( MSIPACKAGE *package, const WCHAR *src, const WCHAR *dst, BOOL fail_if_exists )
{
    BOOL ret;
    msi_disable_fs_redirection( package );
    ret = CopyFileW( src, dst, fail_if_exists );
    msi_revert_fs_redirection( package );
    return ret;
}

BOOL msi_delete_file( MSIPACKAGE *package, const WCHAR *filename )
{
    BOOL ret;
    msi_disable_fs_redirection( package );
    ret = DeleteFileW( filename );
    msi_revert_fs_redirection( package );
    return ret;
}

/* Undo log for a failed install: what the install script created, replaced or moved.
   Entries are appended as the install script does the work and replayed in reverse order
   when the install fails or is cancelled (msi_rollback_finish).  The standard actions with an
   inverse are rolled back by the ROLLBACK script, this covers what has none (InstallFiles,
   CreateFolders, MoveFiles, PatchFiles) and what the script cannot know: the registry keys
   WriteRegistryValues created and the values it overwrote. */
enum rollback_type
{
    ROLLBACK_FILE_CREATED,
    ROLLBACK_FILE_REPLACED,
    ROLLBACK_DIR_CREATED,
    ROLLBACK_FILE_MOVED,    /* path = source, backup = destination */
    ROLLBACK_KEY_CREATED,   /* root, path = subkey, view */
    ROLLBACK_VALUE_SET,     /* root, path = subkey, view, name, previous value */
    ROLLBACK_ASSEMBLY_INSTALLED, /* path = display name, comp: a side-by-side assembly the store did not have */
    ROLLBACK_KEY_SNAPSHOT   /* root, path = subkey, view, had_value = the key existed, tree: its values and subkeys */
};

/* A registry key as it was: its values and its subkeys, the subkeys the same way */
struct reg_value
{
    WCHAR *name;
    DWORD type;
    BYTE *data;
    DWORD size;
};

struct reg_node
{
    struct reg_value *values;
    DWORD nvalues;
    WCHAR **names;
    struct reg_node **subs;
    DWORD nsubs;
};

/* A directory as the file system knows it (volume and file index), whatever path leads to it */
struct dir_id
{
    BOOL known;
    DWORD serial;
    ULONGLONG index;
};

struct rollback_entry
{
    struct list entry;
    enum rollback_type type;
    WCHAR *path;
    WCHAR *backup;
    struct dir_id dir;      /* the directory path is in (ROLLBACK_DIR_CREATED: the directory itself) */
    struct dir_id dir2;     /* ROLLBACK_FILE_MOVED: the directory backup is in */
    HKEY root;
    REGSAM view;
    WCHAR *name;
    DWORD reg_type;
    BYTE *data;
    DWORD data_size;
    BOOL had_value;
    BOOL in_config;         /* ROLLBACK_FILE_REPLACED: the backup is a name in the protected backup folder */
    DWORD attrs;            /* in_config: the attributes the file had */
    PSECURITY_DESCRIPTOR sd; /* in_config: the access list the file had, given back with it */
    MSICOMPONENT *comp;     /* ROLLBACK_ASSEMBLY_INSTALLED */
    struct reg_node *tree;  /* ROLLBACK_KEY_SNAPSHOT */
};

/* The undo and the clean-up of stale backups act in directories that a user may be able to change (an install target
   that the user can write), as the installer's identity. They do not follow a junction or a link that was put in
   place after the install recorded a file: the directory is opened and checked first (the undo: it must be the
   directory the install recorded; the clean-up: it must be reached from the drive without any reparse point), and the
   file is opened relative to that handle without following a reparse point of its own. A directory that fails the
   check is left alone. */
static HANDLE open_parent_dir( MSIPACKAGE *package, const WCHAR *path, const WCHAR **leaf )
{
    const WCHAR *p = wcsrchr( path, '\\' );
    WCHAR *dir;
    HANDLE h;

    if (!p || p == path || !p[1]) return INVALID_HANDLE_VALUE;
    if (!(dir = malloc( (p - path + 2) * sizeof(WCHAR) ))) return INVALID_HANDLE_VALUE;
    memcpy( dir, path, (p - path + 1) * sizeof(WCHAR) );
    dir[p - path + 1] = 0;
    msi_disable_fs_redirection( package );
    h = CreateFileW( dir, FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                     FILE_FLAG_BACKUP_SEMANTICS, NULL );
    msi_revert_fs_redirection( package );
    free( dir );
    *leaf = p + 1;
    return h;
}

static BOOL get_dir_id( HANDLE h, struct dir_id *id )
{
    BY_HANDLE_FILE_INFORMATION info;

    id->known = FALSE;
    if (!GetFileInformationByHandle( h, &info ) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return FALSE;
    id->serial = info.dwVolumeSerialNumber;
    id->index = ((ULONGLONG)info.nFileIndexHigh << 32) | info.nFileIndexLow;
    id->known = TRUE;
    return TRUE;
}

/* When a file is recorded: the directory its path is in now */
static void record_parent_dir( MSIPACKAGE *package, const WCHAR *path, struct dir_id *id )
{
    const WCHAR *leaf;
    HANDLE h = open_parent_dir( package, path, &leaf );

    id->known = FALSE;
    if (h == INVALID_HANDLE_VALUE) return;
    get_dir_id( h, id );
    CloseHandle( h );
}

/* For the undo: the directory path is in, only when it is still the recorded one */
static HANDLE open_recorded_dir( MSIPACKAGE *package, const WCHAR *path, const struct dir_id *id, const WCHAR **leaf )
{
    struct dir_id now;
    HANDLE h;

    if (!id->known) return INVALID_HANDLE_VALUE;
    if ((h = open_parent_dir( package, path, leaf )) == INVALID_HANDLE_VALUE) return h;
    if (get_dir_id( h, &now ) && now.serial == id->serial && now.index == id->index) return h;
    WARN("%s is no longer in the directory the install used: left alone\n", debugstr_w(path));
    CloseHandle( h );
    return INVALID_HANDLE_VALUE;
}

/* For the clean-up: the directory of a drive path, reached without passing a reparse point */
static HANDLE open_dir_no_reparse( const WCHAR *path, const WCHAR **leaf )
{
    WCHAR root[] = L"\\??\\X:\\";
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    FILE_BASIC_INFORMATION basic;
    const WCHAR *p, *next;
    HANDLE dir, sub;
    NTSTATUS status;
    size_t len;

    if (!((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) || path[1] != ':' ||
        path[2] != '\\')
        return INVALID_HANDLE_VALUE;
    root[4] = path[0];
    RtlInitUnicodeString( &name, root );
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, NULL, NULL );
    if (NtOpenFile( &dir, FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attr, &io,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT ))
        return INVALID_HANDLE_VALUE;
    for (p = path + 3; (next = wcschr( p, '\\' )); p = next + 1)
    {
        len = next - p;
        if (!len || len > 255 || (p[0] == '.' && (len == 1 || (len == 2 && p[1] == '.')))) break;
        name.Buffer = (WCHAR *)p;
        name.Length = name.MaximumLength = len * sizeof(WCHAR);
        InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, dir, NULL );
        status = NtOpenFile( &sub, FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attr, &io,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT );
        NtClose( dir );
        if (status) return INVALID_HANDLE_VALUE;
        dir = sub;
        if (NtQueryInformationFile( dir, &io, &basic, sizeof(basic), FileBasicInformation ) ||
            (basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            break;
    }
    if (next || !*p)
    {
        WARN("%s is not reached without a reparse point: left alone\n", debugstr_w(path));
        NtClose( dir );
        return INVALID_HANDLE_VALUE;
    }
    *leaf = p;
    return dir;
}

/* A name in a directory, without following a reparse point of its own */
static NTSTATUS open_in_dir( HANDLE dir, const WCHAR *leaf, ACCESS_MASK access, ULONG options, HANDLE *file )
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;

    if (!*leaf || wcschr( leaf, '\\' )) return STATUS_OBJECT_NAME_INVALID;
    RtlInitUnicodeString( &name, leaf );
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, dir, NULL );
    return NtOpenFile( file, access | SYNCHRONIZE, &attr, &io, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       options | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT );
}

/* What the install wrote or copied: a plain file with one name (not a directory, not a reparse point, not a file
   that has other names elsewhere) */
static BOOL is_own_file( HANDLE file )
{
    FILE_BASIC_INFORMATION basic;
    FILE_STANDARD_INFORMATION std;
    IO_STATUS_BLOCK io;

    if (NtQueryInformationFile( file, &io, &basic, sizeof(basic), FileBasicInformation ) ||
        (basic.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return FALSE;
    if (NtQueryInformationFile( file, &io, &std, sizeof(std), FileStandardInformation )) return FALSE;
    return !std.Directory && std.NumberOfLinks == 1;
}

static void set_normal_attributes( HANDLE file )
{
    FILE_BASIC_INFORMATION basic;
    IO_STATUS_BLOCK io;

    memset( &basic, 0, sizeof(basic) );
    basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    NtSetInformationFile( file, &io, &basic, sizeof(basic), FileBasicInformation );
}

static NTSTATUS delete_by_handle( HANDLE file )
{
    FILE_DISPOSITION_INFORMATION disp;
    IO_STATUS_BLOCK io;

    disp.DeleteFile = TRUE;
    return NtSetInformationFile( file, &io, &disp, sizeof(disp), FileDispositionInformation );
}

/* Delete a file the install wrote, in a checked directory */
static NTSTATUS delete_own_file( HANDLE dir, const WCHAR *leaf )
{
    NTSTATUS status;
    HANDLE file;

    status = open_in_dir( dir, leaf, DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, FILE_NON_DIRECTORY_FILE,
                          &file );
    if (status) return status;
    if (is_own_file( file ))
    {
        set_normal_attributes( file );
        status = delete_by_handle( file );
    }
    else status = STATUS_OBJECT_TYPE_MISMATCH;
    NtClose( file );
    return status;
}

/* Give file the name leaf in directory dir */
static NTSTATUS rename_into( HANDLE file, HANDLE dir, const WCHAR *leaf, BOOL replace )
{
    ULONG len = wcslen( leaf ) * sizeof(WCHAR), size = FIELD_OFFSET( FILE_RENAME_INFORMATION, FileName ) + len;
    FILE_RENAME_INFORMATION *info;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    if (!(info = calloc( 1, size ))) return STATUS_NO_MEMORY;
    info->ReplaceIfExists = replace;
    info->RootDirectory = dir;
    info->FileNameLength = len;
    memcpy( info->FileName, leaf, len );
    status = NtSetInformationFile( file, &io, info, size, FileRenameInformation );
    free( info );
    return status;
}

/* A move back to another volume: copy the data and the attributes into a new file, then delete the moved one */
static NTSTATUS copy_back( HANDLE file, HANDLE dir, const WCHAR *leaf )
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    FILE_BASIC_INFORMATION basic;
    HANDLE out;
    NTSTATUS status;
    BYTE *buf;
    DWORD got, put;
    BOOL ok = TRUE;

    if (NtQueryInformationFile( file, &io, &basic, sizeof(basic), FileBasicInformation )) return STATUS_UNSUCCESSFUL;
    if (!(buf = malloc( 65536 ))) return STATUS_NO_MEMORY;
    RtlInitUnicodeString( &name, leaf );
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, dir, NULL );
    status = NtCreateFile( &out, GENERIC_WRITE | DELETE | SYNCHRONIZE, &attr, &io, NULL, FILE_ATTRIBUTE_NORMAL, 0,
                           FILE_CREATE, FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT |
                           FILE_SYNCHRONOUS_IO_NONALERT | FILE_SEQUENTIAL_ONLY, NULL, 0 );
    if (status)
    {
        free( buf );
        return status;
    }
    while (ok && (ok = ReadFile( file, buf, 65536, &got, NULL )) && got)
        ok = WriteFile( out, buf, got, &put, NULL ) && put == got;
    free( buf );
    if (ok) ok = !NtSetInformationFile( out, &io, &basic, sizeof(basic), FileBasicInformation );
    if (!ok)
    {
        delete_by_handle( out );
        NtClose( out );
        return STATUS_UNSUCCESSFUL;
    }
    NtClose( out );
    return delete_by_handle( file );
}

/* A crash in the middle of an install leaves the backup copies next to the files.  Every
   backup is noted in this key (value = backup path, data = "<pid>|<original>") until it is
   restored or dropped; the next install deletes the ones whose process is gone. */
static const WCHAR rollback_journal[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Installer\\RosPendingBackups";

static void journal_add( const WCHAR *backup, const WCHAR *orig )
{
    HKEY roots[2] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER }, key;
    WCHAR *data;
    DWORD len;
    int i;

    len = wcslen( orig ) + 16;
    if (!(data = malloc( len * sizeof(WCHAR) ))) return;
    swprintf( data, len, L"%lu|%s", GetCurrentProcessId(), orig );
    for (i = 0; i < 2; i++)
    {
        if (RegCreateKeyExW( roots[i], rollback_journal, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY,
                             NULL, &key, NULL )) continue;
        RegSetValueExW( key, backup, 0, REG_SZ, (BYTE *)data, (wcslen( data ) + 1) * sizeof(WCHAR) );
        RegCloseKey( key );
        break;
    }
    free( data );
}

static void journal_remove( const WCHAR *backup )
{
    HKEY roots[2] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER }, key;
    int i;

    for (i = 0; i < 2; i++)
    {
        if (RegOpenKeyExW( roots[i], rollback_journal, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &key )) continue;
        RegDeleteValueW( key, backup );
        RegCloseKey( key );
    }
}

static BOOL is_process_running( DWORD pid )
{
    HANDLE process;
    BOOL ret;

    if (!pid) return FALSE;
    if (pid == GetCurrentProcessId()) return TRUE;
    if (!(process = OpenProcess( SYNCHRONIZE, FALSE, pid ))) return GetLastError() == ERROR_ACCESS_DENIED;
    ret = WaitForSingleObject( process, 0 ) == WAIT_TIMEOUT;
    CloseHandle( process );
    return ret;
}

/* "rbfXXXX.tmp", what msi_get_temp_file_name( ..., L"rbf", ... ) makes */
static BOOL is_backup_name( const WCHAR *path )
{
    const WCHAR *name = wcsrchr( path, '\\' );
    size_t len;

    name = name ? name + 1 : path;
    len = wcslen( name );
    return len > 7 && len <= 12 && !wcsnicmp( name, L"rbf", 3 ) && !wcsicmp( name + len - 4, L".tmp" );
}


/* ---- The protected folder that holds the backups of replaced files (as Windows keeps them in C:\Config.Msi) ----
   A backup lives in a folder that only SYSTEM and Administrators own and can open (a folder of that name that is
   not like that is never used, and never deleted or changed: another one is made), is made by handle from the
   file that is opened without following a reparse point, and is given back from the folder by handle too. So a
   user who can change the install directory cannot read, replace or redirect a backup. A caller that is not an
   administrator (a per-user install that runs as the user, no more privileged than the one who controls the
   directories) keeps them in a folder of the same kind in its own temporary directory, that only SYSTEM, the
   Administrators and the user can open: another user who can write the install directory cannot read or replace them
   either. */
static const WCHAR config_msi_name[] = L"Config.Msi";

static BOOL is_privileged_caller( void )
{
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    PSID admins = NULL;
    BOOL member = FALSE;

    if (AllocateAndInitializeSid( &nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                  &admins ))
    {
        if (!CheckTokenMembership( NULL, admins, &member )) member = FALSE;
        FreeSid( admins );
    }
    return member;
}

/* The user of the caller's token (the thread's when it impersonates), allocated */
static PSID get_caller_sid( void )
{
    TOKEN_USER *user;
    HANDLE token;
    DWORD size = 0;
    PSID sid = NULL;

    if (!OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token ) &&
        !OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ))
        return NULL;
    GetTokenInformation( token, TokenUser, NULL, 0, &size );
    if (size && (user = malloc( size )))
    {
        if (GetTokenInformation( token, TokenUser, user, size, &size ) &&
            (sid = malloc( GetLengthSid( user->User.Sid ) )))
            CopySid( GetLengthSid( user->User.Sid ), sid, user->User.Sid );
        free( user );
    }
    CloseHandle( token );
    return sid;
}

/* SYSTEM, the Administrators, and for a caller that is not an administrator the caller itself */
static BOOL sid_is_trusted( PSID sid, PSID caller )
{
    return IsWellKnownSid( sid, WinLocalSystemSid ) || IsWellKnownSid( sid, WinBuiltinAdministratorsSid ) ||
           (caller && EqualSid( sid, caller ));
}

/* Where the folder is made, ending with a backslash: the system drive root "X:\" for an administrator, the temporary
   directory of the caller otherwise */
static BOOL get_system_root( WCHAR *root )
{
    WCHAR dir[MAX_PATH];
    DWORD len;

    if (!is_privileged_caller())
    {
        len = GetTempPathW( MAX_PATH, root );
        return len && len < MAX_PATH - 16 && root[len - 1] == '\\';
    }
    if (!GetSystemWindowsDirectoryW( dir, ARRAY_SIZE(dir) ) || dir[1] != ':') return FALSE;
    root[0] = dir[0];
    root[1] = ':';
    root[2] = '\\';
    root[3] = 0;
    return TRUE;
}

/* A volume without access control lists cannot protect the folder; there is nobody to protect it from either */
static BOOL root_has_acls( const WCHAR *root )
{
    WCHAR volume[MAX_PATH];
    DWORD flags = 0;

    if (!GetVolumePathNameW( root, volume, ARRAY_SIZE(volume) )) return TRUE;
    return !GetVolumeInformationW( volume, NULL, 0, NULL, NULL, &flags, NULL, 0 ) || (flags & FILE_PERSISTENT_ACLS);
}

/* Owned by SYSTEM or the Administrators, and nobody else is granted anything but reading the attributes */
static BOOL folder_is_protected( HANDLE h )
{
    PSECURITY_DESCRIPTOR sd = NULL;
    PSID owner = NULL, caller = NULL;
    ACL *dacl = NULL;
    BOOL ok;
    DWORD i;

    if (GetSecurityInfo( h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, NULL,
                         &dacl, NULL, &sd ))
        return FALSE;
    if (!is_privileged_caller()) caller = get_caller_sid();
    ok = owner && sid_is_trusted( owner, caller ) && dacl;
    for (i = 0; ok && i < dacl->AceCount; i++)
    {
        ACCESS_ALLOWED_ACE *ace;

        if (!GetAce( dacl, i, (void **)&ace )) { ok = FALSE; break; }
        switch (ace->Header.AceType)
        {
        case ACCESS_ALLOWED_ACE_TYPE:
            if ((ace->Mask & ~(SYNCHRONIZE | READ_CONTROL | FILE_READ_ATTRIBUTES)) && !sid_is_trusted( (PSID)&ace->SidStart, caller ))
                ok = FALSE;
            break;
        case ACCESS_DENIED_ACE_TYPE:
            break;
        default: /* any other kind of grant is not understood */
            if (ace->Header.AceType < ACCESS_MAX_MS_V2_ACE_TYPE) break;
            ok = FALSE;
        }
    }
    LocalFree( sd );
    free( caller );
    return ok;
}

/* A folder that exists, as a directory that is not a reparse point and is protected, opened by handle */
static HANDLE open_config_dir_path( const WCHAR *path, ACCESS_MASK access )
{
    BY_HANDLE_FILE_INFORMATION info;
    WCHAR root[MAX_PATH];
    HANDLE h;

    h = CreateFileW( path, access | FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_ADD_FILE | READ_CONTROL |
                     FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                     OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL );
    if (h == INVALID_HANDLE_VALUE) return h;
    if (!GetFileInformationByHandle( h, &info ) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        (get_system_root( root ) && root_has_acls( root ) && !folder_is_protected( h )))
    {
        WARN("%s is not a protected folder: not used\n", debugstr_w(path));
        CloseHandle( h );
        SetLastError( ERROR_ACCESS_DENIED );
        return INVALID_HANDLE_VALUE;
    }
    return h;
}

/* Make the folder, protected from the start; fails when something of that name is there */
static HANDLE create_config_dir( const WCHAR *path, DWORD *error )
{
    static const WCHAR sddl[] = L"O:BAG:SYD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    WCHAR root[MAX_PATH], user_sddl[160], *str;
    const WCHAR *use = sddl;
    PSID caller;
    HANDLE h;
    BOOL ok;

    if (!get_system_root( root )) { *error = ERROR_PATH_NOT_FOUND; return INVALID_HANDLE_VALUE; }
    if (root_has_acls( root ))
    {
        /* a caller that is not an administrator: its own folder, owned by it (the owner its token gives) */
        if (!is_privileged_caller())
        {
            if (!(caller = get_caller_sid()) || !ConvertSidToStringSidW( caller, &str ))
            {
                free( caller );
                *error = ERROR_INVALID_SID;
                return INVALID_HANDLE_VALUE;
            }
            swprintf( user_sddl, ARRAY_SIZE(user_sddl), L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;%s)", str );
            use = user_sddl;
            LocalFree( str );
            free( caller );
        }
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( use, SDDL_REVISION_1,
                                                                   &sa.lpSecurityDescriptor, NULL ))
        {
            *error = GetLastError();
            return INVALID_HANDLE_VALUE;
        }
    }
    ok = CreateDirectoryW( path, sa.lpSecurityDescriptor ? &sa : NULL );
    *error = GetLastError();
    LocalFree( sa.lpSecurityDescriptor );
    if (!ok) return INVALID_HANDLE_VALUE;
    if ((h = open_config_dir_path( path, 0 )) == INVALID_HANDLE_VALUE)
    {
        *error = GetLastError();
        RemoveDirectoryW( path ); /* not what was asked for (no owner given, for instance) */
    }
    return h;
}

/* The backup folder of this install, opened and checked; made when create is set. A folder called Config.Msi that
   is not protected is left alone and another name is made. */
static LONG counter, backup_counter;

static HANDLE get_backup_dir( MSIPACKAGE *package, BOOL create, DWORD *error )
{
    WCHAR root[MAX_PATH], path[MAX_PATH];
    HANDLE h;
    DWORD err = ERROR_SUCCESS;
    int i;

    if (error) *error = ERROR_SUCCESS;
    if (package->rollback_dir) return open_config_dir_path( package->rollback_dir, 0 );
    if (!get_system_root( root )) return INVALID_HANDLE_VALUE;
    swprintf( path, ARRAY_SIZE(path), L"%s%s", root, config_msi_name );
    if (!create) return open_config_dir_path( path, 0 );
    for (i = 0; i < 9; i++)
    {
        if (i)
        {
            LARGE_INTEGER t;

            QueryPerformanceCounter( &t );
            swprintf( path, ARRAY_SIZE(path), L"%s%s.%08lX", root, config_msi_name,
                      (DWORD)(t.LowPart ^ (GetCurrentProcessId() << 7) ^ (InterlockedIncrement( &counter ) * 0x9e3779b1u)) );
        }
        if ((h = create_config_dir( path, &err )) != INVALID_HANDLE_VALUE) break;
        /* there already: use it when it is a protected one (left by a stopped install, or of another install) */
        if (!i && err == ERROR_ALREADY_EXISTS && (h = open_config_dir_path( path, 0 )) != INVALID_HANDLE_VALUE) break;
        if (err != ERROR_ALREADY_EXISTS) break; /* the caller cannot make such a folder */
    }
    if (h == INVALID_HANDLE_VALUE)
    {
        if (error) *error = err;
        return h;
    }
    package->rollback_dir = wcsdup( path );
    return h;
}

enum backup_result { BACKUP_DONE, BACKUP_FAILED, BACKUP_LEGACY };

/* Copy the file to a new file in the backup folder: the file is opened relative to its directory without following
   a reparse point, and the copy is made by handle */
static enum backup_result backup_in_config( MSIPACKAGE *package, const WCHAR *path, WCHAR **backup_name, DWORD *attrs,
                                            PSECURITY_DESCRIPTOR *sd )
{
    FILE_BASIC_INFORMATION basic;
    UNICODE_STRING uname;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    HANDLE cfg, dir, src, out;
    const WCHAR *leaf;
    WCHAR name[32];
    NTSTATUS status;
    DWORD err, got, put;
    BOOL ok = TRUE;
    BYTE *buf;

    *backup_name = NULL;
    *sd = NULL;
    if ((cfg = get_backup_dir( package, TRUE, &err )) == INVALID_HANDLE_VALUE)
    {
        if (!is_privileged_caller()) return BACKUP_LEGACY;
        WARN("no protected folder for the backups (%lu): %s not backed up\n", err, debugstr_w(path));
        return BACKUP_FAILED;
    }
    if ((dir = open_parent_dir( package, path, &leaf )) == INVALID_HANDLE_VALUE)
    {
        CloseHandle( cfg );
        return BACKUP_FAILED;
    }
    status = open_in_dir( dir, leaf, FILE_READ_DATA | FILE_READ_ATTRIBUTES | READ_CONTROL, FILE_NON_DIRECTORY_FILE, &src );
    CloseHandle( dir );
    if (status)
    {
        CloseHandle( cfg );
        return BACKUP_FAILED;
    }
    if (NtQueryInformationFile( src, &io, &basic, sizeof(basic), FileBasicInformation ) ||
        (basic.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || !(buf = malloc( 65536 )))
    {
        NtClose( src );
        CloseHandle( cfg );
        return BACKUP_FAILED;
    }
    *attrs = basic.FileAttributes;
    /* the backup gets the access list of the folder: the one of the file goes back with it */
    if (GetSecurityInfo( src, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, sd )) *sd = NULL;
    swprintf( name, ARRAY_SIZE(name), L"rbf%08lX%04lX.tmp", GetCurrentProcessId(),
              (DWORD)InterlockedIncrement( &backup_counter ) & 0xffff );
    RtlInitUnicodeString( &uname, name );
    InitializeObjectAttributes( &attr, &uname, OBJ_CASE_INSENSITIVE, cfg, NULL );
    status = NtCreateFile( &out, GENERIC_WRITE | DELETE | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE, &attr, &io, NULL,
                           FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM, 0, FILE_CREATE,
                           FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT |
                           FILE_SEQUENTIAL_ONLY, NULL, 0 );
    if (!status)
    {
        while (ok && (ok = ReadFile( src, buf, 65536, &got, NULL )) && got)
            ok = WriteFile( out, buf, got, &put, NULL ) && put == got;
        if (ok)
        {
            /* the times of the file, the attributes of the backup stay hidden and system */
            basic.FileAttributes = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
            NtSetInformationFile( out, &io, &basic, sizeof(basic), FileBasicInformation );
        }
        else
            delete_by_handle( out );
        NtClose( out );
    }
    else ok = FALSE;
    free( buf );
    NtClose( src );
    CloseHandle( cfg );
    if (ok && !(*backup_name = wcsdup( name ))) ok = FALSE;
    if (!ok)
    {
        LocalFree( *sd );
        *sd = NULL;
        return BACKUP_FAILED;
    }
    return BACKUP_DONE;
}

/* The file that was replaced goes back from the backup folder under the file's name (undo) or the backup is deleted
   (success) */
static void rollback_finish_config_backup( MSIPACKAGE *package, const struct rollback_entry *e, BOOL undo )
{
    FILE_BASIC_INFORMATION basic;
    IO_STATUS_BLOCK io;
    HANDLE cfg, dir, backup, target;
    const WCHAR *leaf;
    NTSTATUS status;

    if ((cfg = get_backup_dir( package, FALSE, NULL )) == INVALID_HANDLE_VALUE) return;
    if (!undo)
    {
        delete_own_file( cfg, e->backup );
        CloseHandle( cfg );
        return;
    }
    if ((dir = open_recorded_dir( package, e->path, &e->dir, &leaf )) == INVALID_HANDLE_VALUE)
    {
        delete_own_file( cfg, e->backup );
        CloseHandle( cfg );
        return;
    }
    TRACE("rollback: restoring %s\n", debugstr_w(e->path));
    status = open_in_dir( cfg, e->backup, DELETE | FILE_READ_DATA | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | WRITE_DAC,
                          FILE_NON_DIRECTORY_FILE, &backup );
    if (!status)
    {
        if (!is_own_file( backup )) status = STATUS_OBJECT_TYPE_MISMATCH;
        /* what is under the name now is a file (the one the install wrote) and not a directory or a reparse point */
        else if (!open_in_dir( dir, leaf, FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, 0, &target ))
        {
            if (NtQueryInformationFile( target, &io, &basic, sizeof(basic), FileBasicInformation ) ||
                (basic.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                status = STATUS_OBJECT_TYPE_MISMATCH;
            else if (is_own_file( target ))
                set_normal_attributes( target );
            NtClose( target );
        }
        if (!status)
        {
            status = rename_into( backup, dir, leaf, TRUE );
            if (status == STATUS_NOT_SAME_DEVICE)
            {
                /* the file is on another volume: a copy next to it, then under its name */
                WCHAR tmp[32];
                HANDLE copy;

                swprintf( tmp, ARRAY_SIZE(tmp), L"~rbk%08lX.tmp", GetCurrentProcessId() );
                status = copy_back( backup, dir, tmp );
                if (!status && !(status = open_in_dir( dir, tmp, DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES |
                                                       WRITE_DAC, FILE_NON_DIRECTORY_FILE, &copy )))
                {
                    /* opened again by name in a directory a user may write: only the plain file made above (not a
                       hard link a user put there in its place), so the attributes and the access list go to it */
                    status = is_own_file( copy ) ? rename_into( copy, dir, leaf, TRUE ) : STATUS_OBJECT_TYPE_MISMATCH;
                    if (status) delete_by_handle( copy );
                    else
                    {
                        FILE_BASIC_INFORMATION restore;

                        memset( &restore, 0, sizeof(restore) );
                        restore.FileAttributes = e->attrs ? e->attrs : FILE_ATTRIBUTE_NORMAL;
                        NtSetInformationFile( copy, &io, &restore, sizeof(restore), FileBasicInformation );
                        if (e->sd) NtSetSecurityObject( copy, DACL_SECURITY_INFORMATION, e->sd );
                    }
                    NtClose( copy );
                }
                if (!status) delete_own_file( cfg, e->backup );
            }
            else if (!status)
            {
                /* the attributes the file had, in place of hidden and system */
                memset( &basic, 0, sizeof(basic) );
                basic.FileAttributes = e->attrs ? e->attrs : FILE_ATTRIBUTE_NORMAL;
                NtSetInformationFile( backup, &io, &basic, sizeof(basic), FileBasicInformation );
                /* the access list the file had, in place of the folder's */
                if (e->sd) NtSetSecurityObject( backup, DACL_SECURITY_INFORMATION, e->sd );
            }
        }
        NtClose( backup );
    }
    if (status) WARN("failed to restore %s (0x%08lx)\n", debugstr_w(e->path), status);
    CloseHandle( dir );
    CloseHandle( cfg );
}

/* The folder is not needed any more: removed when it is empty (another install may have files in it) */
static void backup_dir_release( MSIPACKAGE *package )
{
    HANDLE h;

    if (!package->rollback_dir) return;
    if ((h = open_config_dir_path( package->rollback_dir, DELETE )) != INVALID_HANDLE_VALUE)
    {
        delete_by_handle( h );
        CloseHandle( h );
    }
    free( package->rollback_dir );
    package->rollback_dir = NULL;
}

/* Install start: the backups of an install that was stopped (its process is gone) in the protected folder */
static void cleanup_stale_config( MSIPACKAGE *package )
{
    WIN32_FIND_DATAW fd;
    WCHAR root[MAX_PATH], pattern[MAX_PATH];
    HANDLE cfg, find;

    if (!get_system_root( root )) return;
    if ((cfg = get_backup_dir( package, FALSE, NULL )) == INVALID_HANDLE_VALUE) return;
    swprintf( pattern, ARRAY_SIZE(pattern), L"%s%s\\rbf*.tmp", root, config_msi_name );
    if ((find = FindFirstFileW( pattern, &fd )) != INVALID_HANDLE_VALUE)
    {
        do
        {
            WCHAR digits[9], *end;
            DWORD pid;

            /* "rbf", the process id (8 hex digits), a number (4 hex digits), ".tmp" */
            if (wcslen( fd.cFileName ) != 19) continue;
            memcpy( digits, fd.cFileName + 3, 8 * sizeof(WCHAR) );
            digits[8] = 0;
            pid = wcstoul( digits, &end, 16 );
            if (*end || is_process_running( pid )) continue;
            TRACE("deleting stale backup %s\n", debugstr_w(fd.cFileName));
            delete_own_file( cfg, fd.cFileName );
        } while (FindNextFileW( find, &fd ));
        FindClose( find );
    }
    CloseHandle( cfg );
    /* nothing of anybody left: the folder goes */
    swprintf( pattern, ARRAY_SIZE(pattern), L"%s%s", root, config_msi_name );
    if ((cfg = open_config_dir_path( pattern, DELETE )) != INVALID_HANDLE_VALUE)
    {
        delete_by_handle( cfg ); /* fails when something is in it */
        CloseHandle( cfg );
    }
}

/* Install start: delete the backups a crashed install left behind. */
void msi_rollback_cleanup_stale( MSIPACKAGE *package )
{
    HKEY roots[2] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER }, key;
    WCHAR *name, *data;
    DWORD index, name_len, data_len, type;
    int i;

    /* the folder of the caller: the system drive's for an administrator, its own temporary directory's otherwise */
    cleanup_stale_config( package );
    /* the journal is a key that a user may be able to write: a privileged install does not read it */
    if (is_privileged_caller()) return;
    if (!(name = malloc( 32768 * sizeof(WCHAR) ))) return;
    if (!(data = malloc( 32768 * sizeof(WCHAR) )))
    {
        free( name );
        return;
    }
    for (i = 0; i < 2; i++)
    {
        if (RegOpenKeyExW( roots[i], rollback_journal, 0, KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY, &key ))
            continue;
        index = 0;
        for (;;)
        {
            LONG res;

            name_len = 32768;
            data_len = 32767 * sizeof(WCHAR);
            res = RegEnumValueW( key, index, name, &name_len, NULL, &type, (BYTE *)data, &data_len );
            if (res == ERROR_NO_MORE_ITEMS) break;
            if (res) { index++; continue; }
            data[data_len / sizeof(WCHAR)] = 0;
            if (type == REG_SZ && is_process_running( wcstoul( data, NULL, 10 ) ))
            {
                index++;
                continue;
            }
            if (is_backup_name( name ))
            {
                /* the journal is not trusted: the file must be a plain one with one name, in a directory reached
                   without a reparse point in any component */
                const WCHAR *leaf;
                HANDLE dir = open_dir_no_reparse( name, &leaf );

                if (dir != INVALID_HANDLE_VALUE)
                {
                    TRACE("deleting stale backup %s\n", debugstr_w(name));
                    delete_own_file( dir, leaf );
                    NtClose( dir );
                }
            }
            RegDeleteValueW( key, name ); /* the next value is at the same index now */
        }
        RegCloseKey( key );
    }
    free( name );
    free( data );
}

static BOOL rollback_is_recording( MSIPACKAGE *package )
{
    return package->script == SCRIPT_INSTALL && !package->need_rollback &&
           !msi_get_property_int( package->db, L"RollbackDisabled", 0 );
}

static struct rollback_entry *rollback_add( MSIPACKAGE *package, enum rollback_type type, const WCHAR *path, WCHAR *backup )
{
    struct rollback_entry *e;

    if (!(e = calloc( 1, sizeof(*e) ))) return NULL;
    e->type = type;
    e->path = wcsdup( path );
    e->backup = backup;
    if (!e->path)
    {
        free( e );
        return NULL;
    }
    list_add_tail( &package->rollback_files, &e->entry );
    return e;
}

/* Call before a file of the install script is written: remember it as created, or keep a
   copy of the file that is about to be replaced. */
void msi_rollback_record_file( MSIPACKAGE *package, const WCHAR *path )
{
    WCHAR *dir, *p, *backup;
    DWORD attrs;

    if (!rollback_is_recording( package )) return;

    attrs = msi_get_file_attributes( package, path );
    if (attrs == INVALID_FILE_ATTRIBUTES)
    {
        struct rollback_entry *e = rollback_add( package, ROLLBACK_FILE_CREATED, path, NULL );
        if (e) record_parent_dir( package, path, &e->dir );
        return;
    }
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) return;

    {
        WCHAR *name = NULL;
        DWORD orig_attrs = 0;
        PSECURITY_DESCRIPTOR sd = NULL;
        enum backup_result result = backup_in_config( package, path, &name, &orig_attrs, &sd );

        if (result == BACKUP_DONE)
        {
            struct rollback_entry *e = rollback_add( package, ROLLBACK_FILE_REPLACED, path, name );

            TRACE("backed up %s as %s in the backup folder\n", debugstr_w(path), debugstr_w(name));
            if (e)
            {
                e->in_config = TRUE;
                e->attrs = orig_attrs;
                e->sd = sd;
                record_parent_dir( package, path, &e->dir );
            }
            else
            {
                HANDLE cfg = get_backup_dir( package, FALSE, NULL );

                if (cfg != INVALID_HANDLE_VALUE)
                {
                    delete_own_file( cfg, name );
                    CloseHandle( cfg );
                }
                free( name );
                LocalFree( sd );
            }
            return;
        }
        if (result == BACKUP_FAILED)
        {
            WARN("no backup of %s (%lu)\n", debugstr_w(path), GetLastError());
            return;
        }
    }
    /* a caller that is not an administrator makes no protected folder: its backup is next to the file */
    if (!(dir = wcsdup( path ))) return;
    if ((p = wcsrchr( dir, '\\' ))) *p = 0;
    if ((backup = malloc( (wcslen( dir ) + 16) * sizeof(WCHAR) )))
    {
        struct rollback_entry *e;

        if (msi_get_temp_file_name( package, dir, L"rbf", backup ) &&
            msi_copy_file( package, path, backup, FALSE ))
        {
            TRACE("backed up %s to %s\n", debugstr_w(path), debugstr_w(backup));
            journal_add( backup, path );
            if ((e = rollback_add( package, ROLLBACK_FILE_REPLACED, path, backup )))
            {
                /* the backup was made in the same directory */
                record_parent_dir( package, path, &e->dir );
                backup = NULL;
            }
            else
            {
                journal_remove( backup );
                msi_delete_file( package, backup );
            }
        }
        else
        {
            WARN("no backup of %s (%lu)\n", debugstr_w(path), GetLastError());
            if (backup[0]) msi_delete_file( package, backup );
        }
        free( backup );
    }
    free( dir );
}

/* A file was moved from source to dest (call after the move, and after msi_rollback_record_file
   for dest): the undo moves it back. */
void msi_rollback_record_move( MSIPACKAGE *package, const WCHAR *source, const WCHAR *dest )
{
    struct rollback_entry *e;
    WCHAR *copy;

    if (!rollback_is_recording( package )) return;
    if (!(copy = wcsdup( dest ))) return;
    if (!(e = rollback_add( package, ROLLBACK_FILE_MOVED, source, copy )))
    {
        free( copy );
        return;
    }
    record_parent_dir( package, source, &e->dir );
    record_parent_dir( package, dest, &e->dir2 );
}

/* Call right after RegCreateKeyEx created the key (REG_CREATED_NEW_KEY). */
void msi_rollback_record_key( MSIPACKAGE *package, HKEY root, const WCHAR *path, REGSAM view )
{
    struct rollback_entry *e;

    if (!rollback_is_recording( package )) return;
    if ((e = rollback_add( package, ROLLBACK_KEY_CREATED, path, NULL )))
    {
        e->root = root;
        e->view = view;
    }
}

/* Call before a registry value is written: old is the value that was there (NULL: none). */
void msi_rollback_record_value( MSIPACKAGE *package, HKEY root, const WCHAR *path, REGSAM view,
                                const WCHAR *name, const BYTE *old, DWORD old_size, DWORD old_type )
{
    struct rollback_entry *e;

    if (!rollback_is_recording( package )) return;
    if (!(e = rollback_add( package, ROLLBACK_VALUE_SET, path, NULL ))) return;
    e->root = root;
    e->view = view;
    e->name = name ? wcsdup( name ) : NULL;
    if (old)
    {
        e->had_value = TRUE;
        e->reg_type = old_type;
        e->data_size = old_size;
        e->data = malloc( old_size ? old_size : 1 );
        if (e->data) memcpy( e->data, old, old_size );
        else
        {
            /* not "no value before": the undo would delete the value that was there */
            WARN("rollback: no memory for the previous value of %s\n", debugstr_w(name));
            list_remove( &e->entry );
            free( e->path );
            free( e->name );
            free( e );
        }
    }
}

/* Call before the install script puts a side-by-side assembly in the store, when the store does not have that
   identity yet: the undo takes it out again. An assembly that was there before stays. */
void msi_rollback_record_assembly( MSIPACKAGE *package, MSICOMPONENT *comp )
{
    struct rollback_entry *e;

    if (!rollback_is_recording( package )) return;
    if ((e = rollback_add( package, ROLLBACK_ASSEMBLY_INSTALLED, comp->assembly->display_name, NULL )))
        e->comp = comp;
}

static void free_reg_node( struct reg_node *node )
{
    DWORD i;

    if (!node) return;
    for (i = 0; i < node->nvalues; i++)
    {
        free( node->values[i].name );
        free( node->values[i].data );
    }
    for (i = 0; i < node->nsubs; i++)
    {
        free( node->names[i] );
        free_reg_node( node->subs[i] );
    }
    free( node->values );
    free( node->names );
    free( node->subs );
    free( node );
}

/* The values and the subkeys (recursively) of an open key. All or nothing: when any value or subkey cannot be read,
   or memory runs out, the result is NULL (a partial snapshot would be restored as if it were complete, and the undo
   would delete what it missed) */
static struct reg_node *snapshot_reg_node( HKEY key )
{
    DWORD i, nsubs, nvalues, maxsub, maxname, maxdata, len, size;
    struct reg_node *node;
    WCHAR *name = NULL;
    BYTE *data = NULL;

    if (!(node = calloc( 1, sizeof(*node) ))) return NULL;
    if (RegQueryInfoKeyW( key, NULL, NULL, NULL, &nsubs, &maxsub, NULL, &nvalues, &maxname, &maxdata, NULL, NULL ))
        goto fail;
    name = malloc( (max( maxsub, maxname ) + 1) * sizeof(WCHAR) );
    data = malloc( maxdata + 1 );
    node->values = calloc( nvalues + 1, sizeof(*node->values) );
    node->names = calloc( nsubs + 1, sizeof(*node->names) );
    node->subs = calloc( nsubs + 1, sizeof(*node->subs) );
    if (!name || !data || !node->values || !node->names || !node->subs) goto fail;

    for (i = 0; i < nvalues; i++)
    {
        struct reg_value *v = &node->values[node->nvalues];

        len = maxname + 1;
        size = maxdata;
        if (RegEnumValueW( key, i, name, &len, NULL, &v->type, data, &size )) goto fail;
        v->name = wcsdup( name );
        v->data = malloc( size + 1 );
        if (!v->name || !v->data) { free( v->name ); free( v->data ); v->name = NULL; v->data = NULL; goto fail; }
        memcpy( v->data, data, size );
        v->size = size;
        node->nvalues++;
    }
    for (i = 0; i < nsubs; i++)
    {
        HKEY sub;

        len = maxsub + 1;
        if (RegEnumKeyExW( key, i, name, &len, NULL, NULL, NULL, NULL )) goto fail;
        if (RegOpenKeyExW( key, name, 0, KEY_READ, &sub )) goto fail;
        node->names[node->nsubs] = wcsdup( name );
        node->subs[node->nsubs] = node->names[node->nsubs] ? snapshot_reg_node( sub ) : NULL;
        RegCloseKey( sub );
        if (!node->subs[node->nsubs]) { free( node->names[node->nsubs] ); node->names[node->nsubs] = NULL; goto fail; }
        node->nsubs++;
    }
    free( name );
    free( data );
    return node;

fail:
    free( name );
    free( data );
    free_reg_node( node );
    return NULL;
}

/* What the restore of a key does: read its values and subkeys, write and delete values, make and delete subkeys, delete the key */
#define REG_RESTORE_ACCESS (KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_ENUMERATE_SUB_KEYS | KEY_CREATE_SUB_KEY | DELETE)

/* Puts an open key back as the snapshot has it: values and subkeys the install added go, the others are written
   in place (a key that existed is never deleted and made again, so its access list stays) */
static void restore_reg_node( HKEY key, const struct reg_node *node )
{
    DWORD i, j, count, len, maxlen;
    WCHAR **extra, *name;

    if (RegQueryInfoKeyW( key, NULL, NULL, NULL, &count, &maxlen, NULL, NULL, NULL, NULL, NULL, NULL )) return;
    name = malloc( (maxlen + 1) * sizeof(WCHAR) );
    extra = calloc( count + 1, sizeof(*extra) );
    if (name && extra)
    {
        for (i = 0, j = 0; i < count; i++)
        {
            DWORD k;

            len = maxlen + 1;
            if (RegEnumKeyExW( key, i, name, &len, NULL, NULL, NULL, NULL )) continue;
            for (k = 0; k < node->nsubs; k++) if (!wcsicmp( name, node->names[k] )) break;
            if (k == node->nsubs) extra[j++] = wcsdup( name );
        }
        for (i = 0; i < j; i++)
        {
            LONG res;

            if (extra[i] && (res = RegDeleteTreeW( key, extra[i] )))
                WARN("rollback: failed to delete subkey %s (%ld)\n", debugstr_w(extra[i]), res);
        }
    }
    for (i = 0; extra && i < count; i++) free( extra[i] );
    free( extra );
    free( name );

    if (!RegQueryInfoKeyW( key, NULL, NULL, NULL, NULL, NULL, NULL, &count, &maxlen, NULL, NULL, NULL ))
    {
        name = malloc( (maxlen + 1) * sizeof(WCHAR) );
        extra = calloc( count + 1, sizeof(*extra) );
        for (i = 0, j = 0; name && extra && i < count; i++)
        {
            DWORD k;

            len = maxlen + 1;
            if (RegEnumValueW( key, i, name, &len, NULL, NULL, NULL, NULL )) continue;
            for (k = 0; k < node->nvalues; k++) if (!wcsicmp( name, node->values[k].name )) break;
            if (k == node->nvalues) extra[j++] = wcsdup( name );
        }
        for (i = 0; extra && i < count; i++)
        {
            LONG res;

            if (extra[i] && (res = RegDeleteValueW( key, extra[i] )))
                WARN("rollback: failed to delete value %s (%ld)\n", debugstr_w(extra[i]), res);
            free( extra[i] );
        }
        free( extra );
        free( name );
    }
    for (i = 0; i < node->nvalues; i++)
    {
        LONG res = RegSetValueExW( key, node->values[i].name, 0, node->values[i].type, node->values[i].data, node->values[i].size );
        if (res) WARN("rollback: failed to restore value %s (%ld)\n", debugstr_w(node->values[i].name), res);
    }
    for (i = 0; i < node->nsubs; i++)
    {
        HKEY sub;
        LONG res;

        if ((res = RegCreateKeyExW( key, node->names[i], 0, NULL, 0, REG_RESTORE_ACCESS, NULL, &sub, NULL )))
        {
            WARN("rollback: failed to restore subkey %s (%ld)\n", debugstr_w(node->names[i]), res);
            continue;
        }
        restore_reg_node( sub, node->subs[i] );
        RegCloseKey( sub );
    }
}

/* Where an open key is: HKLM or HKU and the path under it, from the name the system gives the key */
static BOOL get_key_location( HKEY key, HKEY *root, WCHAR **path )
{
    static const WCHAR machine[] = L"\\REGISTRY\\MACHINE\\", user[] = L"\\REGISTRY\\USER\\";
    BYTE buffer[sizeof(KEY_NAME_INFORMATION) + 1024 * sizeof(WCHAR)];
    KEY_NAME_INFORMATION *info = (KEY_NAME_INFORMATION *)buffer;
    WCHAR *name;
    ULONG len;

    if (NtQueryKey( key, KeyNameInformation, buffer, sizeof(buffer) - sizeof(WCHAR), &len )) return FALSE;
    name = info->Name;
    name[info->NameLength / sizeof(WCHAR)] = 0;
    if (!wcsnicmp( name, machine, ARRAY_SIZE(machine) - 1 ))
    {
        *root = HKEY_LOCAL_MACHINE;
        name += ARRAY_SIZE(machine) - 1;
    }
    else if (!wcsnicmp( name, user, ARRAY_SIZE(user) - 1 ))
    {
        *root = HKEY_USERS;
        name += ARRAY_SIZE(user) - 1;
    }
    else return FALSE;
    return (*path = wcsdup( name )) != NULL;
}

/* Call with a key the registration actions are about to write (open, or just created: existed says which), before
   they write it: the undo gives its values and subkeys back as they are now, or removes the key when it did not
   exist. A key that did not exist is deleted again here (the caller made it only to get a handle to it). */
void msi_rollback_snapshot_key( MSIPACKAGE *package, HKEY key, BOOL existed )
{
    struct rollback_entry *e;
    HKEY root;
    WCHAR *path;

    if (!get_key_location( key, &root, &path ))
    {
        if (!existed) NtDeleteKey( key ); /* made only for this handle: not left behind */
        if (rollback_is_recording( package )) WARN("rollback: the location of a registration key is not known, it is not given back\n");
        return;
    }
    if (rollback_is_recording( package ))
    {
        if ((e = rollback_add( package, ROLLBACK_KEY_SNAPSHOT, path, NULL )))
        {
            e->root = root;
            e->view = KEY_WOW64_64KEY; /* the location is the physical one: the 32-bit view's keys are named under Wow6432Node */
            e->had_value = existed;
            if (existed) e->tree = snapshot_reg_node( key );
            if (existed && !e->tree)
            {
                /* all or nothing: no entry rather than a partial one */
                WARN("rollback: the registration key %s cannot be read completely, it is not given back\n", debugstr_w(path));
                list_remove( &e->entry );
                free( e->path );
                free( e );
            }
        }
    }
    if (!existed) RegDeleteKeyExW( root, path, KEY_WOW64_64KEY, 0 );
    free( path );
}

/* The same for a key that other products write too (a component's key, an upgrade code's key): only the named values
   of this product are recorded, each as it is now, and a key that did not exist is removed again by the undo when it
   is empty. A value another product writes into the key meanwhile is not touched by the undo. All or nothing: when a
   value cannot be read, nothing is recorded. */
void msi_rollback_snapshot_values( MSIPACKAGE *package, HKEY key, BOOL existed, const WCHAR * const *names, DWORD count )
{
    struct { BYTE *data; DWORD size, type; BOOL had; } old[4] = {{0}};
    HKEY root;
    WCHAR *path;
    DWORD i;
    BOOL ok = TRUE;

    if (count > ARRAY_SIZE(old) || !get_key_location( key, &root, &path ))
    {
        if (!existed) NtDeleteKey( key );
        if (rollback_is_recording( package )) WARN("rollback: the location of a registration key is not known, it is not given back\n");
        return;
    }
    if (rollback_is_recording( package ))
    {
        for (i = 0; ok && i < count; i++)
        {
            LONG res = RegQueryValueExW( key, names[i], NULL, &old[i].type, NULL, &old[i].size );

            if (res == ERROR_FILE_NOT_FOUND) continue;
            if (res || !(old[i].data = malloc( old[i].size ? old[i].size : 1 )) ||
                RegQueryValueExW( key, names[i], NULL, &old[i].type, old[i].data, &old[i].size ))
            {
                WARN("rollback: value %s of %s cannot be read, the key is not given back\n", debugstr_w(names[i]), debugstr_w(path));
                ok = FALSE;
                break;
            }
            old[i].had = TRUE;
        }
        if (ok)
        {
            /* the key first: it is undone last, after its values, and goes only when it is empty */
            if (!existed) msi_rollback_record_key( package, root, path, KEY_WOW64_64KEY );
            for (i = 0; i < count; i++)
                msi_rollback_record_value( package, root, path, KEY_WOW64_64KEY, names[i], old[i].had ? old[i].data : NULL,
                                           old[i].size, old[i].type );
        }
    }
    for (i = 0; i < count; i++) free( old[i].data );
    if (!existed) RegDeleteKeyExW( root, path, KEY_WOW64_64KEY, 0 );
    free( path );
}

BOOL msi_rollback_recording( MSIPACKAGE *package )
{
    return rollback_is_recording( package );
}

static void rollback_undo_snapshot( const struct rollback_entry *e )
{
    HKEY key;

    if (!e->had_value)
    {
        if (!RegOpenKeyExW( e->root, e->path, 0, REG_RESTORE_ACCESS | e->view, &key ))
        {
            TRACE("rollback: removing key %s\n", debugstr_w(e->path));
            RegDeleteTreeW( key, NULL );
            RegCloseKey( key );
            RegDeleteKeyExW( e->root, e->path, e->view, 0 );
        }
        return;
    }
    if (RegCreateKeyExW( e->root, e->path, 0, NULL, 0, REG_RESTORE_ACCESS | e->view, NULL, &key, NULL ))
    {
        WARN("rollback: cannot open key %s to give it back\n", debugstr_w(e->path));
        return;
    }
    TRACE("rollback: restoring key %s\n", debugstr_w(e->path));
    restore_reg_node( key, e->tree );
    RegCloseKey( key );
}

static BOOL create_directory( MSIPACKAGE *package, const WCHAR *path )
{
    BOOL ret;
    msi_disable_fs_redirection( package );
    ret = CreateDirectoryW( path, NULL );
    msi_revert_fs_redirection( package );
    if (ret && rollback_is_recording( package ))
    {
        struct rollback_entry *e = rollback_add( package, ROLLBACK_DIR_CREATED, path, NULL );
        HANDLE h;

        if (e)
        {
            /* the directory itself, as it was made */
            msi_disable_fs_redirection( package );
            h = CreateFileW( path, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE |
                             FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS |
                             FILE_FLAG_OPEN_REPARSE_POINT, NULL );
            msi_revert_fs_redirection( package );
            if (h != INVALID_HANDLE_VALUE)
            {
                get_dir_id( h, &e->dir );
                CloseHandle( h );
            }
        }
    }
    return ret;
}

static void rollback_undo_key( const struct rollback_entry *e )
{
    DWORD subkeys, values;
    HKEY key;

    if (RegOpenKeyExW( e->root, e->path, 0, KEY_QUERY_VALUE | e->view, &key )) return;
    if (RegQueryInfoKeyW( key, NULL, NULL, NULL, &subkeys, NULL, NULL, &values, NULL, NULL, NULL, NULL ))
        subkeys = values = 1;
    RegCloseKey( key );
    /* only an empty key goes: something else may live in it now */
    if (!subkeys && !values)
    {
        TRACE("rollback: removing key %s\n", debugstr_w(e->path));
        RegDeleteKeyExW( e->root, e->path, e->view, 0 );
    }
}

static void rollback_undo_value( const struct rollback_entry *e )
{
    HKEY key;

    if (e->had_value)
    {
        /* the undo of WriteRegistryValues deleted it, and the key with it when it was empty */
        if (RegCreateKeyExW( e->root, e->path, 0, NULL, 0, KEY_SET_VALUE | e->view, NULL, &key, NULL )) return;
        TRACE("rollback: restoring value %s of %s\n", debugstr_w(e->name), debugstr_w(e->path));
        RegSetValueExW( key, e->name, 0, e->reg_type, e->data, e->data_size );
    }
    else
    {
        if (RegOpenKeyExW( e->root, e->path, 0, KEY_SET_VALUE | e->view, &key )) return;
        TRACE("rollback: deleting value %s of %s\n", debugstr_w(e->name), debugstr_w(e->path));
        RegDeleteValueW( key, e->name );
    }
    RegCloseKey( key );
}

/* Undo of a file the install created: deleted, in the recorded directory */
static void rollback_undo_created( MSIPACKAGE *package, const struct rollback_entry *e )
{
    const WCHAR *leaf;
    NTSTATUS status;
    HANDLE dir;

    if ((dir = open_recorded_dir( package, e->path, &e->dir, &leaf )) == INVALID_HANDLE_VALUE) return;
    TRACE("rollback: deleting %s\n", debugstr_w(e->path));
    status = delete_own_file( dir, leaf );
    if (status && status != STATUS_OBJECT_NAME_NOT_FOUND)
        WARN("failed to delete %s (0x%08lx)\n", debugstr_w(e->path), status);
    CloseHandle( dir );
}

/* A replaced file: the backup goes back under the file's name (undo) or is deleted (success), in the recorded
   directory */
static void rollback_finish_replaced( MSIPACKAGE *package, const struct rollback_entry *e, BOOL undo )
{
    const WCHAR *leaf, *backup_leaf = wcsrchr( e->backup, '\\' );
    FILE_BASIC_INFORMATION basic;
    IO_STATUS_BLOCK io;
    HANDLE dir, backup, target;
    NTSTATUS status;

    if (!backup_leaf) return;
    backup_leaf++;
    if ((dir = open_recorded_dir( package, e->path, &e->dir, &leaf )) == INVALID_HANDLE_VALUE) return;
    if (!undo)
    {
        delete_own_file( dir, backup_leaf );
        CloseHandle( dir );
        return;
    }
    TRACE("rollback: restoring %s\n", debugstr_w(e->path));
    status = open_in_dir( dir, backup_leaf, DELETE | FILE_READ_ATTRIBUTES, FILE_NON_DIRECTORY_FILE, &backup );
    if (!status)
    {
        if (!is_own_file( backup )) status = STATUS_OBJECT_TYPE_MISMATCH;
        /* what is under the name now is a file (the one the install wrote) and not a directory or a reparse point */
        else if (!open_in_dir( dir, leaf, FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, 0, &target ))
        {
            if (NtQueryInformationFile( target, &io, &basic, sizeof(basic), FileBasicInformation ) ||
                (basic.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                status = STATUS_OBJECT_TYPE_MISMATCH;
            else if (is_own_file( target ))
                set_normal_attributes( target );
            NtClose( target );
        }
        if (!status) status = rename_into( backup, dir, leaf, TRUE );
        NtClose( backup );
    }
    if (status) WARN("failed to restore %s (0x%08lx)\n", debugstr_w(e->path), status);
    CloseHandle( dir );
}

/* A directory the install created: removed when it is the same directory and empty */
static void rollback_undo_dir( MSIPACKAGE *package, const struct rollback_entry *e )
{
    struct dir_id now;
    HANDLE h;

    if (!e->dir.known) return;
    msi_disable_fs_redirection( package );
    h = CreateFileW( e->path, DELETE | FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE |
                     FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                     NULL );
    msi_revert_fs_redirection( package );
    if (h == INVALID_HANDLE_VALUE) return;
    if (get_dir_id( h, &now ) && now.serial == e->dir.serial && now.index == e->dir.index)
    {
        TRACE("rollback: removing directory %s\n", debugstr_w(e->path));
        delete_by_handle( h ); /* fails if something else lives there */
    }
    else WARN("%s is not the directory the install made: left alone\n", debugstr_w(e->path));
    CloseHandle( h );
}

/* A moved file (path = where it was, backup = where it went) goes back when nothing took its old name */
static void rollback_undo_moved( MSIPACKAGE *package, const struct rollback_entry *e )
{
    HANDLE from_dir, to_dir, file, other;
    const WCHAR *from_leaf, *to_leaf;
    NTSTATUS status;

    if ((to_dir = open_recorded_dir( package, e->path, &e->dir, &to_leaf )) == INVALID_HANDLE_VALUE) return;
    if ((from_dir = open_recorded_dir( package, e->backup, &e->dir2, &from_leaf )) == INVALID_HANDLE_VALUE)
    {
        CloseHandle( to_dir );
        return;
    }
    status = open_in_dir( to_dir, to_leaf, FILE_READ_ATTRIBUTES, 0, &other );
    if (!status) NtClose( other );
    else if (status == STATUS_OBJECT_NAME_NOT_FOUND &&
             !open_in_dir( from_dir, from_leaf, DELETE | FILE_READ_DATA | FILE_READ_ATTRIBUTES, FILE_NON_DIRECTORY_FILE,
                           &file ))
    {
        if (is_own_file( file ))
        {
            TRACE("rollback: moving %s back to %s\n", debugstr_w(e->backup), debugstr_w(e->path));
            status = rename_into( file, to_dir, to_leaf, FALSE );
            if (status == STATUS_NOT_SAME_DEVICE) status = copy_back( file, to_dir, to_leaf );
            if (status) WARN("failed to move %s back (0x%08lx)\n", debugstr_w(e->backup), status);
        }
        NtClose( file );
    }
    CloseHandle( from_dir );
    CloseHandle( to_dir );
}

/* The install is over: undo the log (failed or cancelled install) or drop the backups (success). */
void msi_rollback_finish( MSIPACKAGE *package, BOOL undo )
{
    struct list *item, *cursor;

    /* newest first: files before the directories they were created in */
    for (item = list_tail( &package->rollback_files ); item; item = cursor)
    {
        struct rollback_entry *e = LIST_ENTRY( item, struct rollback_entry, entry );

        cursor = list_prev( &package->rollback_files, item );
        list_remove( &e->entry );

        switch (e->type)
        {
        case ROLLBACK_FILE_CREATED:
            if (undo) rollback_undo_created( package, e );
            break;
        case ROLLBACK_FILE_REPLACED:
            if (e->in_config)
            {
                rollback_finish_config_backup( package, e, undo );
                break;
            }
            rollback_finish_replaced( package, e, undo );
            journal_remove( e->backup );
            break;
        case ROLLBACK_DIR_CREATED:
            if (undo) rollback_undo_dir( package, e );
            break;
        case ROLLBACK_FILE_MOVED:
            if (undo) rollback_undo_moved( package, e );
            break;
        case ROLLBACK_KEY_CREATED:
            if (undo) rollback_undo_key( e );
            break;
        case ROLLBACK_VALUE_SET:
            if (undo) rollback_undo_value( e );
            break;
        case ROLLBACK_KEY_SNAPSHOT:
            if (undo) rollback_undo_snapshot( e );
            break;
        case ROLLBACK_ASSEMBLY_INSTALLED:
            /* the rollback script of a component that was absent has taken it out already */
            if (undo && msi_win32_assembly_in_store( package, e->comp ) == 1)
            {
                TRACE("rollback: removing assembly %s\n", debugstr_w(e->path));
                msi_uninstall_assembly( package, e->comp );
            }
            break;
        }
        free( e->path );
        free( e->backup );
        free( e->name );
        free( e->data );
        free_reg_node( e->tree );
        LocalFree( e->sd );
        free( e );
    }
    backup_dir_release( package );
}

BOOL msi_remove_directory( MSIPACKAGE *package, const WCHAR *path )
{
    BOOL ret;
    msi_disable_fs_redirection( package );
    ret = RemoveDirectoryW( path );
    msi_revert_fs_redirection( package );
    return ret;
}

BOOL msi_set_file_attributes( MSIPACKAGE *package, const WCHAR *filename, DWORD attrs )
{
    BOOL ret;
    msi_disable_fs_redirection( package );
    ret = SetFileAttributesW( filename, attrs );
    msi_revert_fs_redirection( package );
    return ret;
}

DWORD msi_get_file_attributes( MSIPACKAGE *package, const WCHAR *path )
{
    DWORD attrs;
    msi_disable_fs_redirection( package );
    attrs = GetFileAttributesW( path );
    msi_revert_fs_redirection( package );
    return attrs;
}

HANDLE msi_find_first_file( MSIPACKAGE *package, const WCHAR *filename, WIN32_FIND_DATAW *data )
{
    HANDLE handle;
    msi_disable_fs_redirection( package );
    handle = FindFirstFileW( filename, data );
    msi_revert_fs_redirection( package );
    return handle;
}

BOOL msi_find_next_file( MSIPACKAGE *package, HANDLE handle, WIN32_FIND_DATAW *data )
{
    BOOL ret;
    msi_disable_fs_redirection( package );
    ret = FindNextFileW( handle, data );
    msi_revert_fs_redirection( package );
    return ret;
}

BOOL msi_move_file( MSIPACKAGE *package, const WCHAR *from, const WCHAR *to, DWORD flags )
{
    BOOL ret;
    msi_disable_fs_redirection( package );
    ret = MoveFileExW( from, to, flags );
    msi_revert_fs_redirection( package );
    return ret;
}

static BOOL apply_filepatch( MSIPACKAGE *package, const WCHAR *patch, const WCHAR *old, const WCHAR *new )
{
    BOOL ret;
    msi_disable_fs_redirection( package );
    ret = ApplyPatchToFileW( patch, old, new, 0 );
    msi_revert_fs_redirection( package );
    return ret;
}

DWORD msi_get_file_version_info( MSIPACKAGE *package, const WCHAR *path, DWORD buflen, BYTE *buffer )
{
    DWORD size, handle;
    msi_disable_fs_redirection( package );
    if (buffer) size = GetFileVersionInfoW( path, 0, buflen, buffer );
    else size = GetFileVersionInfoSizeW( path, &handle );
    msi_revert_fs_redirection( package );
    return size;
}

VS_FIXEDFILEINFO *msi_get_disk_file_version( MSIPACKAGE *package, const WCHAR *filename )
{
    VS_FIXEDFILEINFO *ptr, *ret;
    DWORD version_size;
    UINT size;
    void *version;

    if (!(version_size = msi_get_file_version_info( package, filename, 0, NULL ))) return NULL;
    if (!(version = malloc( version_size ))) return NULL;

    msi_get_file_version_info( package, filename, version_size, version );

    if (!VerQueryValueW( version, L"\\", (void **)&ptr, &size ))
    {
        free( version );
        return NULL;
    }

    if (!(ret = malloc( size )))
    {
        free( version );
        return NULL;
    }

    memcpy( ret, ptr, size );
    free( version );
    return ret;
}

DWORD msi_get_disk_file_size( MSIPACKAGE *package, const WCHAR *filename )
{
    DWORD size;
    HANDLE file;
    file = msi_create_file( package, filename, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, 0 );
    if (file == INVALID_HANDLE_VALUE) return INVALID_FILE_SIZE;
    size = GetFileSize( file, NULL );
    CloseHandle( file );
    return size;
}

/* Recursively create all directories in the path. */
BOOL msi_create_full_path( MSIPACKAGE *package, const WCHAR *path )
{
    BOOL ret = TRUE;
    WCHAR *new_path;
    int len;

    if (!(new_path = malloc( (wcslen( path ) + 1) * sizeof(WCHAR) ))) return FALSE;
    lstrcpyW( new_path, path );

    while ((len = lstrlenW( new_path )) && new_path[len - 1] == '\\')
    new_path[len - 1] = 0;

    while (!create_directory( package, new_path ))
    {
        WCHAR *slash;
        DWORD last_error = GetLastError();
        if (last_error == ERROR_ALREADY_EXISTS) break;
        if (last_error != ERROR_PATH_NOT_FOUND)
        {
            ret = FALSE;
            break;
        }
        if (!(slash = wcsrchr( new_path, '\\' )))
        {
            ret = FALSE;
            break;
        }
        len = slash - new_path;
        new_path[len] = 0;
        if (!msi_create_full_path( package, new_path ))
        {
            ret = FALSE;
            break;
        }
        new_path[len] = '\\';
    }
    free( new_path );
    return ret;
}

static void file_update_ui( MSIPACKAGE *package, MSIFILE *f, const WCHAR *action )
{
    MSIRECORD *uirow;

    uirow = MSI_CreateRecord( 9 );
    MSI_RecordSetStringW( uirow, 1, f->FileName );
    MSI_RecordSetStringW( uirow, 9, f->Component->Directory );
    MSI_RecordSetInteger( uirow, 6, f->FileSize );
    MSI_ProcessMessage(package, INSTALLMESSAGE_ACTIONDATA, uirow);
    msiobj_release( &uirow->hdr );
    msi_ui_progress( package, 2, f->FileSize, 0, 0 );
}

static BOOL is_registered_patch_media( MSIPACKAGE *package, UINT disk_id )
{
    MSIPATCHINFO *patch;

    LIST_FOR_EACH_ENTRY( patch, &package->patches, MSIPATCHINFO, entry )
    {
        if (patch->disk_id == disk_id && patch->registered) return TRUE;
    }
    return FALSE;
}

static BOOL is_obsoleted_by_patch( MSIPACKAGE *package, MSIFILE *file )
{
    if (!list_empty( &package->patches ) && file->disk_id < MSI_INITIAL_MEDIA_TRANSFORM_DISKID)
    {
        if (!msi_get_property_int( package->db, L"Installed", 0 )) return FALSE;
        return TRUE;
    }
    if (is_registered_patch_media( package, file->disk_id )) return TRUE;
    return FALSE;
}

static BOOL file_hash_matches( MSIPACKAGE *package, MSIFILE *file )
{
    UINT r;
    MSIFILEHASHINFO hash;

    hash.dwFileHashInfoSize = sizeof(hash);
    r = msi_get_filehash( package, file->TargetPath, &hash );
    if (r != ERROR_SUCCESS)
        return FALSE;

    return !memcmp( &hash, &file->hash, sizeof(hash) );
}

static msi_file_state calculate_install_state( MSIPACKAGE *package, MSIFILE *file )
{
    MSICOMPONENT *comp = file->Component;
    VS_FIXEDFILEINFO *file_version;
    WCHAR *font_version;
    msi_file_state state;
    DWORD size;

    comp->Action = msi_get_component_action( package, comp );
    if (!comp->Enabled || comp->Action != INSTALLSTATE_LOCAL)
    {
        TRACE("skipping %s (not scheduled for install)\n", debugstr_w(file->File));
        return msifs_skipped;
    }
    if (is_obsoleted_by_patch( package, file ))
    {
        TRACE("skipping %s (obsoleted by patch)\n", debugstr_w(file->File));
        return msifs_skipped;
    }
    if (msi_get_file_attributes( package, file->TargetPath ) == INVALID_FILE_ATTRIBUTES)
    {
        TRACE("installing %s (missing)\n", debugstr_w(file->File));
        return msifs_missing;
    }
    if (file->Version)
    {
        if ((file_version = msi_get_disk_file_version( package, file->TargetPath )))
        {
            if (msi_compare_file_versions( file_version, file->Version ) < 0)
            {
                TRACE("overwriting %s (new version %s old version %u.%u.%u.%u)\n",
                      debugstr_w(file->File), debugstr_w(file->Version),
                      HIWORD(file_version->dwFileVersionMS), LOWORD(file_version->dwFileVersionMS),
                      HIWORD(file_version->dwFileVersionLS), LOWORD(file_version->dwFileVersionLS));
                state = msifs_overwrite;
            }
            else
            {
                TRACE("keeping %s (new version %s old version %u.%u.%u.%u)\n",
                      debugstr_w(file->File), debugstr_w(file->Version),
                      HIWORD(file_version->dwFileVersionMS), LOWORD(file_version->dwFileVersionMS),
                      HIWORD(file_version->dwFileVersionLS), LOWORD(file_version->dwFileVersionLS));
                state = msifs_present;
            }
            free( file_version );
            return state;
        }
        else if ((font_version = msi_get_font_file_version( package, file->TargetPath )))
        {
            if (msi_compare_font_versions( font_version, file->Version ) < 0)
            {
                TRACE("overwriting %s (new version %s old version %s)\n",
                      debugstr_w(file->File), debugstr_w(file->Version), debugstr_w(font_version));
                state = msifs_overwrite;
            }
            else
            {
                TRACE("keeping %s (new version %s old version %s)\n",
                      debugstr_w(file->File), debugstr_w(file->Version), debugstr_w(font_version));
                state = msifs_present;
            }
            free( font_version );
            return state;
        }
    }
    if ((size = msi_get_disk_file_size( package, file->TargetPath )) != file->FileSize)
    {
        TRACE("overwriting %s (old size %lu new size %d)\n", debugstr_w(file->File), size, file->FileSize);
        return msifs_overwrite;
    }
    if (file->hash.dwFileHashInfoSize)
    {
        if (file_hash_matches( package, file ))
        {
            TRACE("keeping %s (hash match)\n", debugstr_w(file->File));
            return msifs_hashmatch;
        }
        else
        {
            TRACE("overwriting %s (hash mismatch)\n", debugstr_w(file->File));
            return msifs_overwrite;
        }
    }
    /* assume present */
    TRACE("keeping %s\n", debugstr_w(file->File));
    return msifs_present;
}

static void schedule_install_files(MSIPACKAGE *package)
{
    MSIFILE *file;

    LIST_FOR_EACH_ENTRY(file, &package->files, MSIFILE, entry)
    {
        MSICOMPONENT *comp = file->Component;

        file->state = calculate_install_state( package, file );
        if (file->state == msifs_overwrite && (comp->Attributes & msidbComponentAttributesNeverOverwrite))
        {
            TRACE("not overwriting %s\n", debugstr_w(file->TargetPath));
            file->state = msifs_skipped;
        }
    }
}

static UINT copy_file_attributes( MSIPACKAGE *package, MSIFILE *file, WCHAR *source )
{
    BOOL ret;

    ret = msi_copy_file( package, source, file->TargetPath, FALSE );
    if (!ret)
        return GetLastError();

    msi_set_file_attributes( package, file->TargetPath, FILE_ATTRIBUTE_NORMAL );
    return ERROR_SUCCESS;
}

static UINT copy_install_file(MSIPACKAGE *package, MSIFILE *file, LPWSTR source)
{
    UINT gle;

    TRACE("Copying %s to %s\n", debugstr_w(source), debugstr_w(file->TargetPath));

    gle = copy_file_attributes( package, file, source );
    if (gle == ERROR_SUCCESS)
        return gle;

    if (gle == ERROR_ALREADY_EXISTS && file->state == msifs_overwrite)
    {
        TRACE("overwriting existing file\n");
        return ERROR_SUCCESS;
    }
    else if (gle == ERROR_ACCESS_DENIED)
    {
        msi_set_file_attributes( package, file->TargetPath, FILE_ATTRIBUTE_NORMAL );

        gle = copy_file_attributes( package, file, source );
        TRACE("Overwriting existing file: %d\n", gle);
    }
    if (gle == ERROR_SHARING_VIOLATION || gle == ERROR_USER_MAPPED_FILE)
    {
        WCHAR *tmpfileW, *pathW, *p;
        DWORD len;

        TRACE("file in use, scheduling rename operation\n");

        if (!(pathW = wcsdup( file->TargetPath ))) return ERROR_OUTOFMEMORY;
        if ((p = wcsrchr(pathW, '\\'))) *p = 0;
        len = lstrlenW( pathW ) + 16;
        if (!(tmpfileW = malloc(len * sizeof(WCHAR))))
        {
            free( pathW );
            return ERROR_OUTOFMEMORY;
        }
        if (!GetTempFileNameW( pathW, L"msi", 0, tmpfileW )) tmpfileW[0] = 0;
        free( pathW );

        if (msi_copy_file( package, source, tmpfileW, FALSE ) &&
            msi_move_file( package, file->TargetPath, NULL, MOVEFILE_DELAY_UNTIL_REBOOT ) &&
            msi_move_file( package, tmpfileW, file->TargetPath, MOVEFILE_DELAY_UNTIL_REBOOT ))
        {
            package->need_reboot_at_end = 1;
            gle = ERROR_SUCCESS;
        }
        else
        {
            gle = GetLastError();
            WARN("failed to schedule rename operation: %d)\n", gle);
            DeleteFileW( tmpfileW );
        }
        free(tmpfileW);
    }

    return gle;
}

static UINT create_folder( MSIPACKAGE *package, const WCHAR *dir )
{
    MSIFOLDER *folder;
    const WCHAR *install_path;

    install_path = msi_get_target_folder( package, dir );
    if (!install_path) return ERROR_FUNCTION_FAILED;

    folder = msi_get_loaded_folder( package, dir );
    if (folder->State == FOLDER_STATE_UNINITIALIZED)
    {
        msi_create_full_path( package, install_path );
        folder->State = FOLDER_STATE_CREATED;
    }
    return ERROR_SUCCESS;
}

static MSIFILE *find_file( MSIPACKAGE *package, UINT disk_id, const WCHAR *filename )
{
    MSIFILE *file;

    LIST_FOR_EACH_ENTRY( file, &package->files, MSIFILE, entry )
    {
        if (file->disk_id == disk_id &&
            file->state != msifs_installed &&
            !wcsicmp( filename, file->File )) return file;
    }
    return NULL;
}

static BOOL installfiles_cb(MSIPACKAGE *package, LPCWSTR filename, DWORD action,
                            LPWSTR *path, DWORD *attrs, PVOID user)
{
    MSIFILE *file = *(MSIFILE **)user;

    if (action == MSICABEXTRACT_BEGINEXTRACT)
    {
        if (!(file = find_file( package, file->disk_id, filename )))
        {
            TRACE("unknown file in cabinet (%s)\n", debugstr_w(filename));
            return FALSE;
        }
        if (file->state != msifs_missing && file->state != msifs_overwrite)
            return FALSE;

        /* Report progress as each file of a (possibly huge) cabinet is extracted,
         * not only before the cabinet is opened, so the bar advances meanwhile. */
        if (!file->ui_reported)
        {
            file_update_ui( package, file, L"InstallFiles" );
            file->ui_reported = TRUE;
        }

        if (!msi_is_global_assembly( file->Component ))
        {
            create_folder( package, file->Component->Directory );
        }
        *path = wcsdup( file->TargetPath );
        msi_rollback_record_file( package, file->TargetPath );
        *attrs = file->Attributes;
        *(MSIFILE **)user = file;
    }
    else if (action == MSICABEXTRACT_FILEEXTRACTED)
    {
        if (!msi_is_global_assembly( file->Component )) file->state = msifs_installed;
    }

    return TRUE;
}

WCHAR *msi_resolve_file_source( MSIPACKAGE *package, MSIFILE *file )
{
    WCHAR *p, *path;

    TRACE("Working to resolve source of file %s\n", debugstr_w(file->File));

    if (file->IsCompressed) return NULL;

    p = msi_resolve_source_folder( package, file->Component->Directory, NULL );
    path = msi_build_directory_name( 2, p, file->ShortName );

    if (file->LongName && msi_get_file_attributes( package, path ) == INVALID_FILE_ATTRIBUTES)
    {
        free( path );
        path = msi_build_directory_name( 2, p, file->LongName );
    }
    free( p );
    TRACE("file %s source resolves to %s\n", debugstr_w(file->File), debugstr_w(path));
    return path;
}

/*
 * ACTION_InstallFiles()
 *
 * For efficiency, this is done in two passes:
 * 1) Correct all the TargetPaths and determine what files are to be installed.
 * 2) Extract Cabinets and copy files.
 */
UINT ACTION_InstallFiles(MSIPACKAGE *package)
{
    MSIMEDIAINFO *mi;
    UINT rc = ERROR_SUCCESS;
    MSIFILE *file;

    msi_set_sourcedir_props(package, FALSE);

    if (package->script == SCRIPT_NONE)
        return msi_schedule_action(package, SCRIPT_INSTALL, L"InstallFiles");

    schedule_install_files(package);
    mi = calloc(1, sizeof(MSIMEDIAINFO));

    LIST_FOR_EACH_ENTRY( file, &package->files, MSIFILE, entry ) file->ui_reported = FALSE;

    LIST_FOR_EACH_ENTRY( file, &package->files, MSIFILE, entry )
    {
        BOOL is_global_assembly = msi_is_global_assembly( file->Component );

        if (!file->ui_reported) file_update_ui( package, file, L"InstallFiles" );
        file->ui_reported = TRUE;

        rc = msi_load_media_info( package, file->Sequence, mi );
        if (rc != ERROR_SUCCESS)
        {
            ERR("Unable to load media info for %s (%u)\n", debugstr_w(file->File), rc);
            rc = ERROR_FUNCTION_FAILED;
            goto done;
        }

        if (file->state != msifs_hashmatch &&
            file->state != msifs_skipped &&
            (file->state != msifs_present || !msi_get_property_int( package->db, L"Installed", 0 )) &&
            (rc = ready_media( package, file->IsCompressed, mi )))
        {
            ERR("Failed to ready media for %s\n", debugstr_w(file->File));
            goto done;
        }

        if (file->state != msifs_missing && !mi->is_continuous && file->state != msifs_overwrite)
            continue;

        if (file->Sequence > mi->last_sequence || mi->is_continuous ||
            (file->IsCompressed && !mi->is_extracted))
        {
            MSICABDATA data;
            MSIFILE *cursor = file;

            data.mi = mi;
            data.package = package;
            data.cb = installfiles_cb;
            data.user = &cursor;

            if (file->IsCompressed && !msi_cabextract(package, mi, &data))
            {
                ERR("Failed to extract cabinet: %s\n", debugstr_w(mi->cabinet));
                rc = ERROR_INSTALL_FAILURE;
                goto done;
            }
        }

        if (!file->IsCompressed)
        {
            WCHAR *source = msi_resolve_file_source(package, file);

            TRACE("copying %s to %s\n", debugstr_w(source), debugstr_w(file->TargetPath));

            if (!is_global_assembly)
            {
                create_folder(package, file->Component->Directory);
            }
            if (!is_global_assembly) msi_rollback_record_file( package, file->TargetPath );
            rc = copy_install_file(package, file, source);
            if (rc != ERROR_SUCCESS)
            {
                ERR("Failed to copy %s to %s (%u)\n", debugstr_w(source), debugstr_w(file->TargetPath), rc);
                rc = ERROR_INSTALL_FAILURE;
                free(source);
                goto done;
            }
            if (!is_global_assembly) file->state = msifs_installed;
            free(source);
        }
        else if (!is_global_assembly && file->state != msifs_installed &&
                 !(file->Attributes & msidbFileAttributesPatchAdded))
        {
            ERR("compressed file wasn't installed (%s)\n", debugstr_w(file->File));
            rc = ERROR_INSTALL_FAILURE;
            goto done;
        }
    }

    /* the global assemblies whose files are now in place, before the deferred actions sequenced after this one */
    rc = msi_install_global_assemblies( package );

done:
    msi_free_media_info(mi);
    return rc;
}

static MSIFILEPATCH *find_filepatch( MSIPACKAGE *package, UINT disk_id, const WCHAR *key )
{
    MSIFILEPATCH *patch;

    LIST_FOR_EACH_ENTRY( patch, &package->filepatches, MSIFILEPATCH, entry )
    {
        if (!patch->extracted && patch->disk_id == disk_id && !wcscmp( key, patch->File->File ))
            return patch;
    }
    return NULL;
}

static BOOL patchfiles_cb(MSIPACKAGE *package, LPCWSTR file, DWORD action,
                          LPWSTR *path, DWORD *attrs, PVOID user)
{
    MSIFILEPATCH *patch = *(MSIFILEPATCH **)user;

    if (action == MSICABEXTRACT_BEGINEXTRACT)
    {
        MSICOMPONENT *comp;

        if (is_registered_patch_media( package, patch->disk_id ) ||
            !(patch = find_filepatch( package, patch->disk_id, file ))) return FALSE;

        comp = patch->File->Component;
        comp->Action = msi_get_component_action( package, comp );
        if (!comp->Enabled || comp->Action != INSTALLSTATE_LOCAL)
        {
            TRACE("file %s component %s not installed or disabled\n",
                  debugstr_w(patch->File->File), debugstr_w(comp->Component));
            return FALSE;
        }

        patch->path = msi_create_temp_file( package->db );
        *path = wcsdup( patch->path );
        *attrs = patch->File->Attributes;
        *(MSIFILEPATCH **)user = patch;
    }
    else if (action == MSICABEXTRACT_FILEEXTRACTED)
    {
        patch->extracted = TRUE;
    }

    return TRUE;
}

#ifdef __REACTOS__
/* The DACL of an installed file, with the flags of its entries (inherited or not) */
static PSECURITY_DESCRIPTOR get_file_dacl( MSIPACKAGE *package, const WCHAR *path )
{
    PSECURITY_DESCRIPTOR sd = NULL;
    DWORD len = 0;

    msi_disable_fs_redirection( package );
    GetFileSecurityW( path, DACL_SECURITY_INFORMATION, NULL, 0, &len );
    if (len && (sd = malloc( len )) && !GetFileSecurityW( path, DACL_SECURITY_INFORMATION, sd, len, &len ))
    {
        free( sd );
        sd = NULL;
    }
    msi_revert_fs_redirection( package );
    return sd;
}
#endif

static UINT patch_file( MSIPACKAGE *package, MSIFILEPATCH *patch )
{
    UINT r = ERROR_SUCCESS;
    WCHAR *tmpfile = msi_create_temp_file( package->db );

    if (!tmpfile) return ERROR_INSTALL_FAILURE;
    if (apply_filepatch( package, patch->path, patch->File->TargetPath, tmpfile ))
    {
#ifdef __REACTOS__
        /* The patched file is made in the temporary folder and moved over the installed file: it takes the access
           rules of the installed file, not those of the temporary folder (a program that may read the folder of the
           installed file could not read the patched one) */
        PSECURITY_DESCRIPTOR sd = get_file_dacl( package, patch->File->TargetPath );
#endif
        msi_rollback_record_file( package, patch->File->TargetPath );
        msi_delete_file( package, patch->File->TargetPath );
        msi_move_file( package, tmpfile, patch->File->TargetPath, 0 );
#ifdef __REACTOS__
        if (sd)
        {
            msi_disable_fs_redirection( package );
            if (!SetFileSecurityW( patch->File->TargetPath, DACL_SECURITY_INFORMATION, sd ))
                WARN( "failed to set the security of %s: %lu\n", debugstr_w(patch->File->TargetPath), GetLastError() );
            msi_revert_fs_redirection( package );
            free( sd );
        }
#endif
    }
    else
    {
        WARN( "failed to patch %s: %#lx\n", debugstr_w(patch->File->TargetPath), GetLastError() );
        r = ERROR_INSTALL_FAILURE;
    }
    DeleteFileW( patch->path );
    DeleteFileW( tmpfile );
    free( tmpfile );
    return r;
}

UINT msi_patch_assembly( MSIPACKAGE *package, MSIASSEMBLY *assembly, MSIFILEPATCH *patch )
{
    UINT r = ERROR_FUNCTION_FAILED;
    IAssemblyName *name;
    IAssemblyEnum *iter;

    if (!(iter = msi_create_assembly_enum( package, assembly->display_name )))
        return ERROR_FUNCTION_FAILED;

    while ((IAssemblyEnum_GetNextAssembly( iter, NULL, &name, 0 ) == S_OK))
    {
        WCHAR *displayname, *path;
        DWORD len = 0;
        HRESULT hr;

        hr = IAssemblyName_GetDisplayName( name, NULL, &len, 0 );
        if (hr != E_NOT_SUFFICIENT_BUFFER || !(displayname = malloc( len * sizeof(WCHAR) )))
            break;

        hr = IAssemblyName_GetDisplayName( name, displayname, &len, 0 );
        if (FAILED( hr ))
        {
            free( displayname );
            break;
        }

        if ((path = msi_get_assembly_path( package, displayname )))
        {
            if (!msi_copy_file( package, path, patch->File->TargetPath, FALSE ))
            {
                ERR( "failed to copy file %s -> %s (%lu)\n", debugstr_w(path),
                     debugstr_w(patch->File->TargetPath), GetLastError() );
                free( path );
                free( displayname );
                IAssemblyName_Release( name );
                break;
            }
            r = patch_file( package, patch );
            free( path );
        }

        free( displayname );
        IAssemblyName_Release( name );
        if (r == ERROR_SUCCESS) break;
    }

    IAssemblyEnum_Release( iter );
    return r;
}

UINT ACTION_PatchFiles( MSIPACKAGE *package )
{
    MSIFILEPATCH *patch;
    MSIMEDIAINFO *mi;
    UINT rc = ERROR_SUCCESS;

    TRACE("%p\n", package);

    if (package->script == SCRIPT_NONE)
        return msi_schedule_action(package, SCRIPT_INSTALL, L"PatchFiles");

    mi = calloc( 1, sizeof(MSIMEDIAINFO) );

    TRACE("extracting files\n");

    LIST_FOR_EACH_ENTRY( patch, &package->filepatches, MSIFILEPATCH, entry )
    {
        MSIFILE *file = patch->File;
        MSICOMPONENT *comp = file->Component;

        rc = msi_load_media_info( package, patch->Sequence, mi );
        if (rc != ERROR_SUCCESS)
        {
            ERR("Unable to load media info for %s (%u)\n", debugstr_w(file->File), rc);
            rc = ERROR_FUNCTION_FAILED;
            goto done;
        }
        comp->Action = msi_get_component_action( package, comp );
        if (!comp->Enabled || comp->Action != INSTALLSTATE_LOCAL) continue;

        if (!patch->extracted)
        {
            MSICABDATA data;
            MSIFILEPATCH *cursor = patch;

            rc = ready_media( package, TRUE, mi );
            if (rc != ERROR_SUCCESS)
            {
                ERR("Failed to ready media for %s\n", debugstr_w(file->File));
                goto done;
            }
            data.mi      = mi;
            data.package = package;
            data.cb      = patchfiles_cb;
            data.user    = &cursor;

            if (!msi_cabextract( package, mi, &data ))
            {
                ERR("Failed to extract cabinet: %s\n", debugstr_w(mi->cabinet));
                rc = ERROR_INSTALL_FAILURE;
                goto done;
            }
        }
    }

    TRACE("applying patches\n");

    LIST_FOR_EACH_ENTRY( patch, &package->filepatches, MSIFILEPATCH, entry )
    {
        MSICOMPONENT *comp = patch->File->Component;

        if (msi_is_global_assembly( comp ) || !patch->path) continue;

        /* a file that InstallFiles did not write (an older copy stays in place,
           or the file is another variant of a shared component) is not patched */
        if (patch->File->state == msifs_skipped || patch->File->state == msifs_present ||
            patch->File->state == msifs_hashmatch)
        {
            TRACE("file %s not installed, not patching\n", debugstr_w(patch->File->File));
            continue;
        }

        rc = patch_file( package, patch );
        if (rc && !(patch->Attributes & msidbPatchAttributesNonVital))
        {
            ERR("Failed to apply patch to file: %s\n", debugstr_w(patch->File->File));
            break;
        }
    }

done:
    msi_free_media_info(mi);
    return rc;
}

#define is_dot_dir(x) ((x[0] == '.') && ((x[1] == 0) || ((x[1] == '.') && (x[2] == 0))))

struct file_list
{
    struct list entry;
    LPWSTR sourcename;
    LPWSTR destname;
    LPWSTR source;
    LPWSTR dest;
};

static BOOL move_file( MSIPACKAGE *package, const WCHAR *source, const WCHAR *dest, int options )
{
    BOOL ret;

    if (msi_get_file_attributes( package, source ) == FILE_ATTRIBUTE_DIRECTORY ||
        msi_get_file_attributes( package, dest ) == FILE_ATTRIBUTE_DIRECTORY)
    {
        WARN("Source or dest is directory, not moving\n");
        return FALSE;
    }

    if (options == msidbMoveFileOptionsMove)
    {
        TRACE("moving %s -> %s\n", debugstr_w(source), debugstr_w(dest));
        msi_rollback_record_file( package, dest );
        ret = msi_move_file( package, source, dest, MOVEFILE_REPLACE_EXISTING );
        if (!ret)
        {
            WARN( "msi_move_file failed: %lu\n", GetLastError() );
            return FALSE;
        }
        msi_rollback_record_move( package, source, dest );
    }
    else
    {
        TRACE("copying %s -> %s\n", debugstr_w(source), debugstr_w(dest));
        msi_rollback_record_file( package, dest );
        ret = msi_copy_file( package, source, dest, FALSE );
        if (!ret)
        {
            WARN( "copy_file failed: %lu\n", GetLastError() );
            return FALSE;
        }
    }

    return TRUE;
}

static WCHAR *wildcard_to_file( const WCHAR *wildcard, const WCHAR *filename )
{
    const WCHAR *ptr;
    WCHAR *path;
    DWORD dirlen, pathlen;

    ptr = wcsrchr(wildcard, '\\');
    dirlen = ptr - wildcard + 1;

    pathlen = dirlen + lstrlenW(filename) + 1;
    if (!(path = malloc(pathlen * sizeof(WCHAR)))) return NULL;

    lstrcpynW(path, wildcard, dirlen + 1);
    lstrcatW(path, filename);

    return path;
}

static void free_file_entry(struct file_list *file)
{
    free(file->source);
    free(file->dest);
    free(file);
}

static void free_list(struct file_list *list)
{
    while (!list_empty(&list->entry))
    {
        struct file_list *file = LIST_ENTRY(list_head(&list->entry), struct file_list, entry);

        list_remove(&file->entry);
        free_file_entry(file);
    }
}

static BOOL add_wildcard( struct file_list *files, const WCHAR *source, WCHAR *dest )
{
    struct file_list *new, *file;
    WCHAR *ptr, *filename;
    DWORD size;

    new = calloc(1, sizeof(*new));
    if (!new)
        return FALSE;

    new->source = wcsdup(source);
    ptr = wcsrchr(dest, '\\') + 1;
    filename = wcsrchr(new->source, '\\') + 1;

    new->sourcename = filename;

    if (*ptr)
        new->destname = ptr;
    else
        new->destname = new->sourcename;

    size = (ptr - dest) + lstrlenW(filename) + 1;
    new->dest = malloc(size * sizeof(WCHAR));
    if (!new->dest)
    {
        free_file_entry(new);
        return FALSE;
    }

    lstrcpynW(new->dest, dest, ptr - dest + 1);
    lstrcatW(new->dest, filename);

    if (list_empty(&files->entry))
    {
        list_add_head(&files->entry, &new->entry);
        return TRUE;
    }

    LIST_FOR_EACH_ENTRY(file, &files->entry, struct file_list, entry)
    {
        if (wcscmp( source, file->source ) < 0)
        {
            list_add_before(&file->entry, &new->entry);
            return TRUE;
        }
    }

    list_add_after(&file->entry, &new->entry);
    return TRUE;
}

static BOOL move_files_wildcard( MSIPACKAGE *package, const WCHAR *source, WCHAR *dest, int options )
{
    WIN32_FIND_DATAW wfd;
    HANDLE hfile;
    LPWSTR path;
    BOOL res;
    struct file_list files, *file;
    DWORD size;

    hfile = msi_find_first_file( package, source, &wfd );
    if (hfile == INVALID_HANDLE_VALUE) return FALSE;

    list_init(&files.entry);

    for (res = TRUE; res; res = msi_find_next_file( package, hfile, &wfd ))
    {
        if (is_dot_dir(wfd.cFileName)) continue;

        path = wildcard_to_file( source, wfd.cFileName );
        if (!path)
        {
            res = FALSE;
            goto done;
        }

        add_wildcard(&files, path, dest);
        free(path);
    }

    /* no files match the wildcard */
    if (list_empty(&files.entry))
        goto done;

    /* only the first wildcard match gets renamed to dest */
    file = LIST_ENTRY(list_head(&files.entry), struct file_list, entry);
    size = (wcsrchr(file->dest, '\\') - file->dest) + lstrlenW(file->destname) + 2;
    file->dest = realloc(file->dest, size * sizeof(WCHAR));
    if (!file->dest)
    {
        res = FALSE;
        goto done;
    }

    /* file->dest may be shorter after the reallocation, so add a NULL
     * terminator.  This is needed for the call to wcsrchr, as there will no
     * longer be a NULL terminator within the bounds of the allocation in this case.
     */
    file->dest[size - 1] = '\0';
    lstrcpyW(wcsrchr(file->dest, '\\') + 1, file->destname);

    while (!list_empty(&files.entry))
    {
        file = LIST_ENTRY(list_head(&files.entry), struct file_list, entry);

        move_file( package, file->source, file->dest, options );

        list_remove(&file->entry);
        free_file_entry(file);
    }

    res = TRUE;

done:
    free_list(&files);
    FindClose(hfile);
    return res;
}

void msi_reduce_to_long_filename( WCHAR *filename )
{
    WCHAR *p = wcschr( filename, '|' );
    if (p) memmove( filename, p + 1, (lstrlenW( p + 1 ) + 1) * sizeof(WCHAR) );
}

static UINT ITERATE_MoveFiles( MSIRECORD *rec, LPVOID param )
{
    MSIPACKAGE *package = param;
    MSIRECORD *uirow;
    MSICOMPONENT *comp;
    LPCWSTR sourcename, component;
    LPWSTR sourcedir, destname = NULL, destdir = NULL, source = NULL, dest = NULL;
    int options;
    DWORD size;
    BOOL wildcards;

    component = MSI_RecordGetString(rec, 2);
    comp = msi_get_loaded_component(package, component);
    if (!comp)
        return ERROR_SUCCESS;

    comp->Action = msi_get_component_action( package, comp );
    if (comp->Action != INSTALLSTATE_LOCAL)
    {
        TRACE("component not scheduled for installation %s\n", debugstr_w(component));
        return ERROR_SUCCESS;
    }

    sourcename = MSI_RecordGetString(rec, 3);
    options = MSI_RecordGetInteger(rec, 7);

    sourcedir = msi_dup_property(package->db, MSI_RecordGetString(rec, 5));
    if (!sourcedir)
        goto done;

    destdir = msi_dup_property(package->db, MSI_RecordGetString(rec, 6));
    if (!destdir)
        goto done;

    if (!sourcename)
    {
        if (msi_get_file_attributes( package, sourcedir ) == INVALID_FILE_ATTRIBUTES)
            goto done;

        source = wcsdup(sourcedir);
        if (!source)
            goto done;
    }
    else
    {
        size = lstrlenW(sourcedir) + lstrlenW(sourcename) + 2;
        source = malloc(size * sizeof(WCHAR));
        if (!source)
            goto done;

        lstrcpyW(source, sourcedir);
        if (source[lstrlenW(source) - 1] != '\\')
            lstrcatW(source, L"\\");
        lstrcatW(source, sourcename);
    }

    wildcards = wcschr(source, '*') || wcschr(source, '?');

    if (MSI_RecordIsNull(rec, 4))
    {
        if (!wildcards)
        {
            WCHAR *p;
            if (sourcename)
                destname = wcsdup(sourcename);
            else if ((p = wcsrchr(sourcedir, '\\')))
                destname = wcsdup(p + 1);
            else
                destname = wcsdup(sourcedir);
            if (!destname)
                goto done;
        }
    }
    else
    {
        destname = wcsdup(MSI_RecordGetString(rec, 4));
        if (destname) msi_reduce_to_long_filename(destname);
    }

    size = 0;
    if (destname)
        size = lstrlenW(destname);

    size += lstrlenW(destdir) + 2;
    dest = malloc(size * sizeof(WCHAR));
    if (!dest)
        goto done;

    lstrcpyW(dest, destdir);
    if (dest[lstrlenW(dest) - 1] != '\\')
        lstrcatW(dest, L"\\");

    if (destname)
        lstrcatW(dest, destname);

    if (msi_get_file_attributes( package, destdir ) == INVALID_FILE_ATTRIBUTES)
    {
        if (!msi_create_full_path( package, destdir ))
        {
            WARN( "failed to create directory %lu\n", GetLastError() );
            goto done;
        }
    }

    if (!wildcards)
        move_file( package, source, dest, options );
    else
        move_files_wildcard( package, source, dest, options );

done:
    uirow = MSI_CreateRecord( 9 );
    MSI_RecordSetStringW( uirow, 1, MSI_RecordGetString(rec, 1) );
    MSI_RecordSetInteger( uirow, 6, 1 ); /* FIXME */
    MSI_RecordSetStringW( uirow, 9, destdir );
    MSI_ProcessMessage(package, INSTALLMESSAGE_ACTIONDATA, uirow);
    msiobj_release( &uirow->hdr );

    free(sourcedir);
    free(destdir);
    free(destname);
    free(source);
    free(dest);

    return ERROR_SUCCESS;
}

UINT ACTION_MoveFiles( MSIPACKAGE *package )
{
    MSIQUERY *view;
    UINT rc;

    if (package->script == SCRIPT_NONE)
        return msi_schedule_action(package, SCRIPT_INSTALL, L"MoveFiles");

    rc = MSI_DatabaseOpenViewW(package->db, L"SELECT * FROM `MoveFile`", &view);
    if (rc != ERROR_SUCCESS)
        return ERROR_SUCCESS;

    rc = MSI_IterateRecords(view, NULL, ITERATE_MoveFiles, package);
    msiobj_release(&view->hdr);
    return rc;
}

static WCHAR *get_duplicate_filename( MSIPACKAGE *package, MSIRECORD *row, const WCHAR *file_key, const WCHAR *src )
{
    DWORD len;
    WCHAR *dst_name, *dst_path, *dst;

    if (MSI_RecordIsNull( row, 4 ))
    {
        len = lstrlenW( src ) + 1;
        if (!(dst_name = malloc( len * sizeof(WCHAR)))) return NULL;
        lstrcpyW( dst_name, wcsrchr( src, '\\' ) + 1 );
    }
    else
    {
        MSI_RecordGetStringW( row, 4, NULL, &len );
        if (!(dst_name = malloc( ++len * sizeof(WCHAR) ))) return NULL;
        MSI_RecordGetStringW( row, 4, dst_name, &len );
        msi_reduce_to_long_filename( dst_name );
    }

    if (MSI_RecordIsNull( row, 5 ))
    {
        WCHAR *p;
        dst_path = wcsdup( src );
        p = wcsrchr( dst_path, '\\' );
        if (p) *p = 0;
    }
    else
    {
        const WCHAR *dst_key = MSI_RecordGetString( row, 5 );

        dst_path = wcsdup( msi_get_target_folder( package, dst_key ) );
        if (!dst_path)
        {
            /* try a property */
            dst_path = msi_dup_property( package->db, dst_key );
            if (!dst_path)
            {
                FIXME("Unable to get destination folder, try AppSearch properties\n");
                free( dst_name );
                return NULL;
            }
        }
    }

    dst = msi_build_directory_name( 2, dst_path, dst_name );
    msi_create_full_path( package, dst_path );

    free( dst_name );
    free( dst_path );
    return dst;
}

static UINT ITERATE_DuplicateFiles(MSIRECORD *row, LPVOID param)
{
    MSIPACKAGE *package = param;
    LPWSTR dest;
    LPCWSTR file_key, component;
    MSICOMPONENT *comp;
    MSIRECORD *uirow;
    MSIFILE *file;

    component = MSI_RecordGetString(row,2);
    comp = msi_get_loaded_component(package, component);
    if (!comp)
        return ERROR_SUCCESS;

    comp->Action = msi_get_component_action( package, comp );
    if (comp->Action != INSTALLSTATE_LOCAL)
    {
        TRACE("component not scheduled for installation %s\n", debugstr_w(component));
        return ERROR_SUCCESS;
    }

    file_key = MSI_RecordGetString(row,3);
    if (!file_key)
    {
        ERR("Unable to get file key\n");
        return ERROR_FUNCTION_FAILED;
    }

    file = msi_get_loaded_file( package, file_key );
    if (!file)
    {
        ERR("Original file unknown %s\n", debugstr_w(file_key));
        return ERROR_SUCCESS;
    }

    dest = get_duplicate_filename( package, row, file_key, file->TargetPath );
    if (!dest)
    {
        WARN("Unable to get duplicate filename\n");
        return ERROR_SUCCESS;
    }

    TRACE("Duplicating file %s to %s\n", debugstr_w(file->TargetPath), debugstr_w(dest));
    if (!msi_copy_file( package, file->TargetPath, dest, TRUE ))
    {
        WARN( "failed to copy file %s -> %s (%lu)\n",
              debugstr_w(file->TargetPath), debugstr_w(dest), GetLastError() );
    }
    FIXME("We should track these duplicate files as well\n");

    uirow = MSI_CreateRecord( 9 );
    MSI_RecordSetStringW( uirow, 1, MSI_RecordGetString( row, 1 ) );
    MSI_RecordSetInteger( uirow, 6, file->FileSize );
    MSI_RecordSetStringW( uirow, 9, MSI_RecordGetString( row, 5 ) );
    MSI_ProcessMessage(package, INSTALLMESSAGE_ACTIONDATA, uirow);
    msiobj_release( &uirow->hdr );

    free(dest);
    return ERROR_SUCCESS;
}

UINT ACTION_DuplicateFiles(MSIPACKAGE *package)
{
    MSIQUERY *view;
    UINT rc;

    if (package->script == SCRIPT_NONE)
        return msi_schedule_action(package, SCRIPT_INSTALL, L"DuplicateFiles");

    rc = MSI_DatabaseOpenViewW(package->db, L"SELECT * FROM `DuplicateFile`", &view);
    if (rc != ERROR_SUCCESS)
        return ERROR_SUCCESS;

    rc = MSI_IterateRecords(view, NULL, ITERATE_DuplicateFiles, package);
    msiobj_release(&view->hdr);
    return rc;
}

static UINT ITERATE_RemoveDuplicateFiles( MSIRECORD *row, LPVOID param )
{
    MSIPACKAGE *package = param;
    LPWSTR dest;
    LPCWSTR file_key, component;
    MSICOMPONENT *comp;
    MSIRECORD *uirow;
    MSIFILE *file;

    component = MSI_RecordGetString( row, 2 );
    comp = msi_get_loaded_component( package, component );
    if (!comp)
        return ERROR_SUCCESS;

    comp->Action = msi_get_component_action( package, comp );
    if (comp->Action != INSTALLSTATE_ABSENT)
    {
        TRACE("component not scheduled for removal %s\n", debugstr_w(component));
        return ERROR_SUCCESS;
    }

    file_key = MSI_RecordGetString( row, 3 );
    if (!file_key)
    {
        ERR("Unable to get file key\n");
        return ERROR_FUNCTION_FAILED;
    }

    file = msi_get_loaded_file( package, file_key );
    if (!file)
    {
        ERR("Original file unknown %s\n", debugstr_w(file_key));
        return ERROR_SUCCESS;
    }

    dest = get_duplicate_filename( package, row, file_key, file->TargetPath );
    if (!dest)
    {
        WARN("Unable to get duplicate filename\n");
        return ERROR_SUCCESS;
    }

    TRACE("Removing duplicate %s of %s\n", debugstr_w(dest), debugstr_w(file->TargetPath));
    if (!msi_delete_file( package, dest ))
    {
        WARN( "failed to delete duplicate file %s (%lu)\n", debugstr_w(dest), GetLastError() );
    }

    uirow = MSI_CreateRecord( 9 );
    MSI_RecordSetStringW( uirow, 1, MSI_RecordGetString( row, 1 ) );
    MSI_RecordSetStringW( uirow, 9, MSI_RecordGetString( row, 5 ) );
    MSI_ProcessMessage(package, INSTALLMESSAGE_ACTIONDATA, uirow);
    msiobj_release( &uirow->hdr );

    free(dest);
    return ERROR_SUCCESS;
}

UINT ACTION_RemoveDuplicateFiles( MSIPACKAGE *package )
{
    MSIQUERY *view;
    UINT rc;

    if (package->script == SCRIPT_NONE)
        return msi_schedule_action(package, SCRIPT_INSTALL, L"RemoveDuplicateFiles");

    rc = MSI_DatabaseOpenViewW( package->db, L"SELECT * FROM `DuplicateFile`", &view );
    if (rc != ERROR_SUCCESS)
        return ERROR_SUCCESS;

    rc = MSI_IterateRecords( view, NULL, ITERATE_RemoveDuplicateFiles, package );
    msiobj_release( &view->hdr );
    return rc;
}

static BOOL verify_comp_for_removal(MSICOMPONENT *comp, UINT install_mode)
{
    /* special case */
    if (comp->Action != INSTALLSTATE_SOURCE &&
        comp->Attributes & msidbComponentAttributesSourceOnly &&
        (install_mode == msidbRemoveFileInstallModeOnRemove ||
         install_mode == msidbRemoveFileInstallModeOnBoth)) return TRUE;

    switch (comp->Action)
    {
    case INSTALLSTATE_LOCAL:
    case INSTALLSTATE_SOURCE:
        if (install_mode == msidbRemoveFileInstallModeOnInstall ||
            install_mode == msidbRemoveFileInstallModeOnBoth) return TRUE;
        break;
    case INSTALLSTATE_ABSENT:
        if (install_mode == msidbRemoveFileInstallModeOnRemove ||
            install_mode == msidbRemoveFileInstallModeOnBoth) return TRUE;
        break;
    default: break;
    }
    return FALSE;
}

static UINT ITERATE_RemoveFiles(MSIRECORD *row, LPVOID param)
{
    MSIPACKAGE *package = param;
    MSICOMPONENT *comp;
    MSIRECORD *uirow;
    LPCWSTR component, dirprop;
    UINT install_mode;
    LPWSTR dir = NULL, path = NULL, filename = NULL;
    DWORD size;
    UINT ret = ERROR_SUCCESS;

    component = MSI_RecordGetString(row, 2);
    dirprop = MSI_RecordGetString(row, 4);
    install_mode = MSI_RecordGetInteger(row, 5);

    comp = msi_get_loaded_component(package, component);
    if (!comp)
        return ERROR_SUCCESS;

    comp->Action = msi_get_component_action( package, comp );
    if (!verify_comp_for_removal(comp, install_mode))
    {
        TRACE("Skipping removal due to install mode\n");
        return ERROR_SUCCESS;
    }
    if (comp->assembly && !comp->assembly->application)
    {
        return ERROR_SUCCESS;
    }
    if (comp->Attributes & msidbComponentAttributesPermanent)
    {
        TRACE("permanent component, not removing file\n");
        return ERROR_SUCCESS;
    }

    dir = msi_dup_property(package->db, dirprop);
    if (!dir)
    {
        WARN("directory property has no value\n");
        return ERROR_SUCCESS;
    }
    size = 0;
    if ((filename = wcsdup( MSI_RecordGetString(row, 3) )))
    {
        msi_reduce_to_long_filename( filename );
        size = lstrlenW( filename );
    }
    size += lstrlenW(dir) + 2;
    path = malloc(size * sizeof(WCHAR));
    if (!path)
    {
        ret = ERROR_OUTOFMEMORY;
        goto done;
    }

    if (filename)
    {
        lstrcpyW(path, dir);
        PathAddBackslashW(path);
        lstrcatW(path, filename);

        TRACE("Deleting misc file: %s\n", debugstr_w(path));
#ifdef __REACTOS__
        /* the FileName of the RemoveFile table may hold the wildcards * and ? (Windows Installer SDK, RemoveFile
           table): every matching file of the directory goes, directories never */
        if (wcspbrk( filename, L"*?" ))
        {
            WIN32_FIND_DATAW wfd;
            HANDLE find = msi_find_first_file( package, path, &wfd );
            BOOL more = find != INVALID_HANDLE_VALUE;

            for (; more; more = msi_find_next_file( package, find, &wfd ))
            {
                WCHAR *match;

                if (wfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                if (!(match = msi_build_directory_name( 2, dir, wfd.cFileName ))) continue;
                msi_delete_file( package, match );
                free( match );
            }
            if (find != INVALID_HANDLE_VALUE) FindClose( find );
        }
        else
#endif
        msi_delete_file( package, path );
    }
    else
    {
        TRACE("Removing misc directory: %s\n", debugstr_w(dir));
        msi_remove_directory( package, dir );
    }

done:
    uirow = MSI_CreateRecord( 9 );
    MSI_RecordSetStringW( uirow, 1, MSI_RecordGetString(row, 1) );
    MSI_RecordSetStringW( uirow, 9, dir );
    MSI_ProcessMessage(package, INSTALLMESSAGE_ACTIONDATA, uirow);
    msiobj_release( &uirow->hdr );

    free(filename);
    free(path);
    free(dir);
    return ret;
}

static void remove_folder( MSIFOLDER *folder )
{
    FolderList *fl;

    LIST_FOR_EACH_ENTRY( fl, &folder->children, FolderList, entry )
    {
        remove_folder( fl->folder );
    }
    if (!folder->persistent && folder->State != FOLDER_STATE_REMOVED)
    {
        if (RemoveDirectoryW( folder->ResolvedTarget )) folder->State = FOLDER_STATE_REMOVED;
    }
}

/* Directories that belong to the system or to the user, never to a product. The Directory table
 * names them as the parents of the product's own directories (usually with DefaultDir "."). */
static const WCHAR * const system_folder_names[] =
{
    L"TARGETDIR", L"ROOTDRIVE", L"AdminToolsFolder", L"AppDataFolder", L"CommonAppDataFolder",
    L"CommonFilesFolder", L"CommonFiles64Folder", L"DesktopFolder", L"FavoritesFolder", L"FontsFolder",
    L"LocalAppDataFolder", L"MyPicturesFolder", L"NetHoodFolder", L"PersonalFolder", L"PrintHoodFolder",
    L"ProgramFilesFolder", L"ProgramFiles64Folder", L"ProgramMenuFolder", L"RecentFolder", L"SendToFolder",
    L"StartMenuFolder", L"StartupFolder", L"System16Folder", L"SystemFolder", L"System64Folder",
    L"TempFolder", L"TemplateFolder", L"WindowsFolder", L"WindowsVolume",
};

static BOOL same_folder_path( const WCHAR *a, const WCHAR *b )
{
    size_t la = lstrlenW( a ), lb = lstrlenW( b );

    while (la && a[la - 1] == '\\') la--;
    while (lb && b[lb - 1] == '\\') lb--;
    return la == lb && !_wcsnicmp( a, b, la );
}

/* a folder the removal of empty directories must never touch */
static BOOL is_protected_folder( MSIPACKAGE *package, MSIFOLDER *folder )
{
    UINT i;

    if (!folder->Parent || !folder->Parent[0]) return TRUE;                  /* root of the tree */
    if (!folder->TargetDefault || !folder->TargetDefault[0]) return TRUE;    /* same path as its parent */
    if (!folder->ResolvedTarget || lstrlenW( folder->ResolvedTarget ) <= 3) return TRUE; /* drive root */
    if (folder->persistent) return TRUE;                                     /* CreateFolder, RemoveFolders owns it */

    for (i = 0; i < ARRAY_SIZE(system_folder_names); i++)
    {
        WCHAR *path;
        BOOL same;

        if (!wcsicmp( folder->Directory, system_folder_names[i] )) return TRUE;
        /* TARGETDIR is the root of the tree, but for an installed product it is resolved to the
           InstallLocation, which is the product's own directory (INSTALLLOCATION): it must not
           protect that one. The drive root check above covers the real root. */
        if (!wcsicmp( system_folder_names[i], L"TARGETDIR" ) || !wcsicmp( system_folder_names[i], L"ROOTDRIVE" )) continue;
        if (!(path = msi_dup_property( package->db, system_folder_names[i] ))) continue;
        same = same_folder_path( path, folder->ResolvedTarget );
        free( path );
        if (same) return TRUE;
    }
    return FALSE;
}

/* a folder that a component that stays installed, or is being installed, lives in. A component
 * that gets no action and was never installed (it belongs to a feature that was not installed,
 * e.g. ADDLOCAL named other features) does not keep its directory. */
static BOOL is_folder_in_use( MSIPACKAGE *package, MSIFOLDER *folder )
{
    MSICOMPONENT *comp;

    LIST_FOR_EACH_ENTRY( comp, &package->components, MSICOMPONENT, entry )
    {
        if (!comp->Directory || wcscmp( comp->Directory, folder->Directory )) continue;

        switch (msi_get_component_action( package, comp ))
        {
        case INSTALLSTATE_ABSENT:
            break;
        case INSTALLSTATE_LOCAL:
        case INSTALLSTATE_SOURCE:
            return TRUE;
        default:
            if (comp->Installed == INSTALLSTATE_LOCAL || comp->Installed == INSTALLSTATE_SOURCE) return TRUE;
            break;
        }
    }
    return FALSE;
}

/* "path" is a directory strictly below "base" */
static BOOL is_below_folder( const WCHAR *path, const WCHAR *base )
{
    size_t len = lstrlenW( base );

    while (len && base[len - 1] == '\\') len--;
    return len && !_wcsnicmp( path, base, len ) && path[len] == '\\';
}

/* Windows removes the directories a product used when they are empty afterwards: the directory
 * itself and the chain of parent directories of the Directory table up to, but not including, a
 * system folder. RemoveDirectory fails on one that still has content, which ends the walk. */
void msi_remove_empty_folders( MSIPACKAGE *package, MSIFOLDER *folder, BOOL include_self )
{
    MSIFOLDER *next;

    while (folder)
    {
        if (!include_self)
        {
            if (!folder->Parent || !(next = msi_get_loaded_folder( package, folder->Parent )) || next == folder) return;
            if (!folder->ResolvedTarget || !next->ResolvedTarget) return;
            if (!is_below_folder( folder->ResolvedTarget, next->ResolvedTarget )) return;
            folder = next;
        }
        include_self = FALSE;

        if (is_protected_folder( package, folder ) || is_folder_in_use( package, folder )) return;
        if (folder->State != FOLDER_STATE_REMOVED)
        {
            if (!msi_remove_directory( package, folder->ResolvedTarget )) return;
            folder->State = FOLDER_STATE_REMOVED;
        }
    }
}

UINT ACTION_RemoveFiles( MSIPACKAGE *package )
{
    MSIQUERY *view;
    MSICOMPONENT *comp;
    MSIFILE *file;
    UINT r;

    if (package->script == SCRIPT_NONE)
        return msi_schedule_action(package, SCRIPT_INSTALL, L"RemoveFiles");

    if (package->script == SCRIPT_ROLLBACK)
    {
        /* The rollback of InstallFiles: what this installation wrote is deleted or restored by its undo log, in the
           directories it recorded (msi_rollback_finish), and a file or folder that was there before stays. Nothing
           is deleted here by path: a target directory that a user can write may be a junction by now. */
        LIST_FOR_EACH_ENTRY( comp, &package->components, MSICOMPONENT, entry )
        {
            comp->Action = msi_get_component_action( package, comp );
            if (comp->Action == INSTALLSTATE_ABSENT && comp->assembly && !comp->assembly->application &&
                !(comp->Attributes & msidbComponentAttributesPermanent))
                msi_uninstall_assembly( package, comp );
        }
        return ERROR_SUCCESS;
    }

    r = MSI_DatabaseOpenViewW(package->db, L"SELECT * FROM `RemoveFile`", &view);
    if (r == ERROR_SUCCESS)
    {
        r = MSI_IterateRecords(view, NULL, ITERATE_RemoveFiles, package);
        msiobj_release(&view->hdr);
        if (r != ERROR_SUCCESS)
            return r;
    }

    LIST_FOR_EACH_ENTRY( file, &package->files, MSIFILE, entry )
    {
        MSIRECORD *uirow;
        VS_FIXEDFILEINFO *ver;

        comp = file->Component;
        file_update_ui( package, file, L"RemoveFiles" );

        comp->Action = msi_get_component_action( package, comp );
        if (comp->Action != INSTALLSTATE_ABSENT || comp->Installed == INSTALLSTATE_SOURCE)
            continue;

        if (comp->assembly && !comp->assembly->application)
            continue;

        if (comp->Attributes & msidbComponentAttributesPermanent)
        {
            TRACE("permanent component, not removing file\n");
            continue;
        }

        if (file->Version)
        {
            ver = msi_get_disk_file_version( package, file->TargetPath );
            if (ver && msi_compare_file_versions( ver, file->Version ) > 0)
            {
                TRACE("newer version detected, not removing file\n");
                free( ver );
                continue;
            }
            free( ver );
        }

        if (file->state == msifs_installed)
            WARN("removing installed file %s\n", debugstr_w(file->TargetPath));

        TRACE("removing %s\n", debugstr_w(file->File) );

        msi_set_file_attributes( package, file->TargetPath, FILE_ATTRIBUTE_NORMAL );
        if (!msi_delete_file( package, file->TargetPath ))
        {
            WARN( "failed to delete %s (%lu)\n",  debugstr_w(file->TargetPath), GetLastError() );
        }
        file->state = msifs_missing;

        uirow = MSI_CreateRecord( 9 );
        MSI_RecordSetStringW( uirow, 1, file->FileName );
        MSI_RecordSetStringW( uirow, 9, comp->Directory );
        MSI_ProcessMessage(package, INSTALLMESSAGE_ACTIONDATA, uirow);
        msiobj_release( &uirow->hdr );
    }

    LIST_FOR_EACH_ENTRY( comp, &package->components, MSICOMPONENT, entry )
    {
        comp->Action = msi_get_component_action( package, comp );
        if (comp->Action != INSTALLSTATE_ABSENT) continue;

        if (comp->Attributes & msidbComponentAttributesPermanent)
        {
            TRACE("permanent component, not removing directory\n");
            continue;
        }
        if (comp->assembly && !comp->assembly->application)
            msi_uninstall_assembly( package, comp );
        else
        {
            MSIFOLDER *folder = msi_get_loaded_folder( package, comp->Directory );
            if (folder)
            {
                remove_folder( folder );
                msi_remove_empty_folders( package, folder, FALSE );
            }
        }
    }
    return ERROR_SUCCESS;
}
