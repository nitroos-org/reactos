/*
 * Implementation of the Microsoft Installer (msi.dll)
 *
 * Copyright 2004,2005 Aric Stewart for CodeWeavers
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
#include "winerror.h"
#include "winuser.h"
#include "winreg.h"
#include "wine/debug.h"
#include "msipriv.h"

WINE_DEFAULT_DEBUG_CHANNEL(msi);

#define NAME_ID_FULL_FONT_NAME  4
#define NAME_ID_VERSION         5

#define FONT_TAG(a,b,c,d) (((DWORD)(a) << 24) | ((DWORD)(b) << 16) | ((DWORD)(c) << 8) | (DWORD)(d))

#define FONT_HEADER_SIZE        12  /* offset table of a font and fixed part of a collection header */
#define TABLE_RECORD_SIZE       16
#define NAME_HEADER_SIZE        6
#define NAME_RECORD_SIZE        12

/* 65535 records and strings that end at most 3 * 65535 bytes into the table: nothing after this can be a name */
#define MAX_NAME_TABLE_SIZE     (NAME_HEADER_SIZE + 65535 * NAME_RECORD_SIZE)
#define MAX_COLLECTION_FONTS    256
/* The fonts are loaded at the next start by the value's data: a title that names only the first of very many fonts is enough,
   while one of thousands of characters does not fit the loader's buffer */
#define MAX_FONT_TITLE          512

struct font_file
{
    HANDLE    handle;
    ULONGLONG size;
};

/* Font files are big endian */
static WORD get_be16( const BYTE *p )
{
    return (p[0] << 8) | p[1];
}

static DWORD get_be32( const BYTE *p )
{
    return ((DWORD)get_be16( p ) << 16) | get_be16( p + 2 );
}

static BOOL open_font_file( MSIPACKAGE *package, const WCHAR *filename, struct font_file *font )
{
    LARGE_INTEGER size;

    /* a loaded font is held open for reading */
    if (package)
        font->handle = msi_create_file( package, filename, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL );
    else
        font->handle = CreateFileW( filename, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0 );
    if (font->handle == INVALID_HANDLE_VALUE)
    {
        ERR("Unable to open font file %s\n", debugstr_w(filename));
        return FALSE;
    }
    if (!GetFileSizeEx( font->handle, &size ))
    {
        CloseHandle( font->handle );
        return FALSE;
    }
    font->size = size.QuadPart;
    return TRUE;
}

/* Every read of a font file goes through here: a range that is not inside the file is refused */
static BOOL read_font_data( const struct font_file *font, ULONGLONG offset, void *buffer, DWORD len )
{
    LARGE_INTEGER pos;
    DWORD read;

    if (offset > font->size || len > font->size - offset) return FALSE;
    pos.QuadPart = offset;
    if (!SetFilePointerEx( font->handle, pos, NULL, FILE_BEGIN )) return FALSE;
    return ReadFile( font->handle, buffer, len, &read, NULL ) && read == len;
}

/* US English first, then any other English, then the first record of another language */
static int get_language_rank( WORD language )
{
    if (language == MAKELANGID( LANG_ENGLISH, SUBLANG_ENGLISH_US )) return 1;
    if (language < 0x8000 && PRIMARYLANGID( language ) == LANG_ENGLISH) return 2;
    return 3;
}

