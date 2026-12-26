/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Digest of a signed Windows Installer file (package, patch or transform)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A Windows Installer file is a compound file; its signature is the stream "\5DigitalSignature" of the root storage.
 * The digest covers, for the root storage and in the same way for every storage inside it, the content of its
 * elements in the order of the bytes of their names, then the class identifier of the storage. The two signature streams
 * of the root storage are left out. A stream with such a name in another storage is content as any other one.
 *
 * The names, sizes, times and state bits of the elements are not covered by that. A file with the stream
 * "\5MsiDigitalSignatureEx" covers them too: that stream holds a digest of these values, and the bytes of the stream
 * come first in the digest of the file. The signature says by its version that the stream has to be there.
 *
 * Two more shapes are refused, as on Windows 10: a file with an empty storage inside the root storage, and one that
 * does not end with the whole last sector that its allocation table names as the next one of another. So nothing can be
 * appended to a signed file or cut off.
 *
 * The content is read through the compound file implementation of ole32, the one the installer itself uses. It does
 * not return the state bits and the times, so these are read from the directory of the file. Everything in the file
 * is untrusted: every index and size is checked, and the work is bounded by the size of the file.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "wincrypt.h"
#include "objbase.h"
#include "wine/debug.h"

#include "msisip.h"

WINE_DEFAULT_DEBUG_CHANNEL(msisip);

#define MAX_DEPTH       32
#define BUFFER_SIZE     0x10000

static const WCHAR signature_name[] = L"\5DigitalSignature";
static const WCHAR signature_ex_name[] = L"\5MsiDigitalSignatureEx";

static BOOL is_signature_stream(const WCHAR *name, DWORD name_size)
{
    return (name_size == sizeof(signature_name) - sizeof(WCHAR) && !memcmp(name, signature_name, name_size)) ||
           (name_size == sizeof(signature_ex_name) - sizeof(WCHAR) && !memcmp(name, signature_ex_name, name_size));
}

/* The order of the elements of a storage in the digest: the bytes of the names, not their characters */
static int compare_names(const void *a, DWORD size_a, const void *b, DWORD size_b)
{
    int ret = memcmp(a, b, min(size_a, size_b));

    return ret ? ret : (size_a < size_b ? -1 : size_a > size_b);
}

/*
 * The directory of the compound file
 */

#define DIR_ENTRY_SIZE  128
#define MAX_DIR_ENTRIES 0x100000    /* 128 MB */
#define SECTOR_LAST     0xfffffffa      /* the first value that is not the number of a sector */
#define NO_ENTRY        0xffffffff

enum { TYPE_STORAGE = 1, TYPE_STREAM = 2, TYPE_ROOT = 5 };

struct dir_entry
{
    WCHAR name[32];
    WORD name_size;             /* in bytes, with the terminating null character */
    BYTE type;
    BYTE color;
    DWORD left, right, child;
    BYTE clsid[16];
    BYTE state[4];
    BYTE times[16];             /* creation and modification time */
    DWORD start;
    BYTE size[8];
};
C_ASSERT(sizeof(struct dir_entry) == DIR_ENTRY_SIZE);

struct directory
{
    struct dir_entry *entries;
    DWORD count;
    DWORD left;                 /* how many entries may still be visited: a sound directory names each one once */
};

static DWORD get_dword(const BYTE *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((DWORD)p[3] << 24);
}

static BOOL bad_file(void)
{
    WARN("the compound file is damaged\n");
    SetLastError(ERROR_FILE_CORRUPT);
    return FALSE;
}

static BOOL read_sector(HANDLE file, DWORD sector, DWORD shift, void *buffer)
{
    LARGE_INTEGER pos;
    DWORD read;

    pos.QuadPart = ((ULONGLONG)sector + 1) << shift;
    if (!SetFilePointerEx(file, pos, NULL, FILE_BEGIN) || !ReadFile(file, buffer, 1u << shift, &read, NULL))
        return FALSE;
    return read == 1u << shift || bad_file();
}

