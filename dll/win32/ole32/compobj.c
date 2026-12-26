/*
 *	COMPOBJ library
 *
 *	Copyright 1995	Martin von Loewis
 *	Copyright 1998	Justin Bradford
 *      Copyright 1999  Francis Beaudet
 *      Copyright 1999  Sylvain St-Germain
 *      Copyright 2002  Marcus Meissner
 *      Copyright 2004  Mike Hearn
 *      Copyright 2005-2006 Robert Shearman (for CodeWeavers)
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
 *
 * Note
 * 1. COINIT_MULTITHREADED is 0; it is the lack of COINIT_APARTMENTTHREADED
 *    Therefore do not test against COINIT_MULTITHREADED
 *
 * TODO list:           (items bunched together depend on each other)
 *
 *   - Implement the OXID resolver so we don't need magic endpoint names for
 *     clients and servers to meet up
 *
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>

#define COBJMACROS
#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winreg.h"
#include "winuser.h"
#define USE_COM_CONTEXT_DEF
#include "objbase.h"
#include "ole2.h"
#include "ole2ver.h"
#include "ctxtcall.h"
#include "dde.h"
#include "servprov.h"
#include "sddl.h"

#ifndef __REACTOS__
#include "initguid.h"
#endif
#include "compobj_private.h"
#include "moniker.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ole);

/****************************************************************************
 * This section defines variables internal to the COM module.
 */

enum comclass_miscfields
{
    MiscStatus          = 1,
    MiscStatusIcon      = 2,
    MiscStatusContent   = 4,
    MiscStatusThumbnail = 8,
    MiscStatusDocPrint  = 16
};

struct comclassredirect_data
{
    ULONG size;
    ULONG flags;
    DWORD model;
    GUID  clsid;
    GUID  alias;
    GUID  clsid2;
    GUID  tlbid;
    ULONG name_len;
    ULONG name_offset;
    ULONG progid_len;
    ULONG progid_offset;
    ULONG clrdata_len;
    ULONG clrdata_offset;
    DWORD miscstatus;
    DWORD miscstatuscontent;
    DWORD miscstatusthumbnail;
    DWORD miscstatusicon;
    DWORD miscstatusdocprint;
};

struct ifacepsredirect_data
{
    ULONG size;
    DWORD mask;
    GUID  iid;
    ULONG nummethods;
    GUID  tlbid;
    GUID  base;
    ULONG name_len;
    ULONG name_offset;
};

struct progidredirect_data
{
    ULONG size;
    DWORD reserved;
    ULONG clsid_offset;
};

enum class_reg_data_origin
{
    CLASS_REG_ACTCTX,
    CLASS_REG_REGISTRY,
};

struct class_reg_data
{
    enum class_reg_data_origin origin;
    union
    {
        struct
        {
            const WCHAR *module_name;
            DWORD threading_model;
            HANDLE hactctx;
        } actctx;
        HKEY hkey;
    } u;
};

static inline enum comclass_miscfields dvaspect_to_miscfields(DWORD aspect)
{
    switch (aspect)
    {
    case DVASPECT_CONTENT:
        return MiscStatusContent;
    case DVASPECT_THUMBNAIL:
        return MiscStatusThumbnail;
    case DVASPECT_ICON:
        return MiscStatusIcon;
    case DVASPECT_DOCPRINT:
        return MiscStatusDocPrint;
    default:
        return MiscStatus;
    };
}

BOOL actctx_get_miscstatus(const CLSID *clsid, DWORD aspect, DWORD *status)
{
    ACTCTX_SECTION_KEYED_DATA data;

    data.cbSize = sizeof(data);
    if (FindActCtxSectionGuid(0, NULL, ACTIVATION_CONTEXT_SECTION_COM_SERVER_REDIRECTION,
                              clsid, &data))
    {
        struct comclassredirect_data *comclass = (struct comclassredirect_data*)data.lpData;
        enum comclass_miscfields misc = dvaspect_to_miscfields(aspect);
        ULONG miscmask = (comclass->flags >> 8) & 0xff;

        if (!(miscmask & misc))
        {
            if (!(miscmask & MiscStatus))
            {
                *status = 0;
                return TRUE;
            }
            misc = MiscStatus;
        }

        switch (misc)
        {
        case MiscStatus:
            *status = comclass->miscstatus;
            break;
        case MiscStatusIcon:
            *status = comclass->miscstatusicon;
            break;
        case MiscStatusContent:
            *status = comclass->miscstatuscontent;
            break;
        case MiscStatusThumbnail:
            *status = comclass->miscstatusthumbnail;
            break;
        case MiscStatusDocPrint:
            *status = comclass->miscstatusdocprint;
            break;
        default:
           ;
        };

        return TRUE;
    }
    else
        return FALSE;
}

/* wrapper for NtCreateKey that creates the key recursively if necessary */
static NTSTATUS create_key( HKEY *retkey, ACCESS_MASK access, const OBJECT_ATTRIBUTES *attr )
{
    NTSTATUS status = NtCreateKey( (HANDLE *)retkey, access, attr, 0, NULL, 0, NULL );

    if (status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        HANDLE subkey;
        WCHAR *buffer = attr->ObjectName->Buffer;
        DWORD pos = 0, i = 0, len = attr->ObjectName->Length / sizeof(WCHAR);
        UNICODE_STRING str;
        OBJECT_ATTRIBUTES attr2 = *attr;

        while (i < len && buffer[i] != '\\') i++;
        if (i == len) return status;

        attr2.ObjectName = &str;

        while (i < len)
        {
            str.Buffer = buffer + pos;
            str.Length = (i - pos) * sizeof(WCHAR);
            status = NtCreateKey( &subkey, access, &attr2, 0, NULL, 0, NULL );
            if (attr2.RootDirectory != attr->RootDirectory) NtClose( attr2.RootDirectory );
            if (status) return status;
            attr2.RootDirectory = subkey;
            while (i < len && buffer[i] == '\\') i++;
            pos = i;
            while (i < len && buffer[i] != '\\') i++;
        }
        str.Buffer = buffer + pos;
        str.Length = (i - pos) * sizeof(WCHAR);
        status = NtCreateKey( (PHANDLE)retkey, access, &attr2, 0, NULL, 0, NULL );
        if (attr2.RootDirectory != attr->RootDirectory) NtClose( attr2.RootDirectory );
    }
    return status;
}