/* Find a name in a complete name table. Only records of the Windows platform with Unicode strings are used. */
static WCHAR *find_font_name( const BYTE *table, DWORD size, WORD id )
{
    DWORD i, j, count, storage, offset, len, best_offset = 0, best_len = 0;
    int rank, best_rank = 0;
    WCHAR *ret;

    if (size < NAME_HEADER_SIZE) return NULL;
    count = get_be16( table + 2 );
    storage = get_be16( table + 4 );
    if (count > (size - NAME_HEADER_SIZE) / NAME_RECORD_SIZE) return NULL;

    for (i = 0; i < count; i++)
    {
        const BYTE *record = table + NAME_HEADER_SIZE + i * NAME_RECORD_SIZE;
        WORD encoding = get_be16( record + 2 );

        if (get_be16( record ) != 3 || get_be16( record + 6 ) != id) continue;
        if (encoding != 0 && encoding != 1 && encoding != 10) continue;

        len = get_be16( record + 8 );
        offset = storage + get_be16( record + 10 );
        if (!len || len % sizeof(WCHAR) || offset > size || len > size - offset) continue;
        if (!get_be16( table + offset )) continue;

        rank = get_language_rank( get_be16( record + 4 ) );
        if (best_rank && rank >= best_rank) continue;
        best_rank = rank;
        best_offset = offset;
        best_len = len / sizeof(WCHAR);
    }
    if (!best_rank) return NULL;

    if (!(ret = malloc( (best_len + 1) * sizeof(WCHAR) ))) return NULL;
    for (j = 0; j < best_len; j++) ret[j] = get_be16( table + best_offset + j * sizeof(WCHAR) );
    ret[best_len] = 0;
    return ret;
}

/* Read a name of the font whose offset table is at the given place of the file */
static WCHAR *load_font_name( const struct font_file *font, DWORD font_offset, WORD id )
{
    BYTE header[FONT_HEADER_SIZE], *tables, *name_table;
    DWORD i, count, version, offset = 0, size = 0;
    WCHAR *ret = NULL;

    if (!read_font_data( font, font_offset, header, sizeof(header) )) return NULL;
    version = get_be32( header );
    if (version != 0x00010000 && version != FONT_TAG('O','T','T','O')) return NULL;

    if (!(count = get_be16( header + 4 ))) return NULL;
    if (!(tables = malloc( count * TABLE_RECORD_SIZE ))) return NULL;
    if (read_font_data( font, (ULONGLONG)font_offset + sizeof(header), tables, count * TABLE_RECORD_SIZE ))
    {
        for (i = 0; i < count; i++)
        {
            const BYTE *record = tables + i * TABLE_RECORD_SIZE;
            if (get_be32( record ) != FONT_TAG('n','a','m','e')) continue;
            /* from the start of the file, in a collection too */
            offset = get_be32( record + 8 );
            size = get_be32( record + 12 );
            break;
        }
    }
    free( tables );
    if (!size || offset > font->size || size > font->size - offset) return NULL;

    size = min( size, MAX_NAME_TABLE_SIZE );
    if (!(name_table = malloc( size ))) return NULL;
    if (read_font_data( font, offset, name_table, size )) ret = find_font_name( name_table, size, id );
    free( name_table );
    return ret;
}

/* The title of a collection holds the names of all its fonts: "Name 1 & Name 2 (TrueType)" */
static WCHAR *font_name_from_file( MSIPACKAGE *package, const WCHAR *filename )
{
    static const WCHAR separator[] = L" & ", suffix[] = L" (TrueType)";
    struct font_file font;
    BYTE header[FONT_HEADER_SIZE], entry[4];
    BOOL collection;
    DWORD i, count = 1, offset = 0, len = 0, name_len;
    WCHAR *name, *tmp, *ret = NULL;

    if (!open_font_file( package, filename, &font )) return NULL;
    if (!read_font_data( &font, 0, header, sizeof(header) )) goto done;

    if ((collection = get_be32( header ) == FONT_TAG('t','t','c','f')))
    {
        count = get_be32( header + 8 );
        if (count > (font.size - sizeof(header)) / sizeof(entry))
        {
            WARN("%s has no room for %lu fonts\n", debugstr_w(filename), count);
            goto done;
        }
        if (count > MAX_COLLECTION_FONTS)
        {
            WARN("using %u of %lu fonts of %s\n", MAX_COLLECTION_FONTS, count, debugstr_w(filename));
            count = MAX_COLLECTION_FONTS;
        }
    }

    for (i = 0; i < count; i++)
    {
        if (collection)
        {
            if (!read_font_data( &font, sizeof(header) + i * sizeof(entry), entry, sizeof(entry) )) break;
            offset = get_be32( entry );
        }
        if (!(name = load_font_name( &font, offset, NAME_ID_FULL_FONT_NAME ))) continue;

        name_len = wcslen( name );
        if (len + ARRAY_SIZE(separator) - 1 + name_len + ARRAY_SIZE(suffix) - 1 > MAX_FONT_TITLE)
        {
            WARN("not all names of %s fit into the title\n", debugstr_w(filename));
            free( name );
            continue;
        }
        if (!(tmp = realloc( ret, (len + ARRAY_SIZE(separator) - 1 + name_len + ARRAY_SIZE(suffix)) * sizeof(WCHAR) )))
        {
            free( name );
            free( ret );
            ret = NULL;
            break;
        }
        ret = tmp;
        if (len)
        {
            lstrcpyW( ret + len, separator );
            len += ARRAY_SIZE(separator) - 1;
        }
        lstrcpyW( ret + len, name );
        len += name_len;
        free( name );
    }
    if (ret) lstrcpyW( ret + len, suffix );
    else WARN("no font name in %s\n", debugstr_w(filename));

done:
    CloseHandle( font.handle );
    return ret;
}