/* The number of the sector that holds the part INDEX of the allocation table */
static BOOL get_table_sector(HANDLE file, const BYTE *header, DWORD shift, DWORD index, BYTE *buffer, DWORD *sector)
{
    DWORD per_sector = (1u << shift) / 4 - 1, next;

    if (index < 109)
    {
        *sector = get_dword(header + 76 + 4 * index);
        return *sector < SECTOR_LAST || bad_file();
    }
    index -= 109;
    /* no loop can last longer than INDEX, which the caller bounds by the size of the file */
    for (next = get_dword(header + 68); ; next = get_dword(buffer + 4 * per_sector))
    {
        if (next >= SECTOR_LAST) return bad_file();
        if (!read_sector(file, next, shift, buffer)) return FALSE;
        if (index < per_sector) break;
        index -= per_sector;
    }
    *sector = get_dword(buffer + 4 * index);
    return *sector < SECTOR_LAST || bad_file();
}

/* The header, the size of a sector as a power of two, and the size of the file */
static BOOL read_header(HANDLE file, BYTE header[512], DWORD *shift, LARGE_INTEGER *size)
{
    static const BYTE magic[8] = { 0xd0, 0xcf, 0x11, 0xe0, 0xa1, 0xb1, 0x1a, 0xe1 };
    DWORD read;

    if (!GetFileSizeEx(file, size) || SetFilePointer(file, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER ||
        !ReadFile(file, header, 512, &read, NULL))
        return FALSE;
    *shift = read == 512 ? header[30] | (header[31] << 8) : 0;
    if ((*shift != 9 && *shift != 12) || memcmp(header, magic, sizeof(magic))) return bad_file();
    return (size->QuadPart >> *shift) <= 0x1000000 || bad_file();
}

/* Whether the file ends with the last sector that the allocation table names as the next one of another, and that sector
 * is whole. The places of free sectors count too. */
static BOOL check_end(HANDLE file)
{
    DWORD shift, sector, last = 0, count, per_sector, i, j;
    BYTE header[512], *table, *list;
    LARGE_INTEGER size;
    BOOL ret = TRUE;

    if (!read_header(file, header, &shift, &size)) return FALSE;
    count = get_dword(header + 44);
    per_sector = (1u << shift) / 4 - 1;
    if (count > size.QuadPart >> shift) return bad_file();
    if (!(table = malloc(2u << shift)))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    list = table + (1u << shift);       /* one part of the list of the sectors of the table, the first 109 are in the header */
    for (i = 0; ret && i < count; i++)
    {
        j = i < 109 ? 0 : (i - 109) % per_sector;
        if (i >= 109 && !j)
        {
            sector = get_dword(i == 109 ? header + 68 : list + 4 * per_sector);
            ret = sector < SECTOR_LAST ? read_sector(file, sector, shift, list) : bad_file();
            if (!ret) break;
        }
        sector = get_dword(i < 109 ? header + 76 + 4 * i : list + 4 * j);
        ret = sector < SECTOR_LAST ? read_sector(file, sector, shift, table) : bad_file();
        for (j = 0; ret && j < 1u << shift; j += 4)
        {
            sector = get_dword(table + j);
            if (sector < SECTOR_LAST && sector > last) last = sector;
        }
    }
    free(table);
    /* sector 0 comes behind the header, which has the size of a sector */
    if (ret && size.QuadPart != ((ULONGLONG)last + 2) << shift)
    {
        WARN("the last sector in use is %lu, the file has %s bytes\n", last, wine_dbgstr_longlong(size.QuadPart));
        SetLastError(TRUST_E_BAD_DIGEST);
        ret = FALSE;
    }
    return ret;
}

static BOOL read_directory(HANDLE file, struct directory *dir)
{
    BYTE header[512], *table = NULL, *new_entries;
    DWORD shift, sector, sectors, table_sector, table_index = ~0u, count = 0, capacity = 0;
    LARGE_INTEGER size;
    BOOL ret = FALSE;

    dir->entries = NULL;
    if (!read_header(file, header, &shift, &size)) return FALSE;
    sectors = size.QuadPart >> shift;
    if (!(table = malloc(1u << shift)))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }

    for (sector = get_dword(header + 48); sector < SECTOR_LAST; sector = get_dword(table + 4 * (sector % (1u << (shift - 2)))))
    {
        if (sector >= sectors || count >= min(sectors, MAX_DIR_ENTRIES >> (shift - 7)))
        {
            bad_file();
            goto done;
        }
        if (count == capacity)
        {
            capacity = capacity ? capacity * 2 : 16;
            if (!(new_entries = realloc(dir->entries, (SIZE_T)capacity << shift)))
            {
                SetLastError(ERROR_OUTOFMEMORY);
                goto done;
            }
            dir->entries = (struct dir_entry *)new_entries;
        }
        if (!read_sector(file, sector, shift, (BYTE *)dir->entries + ((SIZE_T)count << shift))) goto done;
        count++;
        if (table_index != sector >> (shift - 2))
        {
            table_index = sector >> (shift - 2);
            if (!get_table_sector(file, header, shift, table_index, table, &table_sector) ||
                !read_sector(file, table_sector, shift, table))
                goto done;
        }
    }
    dir->count = dir->left = count << (shift - 7);
    ret = (dir->count && dir->entries[0].type == TYPE_ROOT) || bad_file();

done:
    free(table);
    if (!ret)
    {
        free(dir->entries);
        dir->entries = NULL;
    }
    return ret;
}