static HKEY classes_root_hkey;
#ifdef __REACTOS__
static HKEY classes_root_hkey_64;
#endif

#ifndef RTL_CONSTANT_STRING
#define RTL_CONSTANT_STRING(s)  { sizeof(s)-sizeof((s)[0]), sizeof(s), s }
#endif

/* create the special HKEY_CLASSES_ROOT key */
static HKEY create_classes_root_hkey(DWORD access)
{
    HKEY hkey, ret = 0;
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\Software\\Classes");

    attr.Length = sizeof(attr);
    attr.RootDirectory = 0;
    attr.ObjectName = &name;
#ifdef __REACTOS__
    attr.Attributes = OBJ_CASE_INSENSITIVE;
#else
    attr.Attributes = 0;
#endif
    attr.SecurityDescriptor = NULL;
    attr.SecurityQualityOfService = NULL;
#ifdef __REACTOS__
    if ((access & KEY_WOW64_64KEY) && classes_root_hkey_64)
        return classes_root_hkey_64;
#endif
    if (create_key( &hkey, access, &attr )) return 0;
    TRACE( "%s -> %p\n", debugstr_w(attr.ObjectName->Buffer), hkey );

    if (!(access & KEY_WOW64_64KEY))
    {
        if (!(ret = InterlockedCompareExchangePointer( (void **)&classes_root_hkey, hkey, 0 )))
            ret = hkey;
        else
            NtClose( hkey );  /* somebody beat us to it */
    }
#ifdef __REACTOS__
    else
    {
        /* the 64-bit view's root is opened once and kept too */
        if (!(ret = InterlockedCompareExchangePointer((void **)&classes_root_hkey_64, hkey, 0)))
            ret = hkey;
        else
            NtClose(hkey);  /* somebody beat us to it */
    }
#else
    else
        ret = hkey;
#endif
    return ret;
}

/* map the hkey from special root to normal key if necessary */
static inline HKEY get_classes_root_hkey( HKEY hkey, REGSAM access )
{
    HKEY ret = hkey;
    const BOOL is_win64 = sizeof(void*) > sizeof(int);
    const BOOL force_wow32 = is_win64 && (access & KEY_WOW64_32KEY);

    if (hkey == HKEY_CLASSES_ROOT &&
        ((access & KEY_WOW64_64KEY) || !(ret = classes_root_hkey)))
        ret = create_classes_root_hkey(MAXIMUM_ALLOWED | (access & KEY_WOW64_64KEY));
    if (force_wow32 && ret && ret == classes_root_hkey)
    {
#ifdef __REACTOS__
        /* opened once, like the root above it: the caller does not close what it gets from here */
        static HKEY wow6432_hkey;

        if (!(ret = wow6432_hkey))
        {
            if (create_classes_key(classes_root_hkey, L"Wow6432Node", MAXIMUM_ALLOWED, &hkey))
                return 0;
            if (!(ret = InterlockedCompareExchangePointer( (void **)&wow6432_hkey, hkey, 0 )))
                ret = hkey;
            else
                NtClose( hkey );  /* somebody beat us to it */
        }
#else
        access &= ~KEY_WOW64_32KEY;
        if (create_classes_key(classes_root_hkey, L"Wow6432Node", access, &hkey))
            return 0;
        ret = hkey;
#endif
    }

    return ret;
}

LSTATUS create_classes_key( HKEY hkey, const WCHAR *name, REGSAM access, HKEY *retkey )
{
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING nameW;

    if (!(hkey = get_classes_root_hkey( hkey, access ))) return ERROR_INVALID_HANDLE;

    attr.Length = sizeof(attr);
    attr.RootDirectory = hkey;
    attr.ObjectName = &nameW;
#ifdef __REACTOS__
    attr.Attributes = OBJ_CASE_INSENSITIVE;
#else
    attr.Attributes = 0;
#endif
    attr.SecurityDescriptor = NULL;
    attr.SecurityQualityOfService = NULL;
    RtlInitUnicodeString( &nameW, name );

    return RtlNtStatusToDosError( create_key( retkey, access, &attr ) );
}

#ifdef __REACTOS__
/*
 * The user's half of the view is read through advapi32's HKEY_CURRENT_USER, which a process opens once, with whichever
 * token was in effect at its first use: a client's, if a service used it first while impersonating. It is merged only
 * when it is the hive of the process token's own user (.DEFAULT for the system account).
 */
/*
 * \REGISTRY\USER\<the process token's user>, .DEFAULT for the system account. It is kept from the first time the token
 * could be read, when the library is loaded: a thread of another user may be refused the process token.
 */