WCHAR *msi_get_font_file_version( MSIPACKAGE *package, const WCHAR *filename )
{
    struct font_file font;
    WCHAR *version, *p, *q, *ret = NULL;

    if (!open_font_file( package, filename, &font )) return NULL;
    version = load_font_name( &font, 0, NAME_ID_VERSION );
    CloseHandle( font.handle );

    if (version)
    {
        int len, major = 0, minor = 0;
        if ((p = wcschr( version, ';' ))) *p = 0;
        p = version;
        while (*p && !iswdigit( *p )) p++;
        if ((q = wcschr( p, '.' )))
        {
            major = wcstol( p, NULL, 10 );
            p = ++q;
            while (*q && iswdigit( *q )) q++;
            if (!*q || *q == ' ') minor = wcstol( p, NULL, 10 );
            else major = 0;
        }
        len = lstrlenW( L"%u.%u.0.0" ) + 20;
        ret = malloc( len * sizeof(WCHAR) );
        swprintf( ret, len, L"%u.%u.0.0", major, minor );
        free( version );
    }
    return ret;
}

static UINT ITERATE_RegisterFonts(MSIRECORD *row, LPVOID param)
{
    MSIPACKAGE *package = param;
    LPWSTR name;
    LPCWSTR filename;
    MSIFILE *file;
    MSICOMPONENT *comp;
    HKEY hkey1, hkey2;
    MSIRECORD *uirow;
    LPWSTR uipath, p;

    filename = MSI_RecordGetString( row, 1 );
    file = msi_get_loaded_file( package, filename );
    if (!file)
    {
        WARN("unable to find file %s\n", debugstr_w(filename));
        return ERROR_SUCCESS;
    }
    comp = msi_get_loaded_component( package, file->Component->Component );
    if (!comp)
    {
        WARN("unable to find component %s\n", debugstr_w(file->Component->Component));
        return ERROR_SUCCESS;
    }
    comp->Action = msi_get_component_action( package, comp );
    if (comp->Action != INSTALLSTATE_LOCAL)
    {
        TRACE("component not scheduled for installation %s\n", debugstr_w(comp->Component));
        return ERROR_SUCCESS;
    }

    RegCreateKeyW( HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts" ,&hkey1 );
    RegCreateKeyW( HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Fonts", &hkey2 );

    if (MSI_RecordIsNull(row,2))
        name = font_name_from_file( package, file->TargetPath );
    else
        name = msi_dup_record_field(row,2);

    if (name)
    {
        msi_reg_set_val_str( hkey1, name, file->TargetPath);
        msi_reg_set_val_str( hkey2, name, file->TargetPath);
    }

    free(name);
    RegCloseKey(hkey1);
    RegCloseKey(hkey2);

    /* As on Windows, make the font usable now: the registry alone is read at the next boot. */
    if (AddFontResourceW( file->TargetPath ))
        package->fonts_changed = TRUE;

    /* the UI chunk */
    uirow = MSI_CreateRecord( 1 );
    uipath = wcsdup( file->TargetPath );
    p = wcsrchr(uipath,'\\');
    if (p) p++;
    else p = uipath;
    MSI_RecordSetStringW( uirow, 1, p );
    MSI_ProcessMessage(package, INSTALLMESSAGE_ACTIONDATA, uirow);
    msiobj_release( &uirow->hdr );
    free( uipath );
    /* FIXME: call msi_ui_progress? */

    return ERROR_SUCCESS;
}

static void broadcast_font_change( MSIPACKAGE *package )
{
    DWORD_PTR result;

    if (!package->fonts_changed) return;
    package->fonts_changed = FALSE;
    SendMessageTimeoutW( HWND_BROADCAST, WM_FONTCHANGE, 0, 0, SMTO_ABORTIFHUNG, 1000, &result );
}

UINT ACTION_RegisterFonts(MSIPACKAGE *package)
{
    MSIQUERY *view;
    UINT rc;

    if (package->script == SCRIPT_NONE)
        return msi_schedule_action(package, SCRIPT_INSTALL, L"RegisterFonts");

    rc = MSI_DatabaseOpenViewW(package->db, L"SELECT * FROM `Font`", &view);
    if (rc != ERROR_SUCCESS)
        return ERROR_SUCCESS;

    rc = MSI_IterateRecords(view, NULL, ITERATE_RegisterFonts, package);
    msiobj_release(&view->hdr);
    broadcast_font_change( package );
    return rc;
}

static UINT ITERATE_UnregisterFonts( MSIRECORD *row, LPVOID param )
{
    MSIPACKAGE *package = param;
    LPWSTR name;
    LPCWSTR filename;
    MSIFILE *file;
    MSICOMPONENT *comp;
    HKEY hkey1, hkey2;
    MSIRECORD *uirow;
    LPWSTR uipath, p;

    filename = MSI_RecordGetString( row, 1 );
    file = msi_get_loaded_file( package, filename );
    if (!file)
    {
        WARN("unable to find file %s\n", debugstr_w(filename));
        return ERROR_SUCCESS;
    }
    comp = msi_get_loaded_component( package, file->Component->Component );
    if (!comp)
    {
        WARN("unable to find component %s\n", debugstr_w(file->Component->Component));
        return ERROR_SUCCESS;
    }
    comp->Action = msi_get_component_action( package, comp );
    if (comp->Action != INSTALLSTATE_ABSENT)
    {
        TRACE("component not scheduled for removal %s\n", debugstr_w(comp->Component));
        return ERROR_SUCCESS;
    }

    RegCreateKeyW( HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts", &hkey1 );
    RegCreateKeyW( HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Fonts", &hkey2 );

    if (MSI_RecordIsNull( row, 2 ))
        name = font_name_from_file( package, file->TargetPath );
    else
        name = msi_dup_record_field( row, 2 );

    if (name)
    {
        RegDeleteValueW( hkey1, name );
        RegDeleteValueW( hkey2, name );
    }

    free( name );
    RegCloseKey( hkey1 );
    RegCloseKey( hkey2 );

    if (RemoveFontResourceW( file->TargetPath ))
        package->fonts_changed = TRUE;

    /* the UI chunk */
    uirow = MSI_CreateRecord( 1 );
    uipath = wcsdup( file->TargetPath );
    p = wcsrchr( uipath,'\\' );
    if (p) p++;
    else p = uipath;
    MSI_RecordSetStringW( uirow, 1, p );
    MSI_ProcessMessage(package, INSTALLMESSAGE_ACTIONDATA, uirow);
    msiobj_release( &uirow->hdr );
    free( uipath );
    /* FIXME: call msi_ui_progress? */

    return ERROR_SUCCESS;
}

UINT ACTION_UnregisterFonts( MSIPACKAGE *package )
{
    MSIQUERY *view;
    UINT r;

    if (package->script == SCRIPT_NONE)
        return msi_schedule_action(package, SCRIPT_INSTALL, L"UnregisterFonts");

    r = MSI_DatabaseOpenViewW( package->db, L"SELECT * FROM `Font`", &view );
    if (r != ERROR_SUCCESS)
        return ERROR_SUCCESS;

    r = MSI_IterateRecords( view, NULL, ITERATE_UnregisterFonts, package );
    msiobj_release( &view->hdr );
    broadcast_font_change( package );
    return r;
}