static int __cdecl compare_entries(const void *a, const void *b)
{
    const struct dir_entry *x = *(const struct dir_entry **)a, *y = *(const struct dir_entry **)b;

    return compare_names(x->name, x->name_size - sizeof(WCHAR), y->name, y->name_size - sizeof(WCHAR));
}

/* The elements of the storage ENTRY, sorted. The tree of siblings is walked without recursion. */
static BOOL get_children(struct directory *dir, const struct dir_entry *entry, const struct dir_entry ***children,
                         DWORD *count)
{
    const struct dir_entry **list = NULL, **new_list;
    DWORD capacity = 0, done = 0, i, next[2];
    const struct dir_entry *child;

    *count = 0;
    next[0] = entry->child;
    next[1] = NO_ENTRY;
    for (;;)
    {
        for (i = 0; i < 2; i++)
        {
            if (next[i] == NO_ENTRY) continue;
            if (next[i] >= dir->count || !dir->left) goto damaged;
            dir->left--;
            child = &dir->entries[next[i]];
            if ((child->type != TYPE_STORAGE && child->type != TYPE_STREAM) || child->name_size < sizeof(WCHAR) ||
                child->name_size > sizeof(child->name) || child->name_size % sizeof(WCHAR))
                goto damaged;
            if (*count == capacity)
            {
                capacity = capacity ? capacity * 2 : 64;
                if (!(new_list = realloc(list, capacity * sizeof(*list))))
                {
                    free(list);
                    SetLastError(ERROR_OUTOFMEMORY);
                    return FALSE;
                }
                list = new_list;
            }
            list[(*count)++] = child;
        }
        if (done == *count) break;
        next[0] = list[done]->left;
        next[1] = list[done]->right;
        done++;
    }
    if (*count) qsort(list, *count, sizeof(*list), compare_entries);
    *children = list;
    return TRUE;

damaged:
    free(list);
    return bad_file();
}

static BOOL hash_entry(HCRYPTHASH hash, struct directory *dir, const struct dir_entry *entry, unsigned int depth)
{
    static const BYTE no_state[4];
    const struct dir_entry **children;
    BOOL ret = TRUE;
    DWORD count, i;

    if (depth > MAX_DEPTH) return bad_file();
    if (depth) ret = CryptHashData(hash, (const BYTE *)entry->name, entry->name_size - sizeof(WCHAR), 0);
    if (entry->type == TYPE_STREAM) ret = ret && CryptHashData(hash, entry->size, 4, 0);
    else ret = ret && CryptHashData(hash, entry->clsid, sizeof(entry->clsid), 0);
    /* a stream has no state bits: what stands there does not count */
    ret = ret && CryptHashData(hash, entry->type == TYPE_STREAM ? no_state : entry->state, sizeof(entry->state), 0);
    if (depth) ret = ret && CryptHashData(hash, entry->times, sizeof(entry->times), 0);
    if (!ret || entry->type == TYPE_STREAM) return ret;

    if (!get_children(dir, entry, &children, &count)) return FALSE;
    for (i = 0; ret && i < count; i++)
    {
        /* only a stream of the root storage is a signature */
        if (!depth && children[i]->type == TYPE_STREAM &&
            is_signature_stream(children[i]->name, children[i]->name_size - sizeof(WCHAR)))
            continue;
        ret = hash_entry(hash, dir, children[i], depth + 1);
    }
    free(children);
    return ret;
}