static BOOL get_process_user_hive(WCHAR *path)
{
    static const WCHAR users[] = L"\\REGISTRY\\USER\\";
    static WCHAR hive[256];
    static LONG known;
    union
    {
        TOKEN_USER user;
        BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } token_user;
    WCHAR *sid;
    HANDLE token;
    DWORD size;
    BOOL ret;

    if (InterlockedCompareExchange(&known, 0, 0))
    {
        lstrcpyW(path, hive);
        return TRUE;
    }

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return FALSE;
    ret = GetTokenInformation(token, TokenUser, &token_user, sizeof(token_user), &size);
    CloseHandle(token);
    if (!ret || !ConvertSidToStringSidW(token_user.user.User.Sid, &sid))
        return FALSE;
    lstrcpyW(path, users);
    lstrcatW(path, IsWellKnownSid(token_user.user.User.Sid, WinLocalSystemSid) ? L".DEFAULT" : sid);
    LocalFree(sid);

    /* Every writer writes the same name */
    lstrcpyW(hive, path);
    InterlockedExchange(&known, 1);
    return TRUE;
}

static BOOL current_user_is_process_user(void)
{
    union
    {
        KEY_NAME_INFORMATION info;
        BYTE buffer[sizeof(KEY_NAME_INFORMATION) + 256 * sizeof(WCHAR)];
    } key_name;
    WCHAR expected[256];
    ULONG length;
    NTSTATUS status;
    HKEY key;

    if (!get_process_user_hive(expected))
        return FALSE;
    lstrcatW(expected, L"\\Software");

    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software", 0, KEY_QUERY_VALUE, &key))
        return FALSE;
    status = NtQueryKey(key, KeyNameInformation, &key_name, sizeof(key_name), &length);
    RegCloseKey(key);
    return !status && key_name.info.NameLength == lstrlenW(expected) * sizeof(WCHAR) &&
           CompareStringOrdinal(key_name.info.Name, key_name.info.NameLength / sizeof(WCHAR), expected, -1,
                                TRUE) == CSTR_EQUAL;
}

/*
 * A class is looked up in the merged per-user and machine view, as HKEY_CLASSES_ROOT shows it (the user's entry wins).
 * The elevated half of a split token (an elevated process under UAC) reads the machine's classes only, as Windows does:
 * what an unelevated program registered must not run elevated. So does a thread that impersonates (also one whose
 * token cannot be opened, as at the anonymous level), whose classes would be those of another user than the process's,
 * and a process whose HKEY_CURRENT_USER is not its own user's. A class asked in the 64-bit view reads the machine's too.
 */
/* Whether the process token is elevated, meaningful once process_elevation_type() has answered */
static LONG process_elevated;

/* The elevation type of the process token, or 0 while it cannot be asked */
static LONG process_elevation_type(void)
{
    static LONG elevation_type;
    TOKEN_ELEVATION_TYPE type;
    TOKEN_ELEVATION elevation;
    HANDLE token;
    DWORD size;

    if (!InterlockedCompareExchange(&elevation_type, 0, 0))
    {
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            return 0;
        if (GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size) &&
            GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size))
        {
            InterlockedExchange(&process_elevated, elevation.TokenIsElevated != 0);
            InterlockedExchange(&elevation_type, type);
        }
        CloseHandle(token);
    }
    return elevation_type;
}

static BOOL is_split_elevated(void)
{
    LONG type = process_elevation_type();

    return !type || type == TokenElevationTypeFull;
}

static BOOL process_classes_are_merged(void)
{
    return !is_split_elevated() && current_user_is_process_user();
}

static BOOL user_classes_are_read(void)
{
    HANDLE token;

    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    {
        CloseHandle(token);
        return FALSE;
    }
    if (GetLastError() != ERROR_NO_TOKEN)
        return FALSE;

    return process_classes_are_merged();
}

/* Whose identity the thread has, as far as a lookup of a type library or of a file extension minds */
enum thread_user
{
    THREAD_PROCESS_USER,    /* no token, or one of the process's user that may be used */
    THREAD_OTHER_USER,
    THREAD_IDENTIFICATION,  /* at the identification level */
    THREAD_ANONYMOUS,       /* anonymous, or a token that cannot be asked */
};

static enum thread_user get_thread_user(void)
{
    union
    {
        TOKEN_USER user;
        BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } thread_user, process_user;
    SECURITY_IMPERSONATION_LEVEL level;
    enum thread_user ret = THREAD_OTHER_USER;
    HANDLE thread, process;
    DWORD size;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &thread))
        return GetLastError() == ERROR_NO_TOKEN ? THREAD_PROCESS_USER : THREAD_ANONYMOUS;

    if (!GetTokenInformation(thread, TokenImpersonationLevel, &level, sizeof(level), &size) ||
        level < SecurityIdentification ||
        !GetTokenInformation(thread, TokenUser, &thread_user, sizeof(thread_user), &size) ||
        IsWellKnownSid(thread_user.user.User.Sid, WinAnonymousSid))
    {
        ret = THREAD_ANONYMOUS;
    }
    else if (level == SecurityIdentification)
    {
        ret = THREAD_IDENTIFICATION;
    }
    else if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &process))
    {
        /* a thread of another user may be refused the process token: it stays THREAD_OTHER_USER */
        if (GetTokenInformation(process, TokenUser, &process_user, sizeof(process_user), &size) &&
            EqualSid(thread_user.user.User.Sid, process_user.user.User.Sid))
            ret = THREAD_PROCESS_USER;
        CloseHandle(process);
    }
    CloseHandle(thread);
    return ret;
}

/*
 * Opens name below the machine's classes merged with the user's: a handle with bit 1 set is one that advapi32 treats
 * as part of HKEY_CLASSES_ROOT. The predefined HKEY_CLASSES_ROOT itself is not used, so that RegOverridePredefKey()
 * of the program does not change what COM finds.
 */
static LSTATUS open_merged_classes_key(HKEY root, const WCHAR *name, REGSAM access, HKEY *retkey)
{
    return RegOpenKeyExW((HKEY)((ULONG_PTR)root | 0x2), name, 0, access & ~KEY_WOW64_32KEY, retkey);
}
#endif