/* The digest of the names, class identifiers, sizes, state bits and times of all elements */
static BOOL directory_digest(const WCHAR *path, HCRYPTPROV prov, ALG_ID alg, BYTE *digest, DWORD *len)
{
    struct directory dir;
    HCRYPTHASH hash;
    HANDLE file;
    BOOL ret;

    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    ret = read_directory(file, &dir);
    CloseHandle(file);
    if (!ret) return FALSE;
    if ((ret = CryptCreateHash(prov, alg, 0, 0, &hash)))
    {
        ret = hash_entry(hash, &dir, &dir.entries[0], 0) && CryptGetHashParam(hash, HP_HASHVAL, digest, len, 0);
        CryptDestroyHash(hash);
    }
    free(dir.entries);
    return ret;
}

/*
 * The content of the compound file
 */

struct content
{
    HCRYPTHASH hash;
    BYTE *buffer;
    ULONGLONG bytes_left;       /* the streams of a sound file do not overlap */
    ULONGLONG elements_left;
};

static BOOL hash_stream(struct content *content, IStorage *storage, const STATSTG *stat)
{
    ULONGLONG left = stat->cbSize.QuadPart;
    IStream *stream;
    BOOL ret = TRUE;
    HRESULT hr;
    ULONG read;

    if (left > content->bytes_left) return bad_file();
    content->bytes_left -= left;
    hr = IStorage_OpenStream(storage, stat->pwcsName, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream);
    if (FAILED(hr)) return bad_file();
    while (ret && left)
    {
        ULONG len = min(left, BUFFER_SIZE);

        read = 0;
        hr = IStream_Read(stream, content->buffer, len, &read);
        if (FAILED(hr) || read != len) ret = bad_file();
        else ret = CryptHashData(content->hash, content->buffer, len, 0);
        left -= len;
    }
    IStream_Release(stream);
    return ret;
}

static int __cdecl compare_stats(const void *a, const void *b)
{
    const STATSTG *x = a, *y = b;

    return compare_names(x->pwcsName, wcslen(x->pwcsName) * sizeof(WCHAR), y->pwcsName, wcslen(y->pwcsName) * sizeof(WCHAR));
}

static BOOL get_elements(struct content *content, IStorage *storage, STATSTG **elements, DWORD *count)
{
    STATSTG *new_list, stat;
    IEnumSTATSTG *enumerator;
    DWORD capacity = 0;
    BOOL ret = TRUE;
    ULONG fetched;
    HRESULT hr;

    if (FAILED(IStorage_EnumElements(storage, 0, NULL, 0, &enumerator))) return bad_file();
    while (ret)
    {
        hr = IEnumSTATSTG_Next(enumerator, 1, &stat, &fetched);
        if (FAILED(hr)) ret = bad_file();
        if (hr != S_OK) break;
        if (!stat.pwcsName || !content->elements_left)
        {
            CoTaskMemFree(stat.pwcsName);
            ret = bad_file();
            break;
        }
        content->elements_left--;
        if (*count == capacity)
        {
            capacity = capacity ? capacity * 2 : 64;
            if (!(new_list = realloc(*elements, capacity * sizeof(**elements))))
            {
                CoTaskMemFree(stat.pwcsName);
                SetLastError(ERROR_OUTOFMEMORY);
                ret = FALSE;
                break;
            }
            *elements = new_list;
        }
        (*elements)[(*count)++] = stat;
    }
    IEnumSTATSTG_Release(enumerator);
    if (ret && *count) qsort(*elements, *count, sizeof(**elements), compare_stats);
    return ret;
}