static LSTATUS open_machine_classes_key( HKEY hkey, const WCHAR *name, REGSAM access, HKEY *retkey )
{
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING nameW;

    attr.Length = sizeof(attr);
    attr.RootDirectory = hkey;
    attr.ObjectName = &nameW;
#ifdef __REACTOS__
    attr.Attributes = OBJ_CASE_INSENSITIVE;
#else
    attr.Attributes = 0;
#endif
    attr.SecurityDescriptor = NULL;
    attr.SecurityQualityOfService = NULL;
    RtlInitUnicodeString( &nameW, name );

    return RtlNtStatusToDosError( NtOpenKey( (HANDLE *)retkey, access, &attr ) );
}

LSTATUS open_classes_key( HKEY hkey, const WCHAR *name, REGSAM access, HKEY *retkey )
{
    if (!(hkey = get_classes_root_hkey( hkey, access ))) return ERROR_INVALID_HANDLE;

#ifdef __REACTOS__
    if (!(access & KEY_WOW64_64KEY) && user_classes_are_read())
        return open_merged_classes_key(hkey, name, access, retkey);

#endif
    return open_machine_classes_key( hkey, name, access, retkey );
}

#ifdef __REACTOS__
/*
 * The user's classes, else the machine's, in the 64-bit view, for a 32-bit program. advapi32's merged handle does not
 * do it: it opens the user's half again by name, without the view, which gives the 32-bit one. As there, only a key
 * the user does not have leaves the machine's: one that cannot be opened is reported.
 */
static LSTATUS open_merged_classes_key_64( HKEY root, const WCHAR *name, REGSAM access, HKEY *retkey )
{
    static const WCHAR prefix[] = L"Software\\Classes\\";
    WCHAR path[400];
    LSTATUS res;

    if (ARRAY_SIZE(prefix) + lstrlenW(name) > ARRAY_SIZE(path)) return ERROR_FILENAME_EXCED_RANGE;
    lstrcpyW(path, prefix);
    lstrcatW(path, name);

    res = RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, access, retkey);
    if (res != ERROR_FILE_NOT_FOUND) return res;
    return open_machine_classes_key( root, name, access, retkey );
}

/*
 * What an anonymous or identification-level thread is told, as the callers translate it. For an anonymous thread
 * Windows says E_ACCESSDENIED in an elevated process whose token was not split (ERROR_CANT_OPEN_ANONYMOUS), and E_FAIL
 * in either half of a split one (ERROR_BAD_IMPERSONATION_LEVEL). The other cases are told what a thread is that the
 * key refuses (ERROR_ACCESS_DENIED).
 */
static LSTATUS unusable_identity_error(enum thread_user user)
{
    LONG type;

    if (user == THREAD_IDENTIFICATION)
        return ERROR_ACCESS_DENIED;

    type = process_elevation_type();
    if (type != TokenElevationTypeDefault)
        return ERROR_BAD_IMPERSONATION_LEVEL;
    return process_elevated ? ERROR_CANT_OPEN_ANONYMOUS : ERROR_ACCESS_DENIED;
}

/*
 * For the TypeLib and Interface keys that say which type library to load. As a class, but a thread that impersonates
 * the process's own user reads what the process reads, as Windows does, and one whose identity cannot be used is told
 * so (unusable_identity_error()). A 32-bit program that asks for the 64-bit view is given the user's
 * keys of that view too.
 */
static LSTATUS open_typelib_key_as( enum thread_user user, HKEY hkey, const WCHAR *name, REGSAM access,
                                    HKEY *retkey )
{
    LSTATUS res;
    HKEY root;

    if (user >= THREAD_IDENTIFICATION) return unusable_identity_error( user );
    if (!(root = get_classes_root_hkey( hkey, access ))) return ERROR_INVALID_HANDLE;

    if (user != THREAD_PROCESS_USER || !process_classes_are_merged())
        res = open_machine_classes_key( root, name, access, retkey );
    else if (access & KEY_WOW64_64KEY)
        res = open_merged_classes_key_64( root, name, access, retkey );
    else
        res = open_merged_classes_key(root, name, access, retkey);

    return res;
}

LSTATUS open_typelib_key( HKEY hkey, const WCHAR *name, REGSAM access, HKEY *retkey )
{
    return open_typelib_key_as( get_thread_user(), hkey, name, access, retkey );
}

/*
 * Opens name below the classes of the process token's user, by the hive's own name: neither RegOverridePredefKey()
 * of HKEY_CURRENT_USER nor the thread's user changes which hive that is. The thread must still be let in.
 */
static LSTATUS open_process_user_classes_key( const WCHAR *name, REGSAM access, HKEY *retkey )
{
    static const WCHAR classes[] = L"\\Software\\Classes\\";
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING nameW;
    WCHAR path[600];

    if (!get_process_user_hive(path)) return ERROR_FILE_NOT_FOUND;
    if (lstrlenW(path) + ARRAY_SIZE(classes) + lstrlenW(name) > ARRAY_SIZE(path)) return ERROR_FILENAME_EXCED_RANGE;
    lstrcatW(path, classes);
    lstrcatW(path, name);

    RtlInitUnicodeString( &nameW, path );
    InitializeObjectAttributes( &attr, &nameW, OBJ_CASE_INSENSITIVE, NULL, NULL );
    return RtlNtStatusToDosError( NtOpenKey( (HANDLE *)retkey, access, &attr ) );
}

/*
 * For Interface\{iid}\TypeLib, which names the library of an interface. Read as the other type library keys, with
 * these exceptions, as Windows does:
 *  - the elevated half of a split token and a thread of another user take what the process user's key says, when
 *    the machine has the interface too. A thread that may not open that key is told so, and is not given the
 *    machine's in its place: the thread keeps its identity;
 *  - otherwise a process whose HKEY_CURRENT_USER is not its own user's still reads its own user's key first.
 * The library that is named is looked up with open_typelib_key().
 */
LSTATUS open_interface_typelib_key( const WCHAR *name, REGSAM access, HKEY *retkey )
{
    enum thread_user user = get_thread_user();
    HKEY hkey = NULL, user_key;
    LSTATUS res;

    if (user >= THREAD_IDENTIFICATION)
        return unusable_identity_error( user );

    /* One answer about the thread's identity for both keys */
    res = open_typelib_key_as( user, HKEY_CLASSES_ROOT, name, access, &hkey );

    if (user == THREAD_OTHER_USER || is_split_elevated())
    {
        if (res == ERROR_SUCCESS && !(access & KEY_WOW64_64KEY))
        {
            LSTATUS user_res = open_process_user_classes_key( name, access, &user_key );

            if (user_res == ERROR_SUCCESS)
            {
                RegCloseKey( hkey );
                hkey = user_key;
            }
            else if (user == THREAD_OTHER_USER && user_res == ERROR_ACCESS_DENIED)
            {
                RegCloseKey( hkey );
                res = user_res;
            }
        }
    }
    else if (!current_user_is_process_user() && !open_process_user_classes_key( name, access, &user_key ))
    {
        if (res == ERROR_SUCCESS) RegCloseKey( hkey );
        hkey = user_key;
        res = ERROR_SUCCESS;
    }

    if (res == ERROR_SUCCESS) *retkey = hkey;
    return res;
}

/*
 * For the key of a file extension. It is data, not code to load: Windows shows it through HKEY_CLASSES_ROOT in an
 * elevated process too, and only another user's thread gets the machine's.
 */
LSTATUS open_file_extension_key( const WCHAR *name, HKEY *retkey )
{
    if (get_thread_user() == THREAD_PROCESS_USER)
        return RegOpenKeyExW( HKEY_CLASSES_ROOT, name, 0, KEY_QUERY_VALUE, retkey );

    return open_classes_key( HKEY_CLASSES_ROOT, name, KEY_QUERY_VALUE, retkey );
}
#endif

/******************************************************************************
 * Implementation of the manual reset event object. (CLSID_ManualResetEvent)
 */

typedef struct ManualResetEvent {
    ISynchronize        ISynchronize_iface;
    ISynchronizeHandle  ISynchronizeHandle_iface;
    LONG ref;
    HANDLE event;
} MREImpl;

static inline MREImpl *impl_from_ISynchronize(ISynchronize *iface)
{
    return CONTAINING_RECORD(iface, MREImpl, ISynchronize_iface);
}

static HRESULT WINAPI ISynchronize_fnQueryInterface(ISynchronize *iface, REFIID riid, void **ppv)
{
    MREImpl *This = impl_from_ISynchronize(iface);

    TRACE("%p (%s, %p)\n", This, debugstr_guid(riid), ppv);

    if(IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_ISynchronize)) {
        *ppv = &This->ISynchronize_iface;
    }else if(IsEqualGUID(riid, &IID_ISynchronizeHandle)) {
        *ppv = &This->ISynchronizeHandle_iface;
    }else {
        ERR("Unknown interface %s requested.\n", debugstr_guid(riid));
        *ppv = NULL;
        return E_NOINTERFACE;
    }

    IUnknown_AddRef((IUnknown*)*ppv);
    return S_OK;
}

static ULONG WINAPI ISynchronize_fnAddRef(ISynchronize *iface)
{
    MREImpl *This = impl_from_ISynchronize(iface);
    LONG ref = InterlockedIncrement(&This->ref);
    TRACE("%p, refcount %ld.\n", iface, ref);

    return ref;
}

static ULONG WINAPI ISynchronize_fnRelease(ISynchronize *iface)
{
    MREImpl *This = impl_from_ISynchronize(iface);
    LONG ref = InterlockedDecrement(&This->ref);
    TRACE("%p, refcount %ld.\n", iface, ref);

    if(!ref)
    {
        CloseHandle(This->event);
        HeapFree(GetProcessHeap(), 0, This);
    }

    return ref;
}

static HRESULT WINAPI ISynchronize_fnWait(ISynchronize *iface, DWORD dwFlags, DWORD dwMilliseconds)
{
    MREImpl *This = impl_from_ISynchronize(iface);
    DWORD index;
    TRACE("%p, %#lx, %#lx.\n", iface, dwFlags, dwMilliseconds);
    return CoWaitForMultipleHandles(dwFlags, dwMilliseconds, 1, &This->event, &index);
}

static HRESULT WINAPI ISynchronize_fnSignal(ISynchronize *iface)
{
    MREImpl *This = impl_from_ISynchronize(iface);
    TRACE("%p\n", This);
    SetEvent(This->event);
    return S_OK;
}

static HRESULT WINAPI ISynchronize_fnReset(ISynchronize *iface)
{
    MREImpl *This = impl_from_ISynchronize(iface);
    TRACE("%p\n", This);
    ResetEvent(This->event);
    return S_OK;
}

static ISynchronizeVtbl vt_ISynchronize = {
    ISynchronize_fnQueryInterface,
    ISynchronize_fnAddRef,
    ISynchronize_fnRelease,
    ISynchronize_fnWait,
    ISynchronize_fnSignal,
    ISynchronize_fnReset
};

static inline MREImpl *impl_from_ISynchronizeHandle(ISynchronizeHandle *iface)
{
    return CONTAINING_RECORD(iface, MREImpl, ISynchronizeHandle_iface);
}