static BOOL hash_storage(struct content *content, IStorage *storage, const CLSID *clsid, unsigned int depth)
{
    STATSTG *elements = NULL;
    DWORD count = 0, i;
    IStorage *inner;
    BOOL ret;

    if (depth > MAX_DEPTH) return bad_file();
    ret = get_elements(content, storage, &elements, &count);
    if (ret && depth && !count)
    {
        WARN("an empty storage\n");
        SetLastError(TRUST_E_BAD_DIGEST);
        ret = FALSE;
    }
    for (i = 0; ret && i < count; i++)
    {
        if (elements[i].type != STGTY_STORAGE)
        {
            if (depth || !is_signature_stream(elements[i].pwcsName, wcslen(elements[i].pwcsName) * sizeof(WCHAR)))
                ret = hash_stream(content, storage, &elements[i]);
        }
        else if (FAILED(IStorage_OpenStorage(storage, elements[i].pwcsName, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, NULL,
                                             0, &inner)))
            ret = bad_file();
        else
        {
            ret = hash_storage(content, inner, &elements[i].clsid, depth + 1);
            IStorage_Release(inner);
        }
    }
    for (i = 0; i < count; i++) CoTaskMemFree(elements[i].pwcsName);
    free(elements);
    return ret && CryptHashData(content->hash, (const BYTE *)clsid, sizeof(*clsid), 0);
}

/* If the file has the extended signature stream, checks that it holds the digest of the directory and puts it into the
 * digest of the file. A file that must have the stream and does not is refused: its names, sizes and state bits are not
 * covered by anything. */
static BOOL hash_signature_ex(struct content *content, IStorage *root, const WCHAR *path, HCRYPTPROV prov, ALG_ID alg,
                              BOOL required)
{
    BYTE digest[64], stored[sizeof(digest) + 1];
    DWORD len = sizeof(digest);
    IStream *stream;
    ULONG read = 0;
    HRESULT hr;

    hr = IStorage_OpenStream(root, signature_ex_name, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream);
    if (hr == STG_E_FILENOTFOUND)
    {
        if (required) SetLastError(ERROR_BAD_FORMAT);
        return !required;
    }
    if (FAILED(hr)) return bad_file();
    hr = IStream_Read(stream, stored, sizeof(stored), &read);
    IStream_Release(stream);
    if (FAILED(hr)) return bad_file();
    if (!directory_digest(path, prov, alg, digest, &len)) return FALSE;
    if (read != len || memcmp(stored, digest, len))
    {
        SetLastError(TRUST_E_BAD_DIGEST);
        return FALSE;
    }
    return CryptHashData(content->hash, digest, len, 0);
}

BOOL msi_file_digest(const WCHAR *path, ALG_ID alg, BOOL extended, BYTE *digest, DWORD *len)
{
    WIN32_FILE_ATTRIBUTE_DATA attributes;
    struct content content = { 0 };
    HCRYPTPROV prov = 0;
    IStorage *root;
    BOOL ret = FALSE;
    STATSTG stat;
    HANDLE file;
    HRESULT hr;

    hr = StgOpenStorage(path, NULL, STGM_DIRECT | STGM_READ | STGM_SHARE_DENY_WRITE, NULL, 0, &root);
    if (FAILED(hr))
    {
        SetLastError(HRESULT_FACILITY(hr) == FACILITY_STORAGE || HRESULT_FACILITY(hr) == FACILITY_WIN32 ?
                     HRESULT_CODE(hr) : ERROR_FILE_CORRUPT);
        return FALSE;
    }
    if (FAILED(IStorage_Stat(root, &stat, STATFLAG_NONAME)))
    {
        bad_file();
        goto done;
    }
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) goto done;
    ret = check_end(file);
    CloseHandle(file);
    if (!ret) goto done;
    ret = FALSE;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &attributes)) goto done;
    content.bytes_left = ((ULONGLONG)attributes.nFileSizeHigh << 32) | attributes.nFileSizeLow;
    content.elements_left = content.bytes_left / DIR_ENTRY_SIZE;
    if (!(content.buffer = malloc(BUFFER_SIZE)))
    {
        SetLastError(ERROR_OUTOFMEMORY);
        goto done;
    }
    if (!CryptAcquireContextW(&prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) goto done;
    if (!CryptCreateHash(prov, alg, 0, 0, &content.hash)) goto done;
    ret = hash_signature_ex(&content, root, path, prov, alg, extended) &&
          hash_storage(&content, root, &stat.clsid, 0) && CryptGetHashParam(content.hash, HP_HASHVAL, digest, len, 0);

done:
    if (content.hash) CryptDestroyHash(content.hash);
    if (prov) CryptReleaseContext(prov, 0);
    free(content.buffer);
    IStorage_Release(root);
    return ret;
}