static HRESULT WINAPI SynchronizeHandle_QueryInterface(ISynchronizeHandle *iface, REFIID riid, void **ppv)
{
    MREImpl *This = impl_from_ISynchronizeHandle(iface);
    return ISynchronize_QueryInterface(&This->ISynchronize_iface, riid, ppv);
}

static ULONG WINAPI SynchronizeHandle_AddRef(ISynchronizeHandle *iface)
{
    MREImpl *This = impl_from_ISynchronizeHandle(iface);
    return ISynchronize_AddRef(&This->ISynchronize_iface);
}

static ULONG WINAPI SynchronizeHandle_Release(ISynchronizeHandle *iface)
{
    MREImpl *This = impl_from_ISynchronizeHandle(iface);
    return ISynchronize_Release(&This->ISynchronize_iface);
}

static HRESULT WINAPI SynchronizeHandle_GetHandle(ISynchronizeHandle *iface, HANDLE *ph)
{
    MREImpl *This = impl_from_ISynchronizeHandle(iface);

    *ph = This->event;
    return S_OK;
}

static const ISynchronizeHandleVtbl SynchronizeHandleVtbl = {
    SynchronizeHandle_QueryInterface,
    SynchronizeHandle_AddRef,
    SynchronizeHandle_Release,
    SynchronizeHandle_GetHandle
};

HRESULT WINAPI ManualResetEvent_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID iid, void **ppv)
{
    MREImpl *This = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(MREImpl));
    HRESULT hr;

    if (outer)
        FIXME("Aggregation not implemented.\n");

    This->ref = 1;
    This->ISynchronize_iface.lpVtbl = &vt_ISynchronize;
    This->ISynchronizeHandle_iface.lpVtbl = &SynchronizeHandleVtbl;
    This->event = CreateEventW(NULL, TRUE, FALSE, NULL);

    hr = ISynchronize_QueryInterface(&This->ISynchronize_iface, iid, ppv);
    ISynchronize_Release(&This->ISynchronize_iface);
    return hr;
}

/******************************************************************************
 *           CoBuildVersion [OLE32.@]
 *
 * Gets the build version of the DLL.
 *
 * PARAMS
 *
 * RETURNS
 *	Current build version, hiword is majornumber, loword is minornumber
 */
DWORD WINAPI CoBuildVersion(void)
{
    TRACE("Returning version %d, build %d.\n", rmm, rup);
    return (rmm<<16)+rup;
}

/******************************************************************************
 *		CoInitialize	[OLE32.@]
 *
 * Initializes the COM libraries by calling CoInitializeEx with
 * COINIT_APARTMENTTHREADED, ie it enters a STA thread.
 *
 * PARAMS
 *  lpReserved [I] Pointer to IMalloc interface (obsolete, should be NULL).
 *
 * RETURNS
 *  Success: S_OK if not already initialized, S_FALSE otherwise.
 *  Failure: HRESULT code.
 *
 * SEE ALSO
 *   CoInitializeEx
 */
HRESULT WINAPI CoInitialize(LPVOID lpReserved)
{
  /*
   * Just delegate to the newer method.
   */
  return CoInitializeEx(lpReserved, COINIT_APARTMENTTHREADED);
}

/* open HKCR\\CLSID\\{string form of clsid}\\{keyname} key */
HRESULT COM_OpenKeyForCLSID(REFCLSID clsid, LPCWSTR keyname, REGSAM access, HKEY *subkey)
{
    WCHAR path[CHARS_IN_GUID + ARRAY_SIZE(L"CLSID\\") - 1];
    LONG res;
    HKEY key;

    lstrcpyW(path, L"CLSID\\");
    StringFromGUID2(clsid, path + lstrlenW(L"CLSID\\"), CHARS_IN_GUID);
    res = open_classes_key(HKEY_CLASSES_ROOT, path, keyname ? KEY_READ : access, &key);
    if (res == ERROR_FILE_NOT_FOUND)
        return REGDB_E_CLASSNOTREG;
    else if (res != ERROR_SUCCESS)
        return REGDB_E_READREGDB;

    if (!keyname)
    {
        *subkey = key;
        return S_OK;
    }

    res = open_classes_key(key, keyname, access, subkey);
    RegCloseKey(key);
    if (res == ERROR_FILE_NOT_FOUND)
        return REGDB_E_KEYMISSING;
    else if (res != ERROR_SUCCESS)
        return REGDB_E_READREGDB;

    return S_OK;
}

/***********************************************************************
 *           CoLoadLibrary (OLE32.@)
 *
 * Loads a library.
 *
 * PARAMS
 *  lpszLibName [I] Path to library.
 *  bAutoFree   [I] Whether the library should automatically be freed.
 *
 * RETURNS
 *  Success: Handle to loaded library.
 *  Failure: NULL.
 *
 * SEE ALSO
 *  CoFreeLibrary, CoFreeAllLibraries, CoFreeUnusedLibraries
 */
HINSTANCE WINAPI CoLoadLibrary(LPOLESTR lpszLibName, BOOL bAutoFree)
{
    TRACE("(%s, %d)\n", debugstr_w(lpszLibName), bAutoFree);

    return LoadLibraryExW(lpszLibName, 0, LOAD_WITH_ALTERED_SEARCH_PATH);
}

/***********************************************************************
 *           CoFreeLibrary [OLE32.@]
 *
 * Unloads a library from memory.
 *
 * PARAMS
 *  hLibrary [I] Handle to library to unload.
 *
 * RETURNS
 *  Nothing
 *
 * SEE ALSO
 *  CoLoadLibrary, CoFreeAllLibraries, CoFreeUnusedLibraries
 */
void WINAPI CoFreeLibrary(HINSTANCE hLibrary)
{
    FreeLibrary(hLibrary);
}


/***********************************************************************
 *           CoFreeAllLibraries [OLE32.@]
 *
 * Function for backwards compatibility only. Does nothing.
 *
 * RETURNS
 *  Nothing.
 *
 * SEE ALSO
 *  CoLoadLibrary, CoFreeLibrary, CoFreeUnusedLibraries
 */
void WINAPI CoFreeAllLibraries(void)
{
    /* NOP */
}

/***********************************************************************
 *           CoGetState [OLE32.@]
 *
 * Retrieves the thread state object previously stored by CoSetState().
 *
 * PARAMS
 *  ppv [I] Address where pointer to object will be stored.
 *
 * RETURNS
 *  Success: S_OK.
 *  Failure: E_OUTOFMEMORY.
 *
 * NOTES
 *  Crashes on all invalid ppv addresses, including NULL.
 *  If the function returns a non-NULL object then the caller must release its
 *  reference on the object when the object is no longer required.
 *
 * SEE ALSO
 *  CoSetState().
 */
HRESULT WINAPI CoGetState(IUnknown ** ppv)
{
    struct oletls *info = COM_CurrentInfo();
    if (!info) return E_OUTOFMEMORY;

    *ppv = NULL;

    if (info->state)
    {
        IUnknown_AddRef(info->state);
        *ppv = info->state;
        TRACE("apt->state=%p\n", info->state);
    }

    return S_OK;
}

/***********************************************************************
 *           CoSetState [OLE32.@]
 *
 * Sets the thread state object.
 *
 * PARAMS
 *  pv [I] Pointer to state object to be stored.
 *
 * NOTES
 *  The system keeps a reference on the object while the object stored.
 *
 * RETURNS
 *  Success: S_OK.
 *  Failure: E_OUTOFMEMORY.
 */
HRESULT WINAPI CoSetState(IUnknown * pv)
{
    struct oletls *info = COM_CurrentInfo();
    if (!info) return E_OUTOFMEMORY;

    if (pv) IUnknown_AddRef(pv);

    if (info->state)
    {
        TRACE("-- release %p now\n", info->state);
        IUnknown_Release(info->state);
    }

    info->state = pv;

    return S_OK;
}


/******************************************************************************
 *              CoTreatAsClass        [OLE32.@]
 *
 * Sets the TreatAs value of a class.
 *
 * PARAMS
 *  clsidOld [I] Class to set TreatAs value on.
 *  clsidNew [I] The class the clsidOld should be treated as.
 *
 * RETURNS
 *  Success: S_OK.
 *  Failure: HRESULT code.
 *
 * SEE ALSO
 *  CoGetTreatAsClass
 */
HRESULT WINAPI CoTreatAsClass(REFCLSID clsidOld, REFCLSID clsidNew)
{
    HKEY hkey = NULL;
    WCHAR szClsidNew[CHARS_IN_GUID];
    HRESULT res = S_OK;
    WCHAR auto_treat_as[CHARS_IN_GUID];
    LONG auto_treat_as_size = sizeof(auto_treat_as);
    CLSID id;

    res = COM_OpenKeyForCLSID(clsidOld, NULL, KEY_READ | KEY_WRITE, &hkey);
    if (FAILED(res))
        goto done;

    if (IsEqualGUID( clsidOld, clsidNew ))
    {
       if (!RegQueryValueW(hkey, L"AutoTreatAs", auto_treat_as, &auto_treat_as_size) &&
           CLSIDFromString(auto_treat_as, &id) == S_OK)
       {
           if (RegSetValueW(hkey, L"TreatAs", REG_SZ, auto_treat_as, sizeof(auto_treat_as)))
           {
               res = REGDB_E_WRITEREGDB;
               goto done;
           }
       }
       else
       {
           if (RegDeleteKeyW(hkey, L"TreatAs"))
               res = REGDB_E_WRITEREGDB;
           goto done;
       }
    }
    else
    {
        if(IsEqualGUID(clsidNew, &CLSID_NULL)){
           RegDeleteKeyW(hkey, L"TreatAs");
        }else{
            if(!StringFromGUID2(clsidNew, szClsidNew, ARRAY_SIZE(szClsidNew))){
                WARN("StringFromGUID2 failed\n");
                res = E_FAIL;
                goto done;
            }

            if (RegSetValueW(hkey, L"TreatAs", REG_SZ, szClsidNew, sizeof(szClsidNew)) != ERROR_SUCCESS){
                WARN("RegSetValue failed\n");
                res = REGDB_E_WRITEREGDB;
                goto done;
            }
        }
    }

done:
    if (hkey) RegCloseKey(hkey);
    return res;
}

/***********************************************************************
 *           CoIsOle1Class [OLE32.@]
 *
 * Determines whether the specified class an OLE v1 class.
 *
 * PARAMS
 *  clsid [I] Class to test.
 *
 * RETURNS
 *  TRUE if the class is an OLE v1 class, or FALSE otherwise.
 */
BOOL WINAPI CoIsOle1Class(REFCLSID clsid)
{
  FIXME("%s\n", debugstr_guid(clsid));
  return FALSE;
}

/***********************************************************************
 *           IsEqualGUID [OLE32.@]
 *
 * Compares two Unique Identifiers.
 *
 * PARAMS
 *  rguid1 [I] The first GUID to compare.
 *  rguid2 [I] The other GUID to compare.
 *
 * RETURNS
 *	TRUE if equal
 */
#undef IsEqualGUID
BOOL WINAPI IsEqualGUID(
     REFGUID rguid1,
     REFGUID rguid2)
{
    return !memcmp(rguid1,rguid2,sizeof(GUID));
}

/***********************************************************************
 *           CoAllowSetForegroundWindow [OLE32.@]
 *
 */
HRESULT WINAPI CoAllowSetForegroundWindow(IUnknown *pUnk, void *pvReserved)
{
    FIXME("(%p, %p): stub\n", pUnk, pvReserved);
    return S_OK;
}

/***********************************************************************
 *           CoGetObject [OLE32.@]
 *
 * Gets the object named by converting the name to a moniker and binding to it.
 *
 * PARAMS
 *  pszName      [I] String representing the object.
 *  pBindOptions [I] Parameters affecting the binding to the named object.
 *  riid         [I] Interface to bind to on the object.
 *  ppv          [O] On output, the interface riid of the object represented
 *                   by pszName.
 *
 * RETURNS
 *  Success: S_OK.
 *  Failure: HRESULT code.
 *
 * SEE ALSO
 *  MkParseDisplayName.
 */
HRESULT WINAPI CoGetObject(LPCWSTR pszName, BIND_OPTS *pBindOptions,
    REFIID riid, void **ppv)
{
    IBindCtx *pbc;
    HRESULT hr;

    *ppv = NULL;

    hr = CreateBindCtx(0, &pbc);
    if (SUCCEEDED(hr))
    {
        if (pBindOptions)
            hr = IBindCtx_SetBindOptions(pbc, pBindOptions);

        if (SUCCEEDED(hr))
        {
            ULONG chEaten;
            IMoniker *pmk;

            hr = MkParseDisplayName(pbc, pszName, &chEaten, &pmk);
            if (SUCCEEDED(hr))
            {
                hr = IMoniker_BindToObject(pmk, pbc, NULL, riid, ppv);
                IMoniker_Release(pmk);
            }
        }

        IBindCtx_Release(pbc);
    }
    return hr;
}

/* Returns expanded dll path from the registry or activation context. */
static BOOL get_object_dll_path(const struct class_reg_data *regdata, WCHAR *dst, DWORD dstlen)
{
    DWORD ret;

    if (regdata->origin == CLASS_REG_REGISTRY)
    {
	DWORD keytype;
	WCHAR src[MAX_PATH];
	DWORD dwLength = dstlen * sizeof(WCHAR);

        if( (ret = RegQueryValueExW(regdata->u.hkey, NULL, NULL, &keytype, (BYTE*)src, &dwLength)) == ERROR_SUCCESS ) {
            if (keytype == REG_EXPAND_SZ) {
              if (dstlen <= ExpandEnvironmentStringsW(src, dst, dstlen)) ret = ERROR_MORE_DATA;
            } else {
              const WCHAR *quote_start;
              quote_start = wcschr(src, '\"');
              if (quote_start) {
                const WCHAR *quote_end = wcschr(quote_start + 1, '\"');
                if (quote_end) {
                  memmove(src, quote_start + 1,
                          (quote_end - quote_start - 1) * sizeof(WCHAR));
                  src[quote_end - quote_start - 1] = '\0';
                }
              }
              lstrcpynW(dst, src, dstlen);
            }
        }
        return !ret;
    }
    else
    {
        ULONG_PTR cookie;

        *dst = 0;
        ActivateActCtx(regdata->u.actctx.hactctx, &cookie);
        ret = SearchPathW(NULL, regdata->u.actctx.module_name, L".dll", dstlen, dst, NULL);
        DeactivateActCtx(0, cookie);
        return *dst != 0;
    }
}

HRESULT Handler_DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv)
{
    HKEY hkey;
    HRESULT hres;

    hres = COM_OpenKeyForCLSID(rclsid, L"InprocHandler32", KEY_READ, &hkey);
    if (SUCCEEDED(hres))
    {
        struct class_reg_data regdata;
        WCHAR dllpath[MAX_PATH+1];

        regdata.u.hkey = hkey;
        regdata.origin = CLASS_REG_REGISTRY;

        if (get_object_dll_path(&regdata, dllpath, ARRAY_SIZE(dllpath)))
        {
            if (!wcsicmp(dllpath, L"ole32.dll"))
            {
                RegCloseKey(hkey);
                return HandlerCF_Create(rclsid, riid, ppv);
            }
        }
        else
            WARN("not creating object for inproc handler path %s\n", debugstr_w(dllpath));
        RegCloseKey(hkey);
    }

    return CLASS_E_CLASSNOTAVAILABLE;
}

/***********************************************************************
 *		DllMain (OLE32.@)
 */
BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID reserved)
{
    TRACE("%p, %#lx, %p.\n", hinstDLL, fdwReason, reserved);

    switch(fdwReason) {
    case DLL_PROCESS_ATTACH:
        hProxyDll = hinstDLL;
#ifdef __REACTOS__
        {
            WCHAR path[256];

            get_process_user_hive(path);
            process_elevation_type();
        }
#endif
	break;

    case DLL_PROCESS_DETACH:
        clipbrd_destroy();
        if (reserved) break;
        release_std_git();
        break;
    }
    return TRUE;
}

/***********************************************************************
 *		DllRegisterServer (OLE32.@)
 */
HRESULT WINAPI DllRegisterServer(void)
{
    return OLE32_DllRegisterServer();
}

/***********************************************************************
 *		DllUnregisterServer (OLE32.@)
 */
HRESULT WINAPI DllUnregisterServer(void)
{
    return OLE32_DllUnregisterServer();
}

/***********************************************************************
 *		CoGetSystemWow64DirectoryW (OLE32.@)
 *
 * Undocumented. Measured on Windows 10 22H2 (x64 and x86 callers): it takes a buffer and its size in
 * characters and returns what GetSystemWow64DirectoryW returns (19 for "C:\Windows\SysWOW64").
 */
UINT WINAPI CoGetSystemWow64DirectoryW(LPWSTR buffer, UINT size)
{
    TRACE("%p, %u\n", buffer, size);
    return GetSystemWow64DirectoryW(buffer, size);
}
