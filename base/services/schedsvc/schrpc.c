/*
 * Task Scheduler Service
 *
 * Copyright 2014 Dmitry Timoshkov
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
#include <stdio.h>
#include <wctype.h>
#ifdef __REACTOS__
#include <pseh/pseh2.h>
#endif

#define COBJMACROS

#include "windef.h"
#include "initguid.h"
#include "objbase.h"
#include "xmllite.h"
#include "schrpc.h"
#include "taskschd.h"
#include "wine/debug.h"

#include "schedsvc_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(schedsvc);

static const char bom_utf8[] = { 0xef,0xbb,0xbf };

/* the largest task XML the service takes: 64 KB of UTF-16 */
#define MAX_XML_CHARS (32 * 1024)

static BOOL xml_too_long(const WCHAR *xml)
{
    SIZE_T len;

    for (len = 0; xml[len]; len++)
        if (len >= MAX_XML_CHARS) return TRUE;
    return FALSE;
}

struct task_info
{
    BOOL enabled;
};

HRESULT __cdecl SchRpcHighestVersion(DWORD *version)
{
#ifdef __REACTOS__
    struct caller caller;
    HRESULT hr;
#endif

    TRACE("%p\n", version);

#ifdef __REACTOS__
    /* the connection check of taskschd.dll: local, identified callers only */
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    schedsvc_end_call(&caller);
#endif
    *version = MAKELONG(3, 1);
    return S_OK;
}

static WCHAR *get_full_name(const WCHAR *path, WCHAR **relative_path)
{
    static const WCHAR tasksW[] = { '\\','t','a','s','k','s','\\',0 };
    WCHAR *target;
    int len;

    len = GetSystemDirectoryW(NULL, 0);
    len += lstrlenW(tasksW) + lstrlenW(path);

    target = malloc(len * sizeof(WCHAR));
    if (target)
    {
        GetSystemDirectoryW(target, len);
        lstrcatW(target, tasksW);
        if (relative_path)
            *relative_path = target + lstrlenW(target) - 1;
        while (*path == '\\') path++;
        lstrcatW(target, path);
    }
    return target;
}

/*
 * Recursively create all directories in the path.
 */
static HRESULT create_directory(const WCHAR *path)
{
    HRESULT hr = S_OK;
    WCHAR *new_path;
    int len;

    new_path = malloc((lstrlenW(path) + 1) * sizeof(WCHAR));
    if (!new_path) return E_OUTOFMEMORY;

    lstrcpyW(new_path, path);

    len = lstrlenW(new_path);
    while (len && new_path[len - 1] == '\\')
    {
        new_path[len - 1] = 0;
        len--;
    }

    while (!CreateDirectoryW(new_path, NULL))
    {
        WCHAR *slash;
        DWORD last_error = GetLastError();

        if (last_error != ERROR_PATH_NOT_FOUND || !(slash = wcsrchr(new_path, '\\')))
        {
            hr = HRESULT_FROM_WIN32(last_error);
            break;
        }

        len = slash - new_path;
        new_path[len] = 0;
        hr = create_directory(new_path);
        if (hr != S_OK) break;
        new_path[len] = '\\';
    }

    free(new_path);
    return hr;
}

static HRESULT write_xml_utf8(const WCHAR *name, DWORD disposition, const WCHAR *xmlW)
{
    static const char comment[] = "<!-- Task definition created by Wine -->\n";
    HANDLE hfile;
    DWORD size, written;
    char *xml, *out;
    const char *body;
    HRESULT hr = S_OK;

    size = WideCharToMultiByte(CP_UTF8, 0, xmlW, -1, NULL, 0, NULL, NULL);
    if (!size) return HRESULT_FROM_WIN32(GetLastError());
    xml = malloc(size);
    if (!xml) return E_OUTOFMEMORY;
    if (!WideCharToMultiByte(CP_UTF8, 0, xmlW, -1, xml, size, NULL, NULL))
    {
        free(xml);
        return HRESULT_FROM_WIN32(GetLastError());
    }

    /* skip XML declaration with UTF-16 specifier */
    body = xml;
    if (!memcmp(xml, "<?xml", 5))
    {
        const char *p = strchr(xml, '>');
        if (p++) while (isspace((unsigned char)*p)) p++;
        else p = xml;
        body = p;
    }

    /* build the whole file first, so a failed update does not leave half of it */
    size = sizeof(bom_utf8) + strlen(comment) + strlen(body);
    out = malloc(size + 1); /* strcat adds a terminator that is not written */
    if (!out)
    {
        free(xml);
        return E_OUTOFMEMORY;
    }
    memcpy(out, bom_utf8, sizeof(bom_utf8));
    strcpy(out + sizeof(bom_utf8), comment);
    strcat(out, body);
    free(xml);

    /* an update is written next to the task and moved over it, so a failed write keeps the old file */
    if (disposition != CREATE_NEW)
    {
        DWORD attrs = GetFileAttributesW(name);

        if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY))
        {
            WCHAR *temp = malloc((wcslen(name) + 5) * sizeof(WCHAR));

            if (!temp)
            {
                free(out);
                return E_OUTOFMEMORY;
            }
            wcscpy(temp, name);
            wcscat(temp, L".tmp");
            hfile = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0);
            if (hfile == INVALID_HANDLE_VALUE)
                hr = HRESULT_FROM_WIN32(GetLastError());
            else
            {
                if (!WriteFile(hfile, out, size, &written, NULL) || written != size)
                    hr = HRESULT_FROM_WIN32(GetLastError() ? GetLastError() : ERROR_WRITE_FAULT);
                CloseHandle(hfile);
                if (hr == S_OK && !MoveFileExW(temp, name, MOVEFILE_REPLACE_EXISTING))
                    hr = HRESULT_FROM_WIN32(GetLastError());
                if (hr != S_OK) DeleteFileW(temp);
            }
            free(temp);
            free(out);
            return hr;
        }
    }

    hfile = CreateFileW(name, GENERIC_WRITE, 0, NULL, disposition, 0, 0);
    if (hfile == INVALID_HANDLE_VALUE)
    {
        free(out);
        if (GetLastError() == ERROR_FILE_EXISTS)
            return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);

        return HRESULT_FROM_WIN32(GetLastError());
    }

    if (!WriteFile(hfile, out, size, &written, NULL) || written != size)
        hr = HRESULT_FROM_WIN32(GetLastError() ? GetLastError() : ERROR_WRITE_FAULT);
    /* an update may be shorter than the file it replaces */
    else if (!SetEndOfFile(hfile))
        hr = HRESULT_FROM_WIN32(GetLastError());

    free(out);
    CloseHandle(hfile);
    return hr;
}

#ifdef __REACTOS__
static WCHAR *trimmed_copy(const WCHAR *dir)
{
    WCHAR *copy = wcsdup(dir);
    SIZE_T len;

    if (!copy) return NULL;
    for (len = wcslen(copy); len && copy[len - 1] == '\\'; len--) copy[len - 1] = 0;
    return copy;
}

/* the folders that full_dir needs and does not have: how many (UINT_MAX on failure), and the length of the shortest missing prefix */
static unsigned int missing_dirs(const WCHAR *full_dir, SIZE_T *top_len)
{
    WCHAR *copy = trimmed_copy(full_dir), *slash;
    unsigned int n = 0;

    *top_len = 0;
    if (!copy) return ~0u;
    while (GetFileAttributesW(copy) == INVALID_FILE_ATTRIBUTES)
    {
        n++;
        *top_len = wcslen(copy);
        if (!(slash = wcsrchr(copy, '\\'))) break;
        *slash = 0;
    }
    free(copy);
    return n;
}

/* remove the folders of full_dir from the deepest up to the one of length top_len: what this call created */
static void remove_created_dirs(const WCHAR *full_dir, SIZE_T top_len)
{
    WCHAR *copy = trimmed_copy(full_dir), *slash;

    if (!copy) return;
    while (wcslen(copy) >= top_len)
    {
        RemoveDirectoryW(copy);
        if (!(slash = wcsrchr(copy, '\\'))) break;
        *slash = 0;
    }
    free(copy);
}

/* record (or forget) the folders this call created; rel_offset is where the path below the task store starts */
static HRESULT record_dirs(const struct caller *caller, const WCHAR *full_dir, SIZE_T rel_offset, SIZE_T top_len,
                           BOOL forget)
{
    WCHAR *copy = trimmed_copy(full_dir);
    SIZE_T len, end;
    WCHAR saved;
    HRESULT hr = S_OK;

    if (!copy) return E_OUTOFMEMORY;
    end = wcslen(copy);
    for (len = top_len; len <= end && hr == S_OK; len++)
    {
        if (len != end && copy[len] != '\\') continue;
        saved = copy[len];
        copy[len] = 0;
        if (forget) schedsvc_folder_forgotten(copy + rel_offset);
        else hr = schedsvc_folder_recorded(caller, copy + rel_offset);
        copy[len] = saved;
    }
    free(copy);
    return hr;
}
#endif

HRESULT __cdecl SchRpcRegisterTask(const WCHAR *path, const WCHAR *xml, DWORD flags, const WCHAR *sddl,
                                   DWORD task_logon_type, DWORD n_creds, const TASK_USER_CRED *creds,
                                   WCHAR **actual_path, TASK_XML_ERROR_INFO **xml_error_info)
{
    WCHAR *full_name = NULL, *relative_path, *norm_path = NULL, *dir = NULL, *p;
    DWORD disposition;
    BOOL existed;
    unsigned int n_created = 0;
    SIZE_T top_len = 0;
    struct caller caller;
    HRESULT hr;

    TRACE("%s,%s,%#lx,%s,%lu,%lu,%p,%p,%p\n", debugstr_w(path), debugstr_w(xml), flags,
          debugstr_w(sddl), task_logon_type, n_creds, creds, actual_path, xml_error_info);

    *actual_path = NULL;
    *xml_error_info = NULL;

#ifdef __REACTOS__
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;

    /* the service keeps and parses what it is given: bound it */
    if (xml_too_long(xml))
    {
        WARN("refusing a task of more than %u characters\n", MAX_XML_CHARS);
        hr = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        goto done;
    }

    /* a task the service cannot read would only fail at every reload */
    if (FAILED(hr = schedsvc_validate_xml(xml))) goto done;
#endif

    /* FIXME: assume that validation is performed on the client side */
    if (flags & TASK_VALIDATE_ONLY)
    {
        hr = S_OK;
        goto done;
    }

    switch (flags & (TASK_CREATE | TASK_UPDATE))
    {
    default:
    case TASK_CREATE:
        disposition = CREATE_NEW;
        break;

    case TASK_UPDATE:
        disposition = OPEN_EXISTING;
        break;

    case (TASK_CREATE | TASK_UPDATE):
        disposition = OPEN_ALWAYS;
        break;
    }

    if (path)
    {
#ifdef __REACTOS__
        if (!schedsvc_valid_path(path) || !*path)
        {
            hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
            goto done;
        }
        /* '/' and '\\' both separate; a task name does not end with one */
        if (!(norm_path = wcsdup(path)))
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        for (p = norm_path; *p; p++) if (*p == '/') *p = '\\';
        if (norm_path[lstrlenW(norm_path) - 1] == '\\')
        {
            hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
            goto done;
        }
        path = norm_path;
#endif
        full_name = get_full_name(path, &relative_path);
        if (!full_name)
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
    }
    else
    {
        IID iid;
        WCHAR uuid_str[39];

        UuidCreate(&iid);
        StringFromGUID2(&iid, uuid_str, 39);

        full_name = get_full_name(uuid_str, &relative_path);
        if (!full_name)
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        /* skip leading '\' */
        relative_path++;
    }

#ifdef __REACTOS__
    /* the check and the write are one step: nobody replaces a task in between */
    schedsvc_lock();
    existed = GetFileAttributesW(full_name) != INVALID_FILE_ATTRIBUTES;
    if (existed && disposition != CREATE_NEW)
        hr = schedsvc_check_owner(&caller, relative_path); /* only the owner or an administrator replaces a task */
    else if (!existed)
        hr = schedsvc_check_quota(&caller);
    else
        hr = S_OK;
    if (FAILED(hr))
    {
        schedsvc_unlock();
        goto done;
    }
#else
    existed = TRUE;
#endif

#ifdef __REACTOS__
    /* the folders of the task are created only by a call that may create the task, and removed again if it fails */
    if (path && wcschr(path, '\\') && disposition != OPEN_EXISTING)
    {
        if (!(dir = wcsdup(full_name)))
        {
            hr = E_OUTOFMEMORY;
            goto unlock;
        }
        *wcsrchr(dir, '\\') = 0;
        n_created = missing_dirs(dir, &top_len);
        if (n_created == ~0u)
        {
            n_created = 0;
            hr = E_OUTOFMEMORY;
            goto unlock;
        }
        if (n_created)
        {
            if (FAILED(hr = schedsvc_check_folder_quota(&caller, n_created))) goto unlock;
            hr = create_directory(dir);
            if (hr != S_OK && hr != HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS))
            {
                remove_created_dirs(dir, top_len);
                goto unlock;
            }
            if (FAILED(hr = record_dirs(&caller, dir, relative_path - full_name, top_len, FALSE)))
            {
                record_dirs(&caller, dir, relative_path - full_name, top_len, TRUE);
                remove_created_dirs(dir, top_len);
                goto unlock;
            }
        }
    }

    hr = write_xml_utf8(full_name, disposition, xml);
    if (hr == S_OK)
    {
        schedsvc_auto_start();
        hr = schedsvc_task_registered(&caller, relative_path, xml);
        if (hr != S_OK && !existed) DeleteFileW(full_name); /* no record, no task */
        if (hr == S_OK) *actual_path = wcsdup(relative_path);
    }
    if (hr != S_OK && n_created)
    {
        record_dirs(&caller, dir, relative_path - full_name, top_len, TRUE);
        remove_created_dirs(dir, top_len);
    }
unlock:
    schedsvc_unlock();
#endif

done:
    free(dir);
    free(norm_path);
    free(full_name);
#ifdef __REACTOS__
    schedsvc_end_call(&caller);
#endif
    return hr;
}

static int detect_encoding(const void *buffer, DWORD size)
{
    if (size >= sizeof(bom_utf8) && !memcmp(buffer, bom_utf8, sizeof(bom_utf8)))
        return CP_UTF8;
    else
    {
        int flags = IS_TEXT_UNICODE_SIGNATURE |
                    IS_TEXT_UNICODE_REVERSE_SIGNATURE |
                    IS_TEXT_UNICODE_ODD_LENGTH;
        IsTextUnicode(buffer, size, &flags);
        if (flags & IS_TEXT_UNICODE_SIGNATURE)
            return -1;
        if (flags & IS_TEXT_UNICODE_REVERSE_SIGNATURE)
            return -2;
        return CP_ACP;
    }
}

static HRESULT read_xml(const WCHAR *name, WCHAR **xml)
{
    char *src, *buff;
    HANDLE hfile;
    DWORD size, attrs;
    HRESULT hr = S_OK;
    int cp;

    attrs = GetFileAttributesW(name);
    if (attrs == INVALID_FILE_ATTRIBUTES)
        return HRESULT_FROM_WIN32(GetLastError());
    if (attrs & FILE_ATTRIBUTE_DIRECTORY)
        return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);

    hfile = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, 0);
    if (hfile == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());

    size = GetFileSize(hfile, NULL);
    /* a stored task is at most MAX_XML_CHARS characters; UTF-8 takes up to 3 bytes of each */
    if (size == INVALID_FILE_SIZE || size > MAX_XML_CHARS * 3)
    {
        CloseHandle(hfile);
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }
    buff = src = malloc(size + 2);
    if (!src)
    {
        CloseHandle(hfile);
        return E_OUTOFMEMORY;
    }

    src[size] = 0;
    src[size + 1] = 0;

    if (!ReadFile(hfile, src, size, &size, NULL))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(hfile);
        free(src);
        return hr;
    }
    CloseHandle(hfile);
    src[size] = 0;
    src[size + 1] = 0;

    cp = detect_encoding(src, size);
    if (cp < 0)
    {
        *xml = (WCHAR *)src;
        return S_OK;
    }

    if (cp == CP_UTF8 && size >= sizeof(bom_utf8) && !memcmp(src, bom_utf8, sizeof(bom_utf8)))
        src += sizeof(bom_utf8);

    size = MultiByteToWideChar(cp, 0, src, -1, NULL, 0);
    *xml = malloc(size * sizeof(WCHAR));
    if (*xml)
        MultiByteToWideChar(cp, 0, src, -1, *xml, size);
    else
        hr = E_OUTOFMEMORY;
    free(buff);

    return hr;
}

static HRESULT read_text_value(IXmlReader *reader, WCHAR **value)
{
    HRESULT hr;
    XmlNodeType type;

    while (IXmlReader_Read(reader, &type) == S_OK)
    {
        switch (type)
        {
            case XmlNodeType_Text:
                if (FAILED(hr = IXmlReader_GetValue(reader, (const WCHAR **)value, NULL)))
                    return hr;
                TRACE("%s\n", debugstr_w(*value));
                return S_OK;

            case XmlNodeType_Whitespace:
            case XmlNodeType_Comment:
                break;

            default:
                FIXME("unexpected node type %d\n", type);
                return E_FAIL;
        }
    }

    return E_FAIL;
}

static HRESULT read_variantbool_value(IXmlReader *reader, VARIANT_BOOL *vbool)
{
    WCHAR *value;
    HRESULT hr;

    *vbool = VARIANT_FALSE;

    if (FAILED(hr = read_text_value(reader, &value)))
        return hr;

    if (!wcscmp(value, L"true"))
    {
        *vbool = VARIANT_TRUE;
    }
    else if (wcscmp(value, L"false"))
    {
        WARN("unexpected bool value %s\n", debugstr_w(value));
        return SCHED_E_INVALIDVALUE;
    }

    return S_OK;
}

static HRESULT read_task_settings(IXmlReader *reader, struct task_info *info)
{
    VARIANT_BOOL bool_val;
    const WCHAR *name;
    XmlNodeType type;
    HRESULT hr;

    if (IXmlReader_IsEmptyElement(reader))
    {
        TRACE("Settings is empty.\n");
        return S_OK;
    }

    while (IXmlReader_Read(reader, &type) == S_OK)
    {
        switch (type)
        {
            case XmlNodeType_EndElement:
                hr = IXmlReader_GetLocalName(reader, &name, NULL);
                if (hr != S_OK) return hr;

                TRACE("/%s\n", debugstr_w(name));

                if (!wcscmp(name, L"Settings"))
                    return S_OK;

                break;

            case XmlNodeType_Element:
                hr = IXmlReader_GetLocalName(reader, &name, NULL);
                if (hr != S_OK) return hr;

                TRACE("Element: %s\n", debugstr_w(name));

                if (!wcscmp(name, L"Enabled"))
                {
                    if (FAILED(hr = read_variantbool_value(reader, &bool_val)))
                        return hr;
                    info->enabled = !!bool_val;
                }
                break;
            default:
                break;
        }
    }

    WARN("Settings was not terminated\n");
    return SCHED_E_MALFORMEDXML;
}

static HRESULT read_task_info(IXmlReader *reader, struct task_info *info)
{
    const WCHAR *name;
    XmlNodeType type;
    HRESULT hr;

    if (IXmlReader_IsEmptyElement(reader))
    {
        TRACE("Task is empty\n");
        return S_OK;
    }
    while (IXmlReader_Read(reader, &type) == S_OK)
    {
        switch (type)
        {
            case XmlNodeType_EndElement:
                if (FAILED(hr = IXmlReader_GetLocalName(reader, &name, NULL)))
                    return hr;

                if (!wcscmp(name, L"Task"))
                    return S_OK;
                break;

            case XmlNodeType_Element:
                if (FAILED(hr = IXmlReader_GetLocalName(reader, &name, NULL)))
                    return hr;

                TRACE("Element: %s\n", debugstr_w(name));

                if (!wcscmp(name, L"Settings"))
                {
                    if (FAILED(hr = read_task_settings(reader, info)))
                        return hr;
                }
                break;

            default:
                break;
        }
    }

    WARN("Task was not terminated\n");
    return SCHED_E_MALFORMEDXML;

}

static HRESULT read_task_root(IXmlReader *reader, struct task_info *info)
{
    const WCHAR *name;
    XmlNodeType type;
    HRESULT hr = S_OK;

    while (IXmlReader_Read(reader, &type) == S_OK)
    {
        if (type != XmlNodeType_Element) continue;
        if (FAILED(hr = IXmlReader_GetLocalName(reader, &name, NULL)))
            return hr;

        TRACE("Element: %s\n", debugstr_w(name));
        if (wcscmp(name, L"Task"))
            continue;

        hr = read_task_info(reader, info);
        break;
    }
    return hr;
}

static HRESULT read_task_info_from_xml(const WCHAR *xml, struct task_info *info)
{
    IXmlReader *reader;
    IStream *stream;
#ifndef __REACTOS__
    HGLOBAL hmem;
    void *buf;
#endif
    volatile HRESULT hr;
    volatile BOOL faulted = FALSE;

    memset(info, 0, sizeof(*info));

#ifdef __REACTOS__
    if (FAILED(hr = schedsvc_open_xml(xml, &stream))) return hr;
#else
    if (!(hmem = GlobalAlloc(0, wcslen(xml) * sizeof(WCHAR))))
        return E_OUTOFMEMORY;

    buf = GlobalLock(hmem);
    memcpy(buf, xml, lstrlenW(xml) * sizeof(WCHAR));
    GlobalUnlock(hmem);

    if (FAILED(hr = CreateStreamOnHGlobal(hmem, TRUE, &stream)))
    {
        GlobalFree(hmem);
        return hr;
    }
#endif

    if (FAILED(hr = CreateXmlReader(&IID_IXmlReader, (void **)&reader, NULL)))
    {
        IStream_Release(stream);
        return hr;
    }

    if (FAILED(hr = IXmlReader_SetInput(reader, (IUnknown *)stream)))
        goto done;

#ifdef __REACTOS__
    /* the XML is what a user registered: a fault in the parser fails the call, not the service */
    _SEH2_TRY
    {
        hr = read_task_root(reader, info);
    }
    _SEH2_EXCEPT(schedsvc_log_fault(_SEH2_GetExceptionInformation()))
    {
        hr = E_FAIL;
        faulted = TRUE;
    }
    _SEH2_END;
#else
    hr = read_task_root(reader, info);
#endif

done:
    if (!faulted)
    {
        IXmlReader_Release(reader);
        IStream_Release(stream);
    }
    if (FAILED(hr))
    {
        WARN("Failed parsing xml, hr %#lx.\n", hr);
        return SCHED_E_MALFORMEDXML;
    }
    return S_OK;
}

HRESULT __cdecl SchRpcRetrieveTask(const WCHAR *path, const WCHAR *languages, ULONG *n_languages, WCHAR **xml)
{
    WCHAR *full_name;
    struct caller caller;
    HRESULT hr;

    TRACE("%s,%s,%p,%p\n", debugstr_w(path), debugstr_w(languages), n_languages, xml);

    *xml = NULL;
#ifdef __REACTOS__
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    if (!schedsvc_valid_path(path))
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    if (FAILED(hr))
    {
        schedsvc_end_call(&caller);
        return hr;
    }
#endif
    full_name = get_full_name(path, NULL);
    if (!full_name)
    {
        schedsvc_end_call(&caller);
        return E_OUTOFMEMORY;
    }

    /* the XML of a task is for its owner and the administrators; the check and the read are one step */
    schedsvc_lock();
    hr = schedsvc_check_owner(&caller, path);
    if (hr == S_OK) hr = read_xml(full_name, xml);
    schedsvc_unlock();
    if (hr != S_OK) *xml = NULL;

    schedsvc_end_call(&caller);
    free(full_name);
    return hr;
}

HRESULT __cdecl SchRpcCreateFolder(const WCHAR *path, const WCHAR *sddl, DWORD flags)
{
    WCHAR *full_name, *relative_path;
    struct caller caller;
    SIZE_T top_len;
    unsigned int n;
    HRESULT hr;

    TRACE("%s,%s,%#lx\n", debugstr_w(path), debugstr_w(sddl), flags);

    if (flags) return E_INVALIDARG;

#ifdef __REACTOS__
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    if (!schedsvc_valid_path(path))
    {
        schedsvc_end_call(&caller);
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    }
#endif
    full_name = get_full_name(path, &relative_path);
    if (!full_name)
    {
        schedsvc_end_call(&caller);
        return E_OUTOFMEMORY;
    }

    schedsvc_lock();
    n = missing_dirs(full_name, &top_len);
    if (n == ~0u)
        hr = E_OUTOFMEMORY;
    else if (!n)
        hr = HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    else if (SUCCEEDED(hr = schedsvc_check_folder_quota(&caller, n)))
    {
        hr = create_directory(full_name);
        if (hr == S_OK && FAILED(hr = record_dirs(&caller, full_name, relative_path - full_name, top_len, FALSE)))
            record_dirs(&caller, full_name, relative_path - full_name, top_len, TRUE);
        if (hr != S_OK) remove_created_dirs(full_name, top_len);
    }
    schedsvc_unlock();

    schedsvc_end_call(&caller);
    free(full_name);
    return hr;
}

HRESULT __cdecl SchRpcSetSecurity(const WCHAR *path, const WCHAR *sddl, DWORD flags)
{
    FIXME("%s,%s,%#lx: stub\n", debugstr_w(path), debugstr_w(sddl), flags);
    return E_NOTIMPL;
}

HRESULT __cdecl SchRpcGetSecurity(const WCHAR *path, DWORD flags, WCHAR **sddl)
{
    FIXME("%s,%#lx,%p: stub\n", debugstr_w(path), flags, sddl);
    return E_NOTIMPL;
}

static void free_list(TASK_NAMES list, LONG count)
{
    LONG i;

    for (i = 0; i < count; i++)
        free(list[i]);

    free(list);
}

static inline BOOL is_directory(const WIN32_FIND_DATAW *data)
{
    if (data->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
    {
        if (data->cFileName[0] == '.')
        {
            if (!data->cFileName[1] || (data->cFileName[1] == '.' && !data->cFileName[2]))
                return FALSE;
        }
        return TRUE;
    }
    return FALSE;
}

static inline BOOL is_file(const WIN32_FIND_DATAW *data)
{
    return !(data->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
}

HRESULT __cdecl SchRpcEnumFolders(const WCHAR *path, DWORD flags, DWORD *start_index, DWORD n_requested,
                                  DWORD *n_names, TASK_NAMES *names)
{
    static const WCHAR allW[] = {'\\','*',0};
    HRESULT hr = S_OK;
    WCHAR *full_name;
    WCHAR pathW[MAX_PATH];
    WIN32_FIND_DATAW data;
    HANDLE handle;
    DWORD allocated, count, index;
    TASK_NAMES list;
    struct caller caller;

    TRACE("%s,%#lx,%lu,%lu,%p,%p\n", debugstr_w(path), flags, *start_index, n_requested, n_names, names);

    *n_names = 0;
    *names = NULL;

    if (flags & ~TASK_ENUM_HIDDEN) return E_INVALIDARG;

    if (!n_requested) n_requested = ~0u;

#ifdef __REACTOS__
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    schedsvc_end_call(&caller);
    if (!schedsvc_valid_path(path)) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
#endif
    full_name = get_full_name(path, NULL);
    if (!full_name) return E_OUTOFMEMORY;

    /* the name, the two characters of "\*" and the terminator have to fit in pathW */
    if (lstrlenW(full_name) + 2 + 1 > MAX_PATH)
    {
        free(full_name);
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    }

    lstrcpyW(pathW, full_name);
    lstrcatW(pathW, allW);

    free(full_name);

    allocated = 64;
    list = malloc(allocated * sizeof(list[0]));
    if (!list) return E_OUTOFMEMORY;

    index = count = 0;

    handle = FindFirstFileW(pathW, &data);
    if (handle == INVALID_HANDLE_VALUE)
    {
        free(list);
        if (GetLastError() == ERROR_PATH_NOT_FOUND)
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        return HRESULT_FROM_WIN32(GetLastError());
    }

    do
    {
        if (is_directory(&data) && index++ >= *start_index)
        {
            if (count >= allocated)
            {
                TASK_NAMES new_list;
                allocated *= 2;
                new_list = realloc(list, allocated * sizeof(list[0]));
                if (!new_list)
                {
                    hr = E_OUTOFMEMORY;
                    break;
                }
                list = new_list;
            }

            TRACE("adding %s\n", debugstr_w(data.cFileName));

            list[count] = wcsdup(data.cFileName);
            if (!list[count])
            {
                hr = E_OUTOFMEMORY;
                break;
            }

            count++;

            if (count >= n_requested)
            {
                hr = S_FALSE;
                break;
            }
        }
    } while (FindNextFileW(handle, &data));

    FindClose(handle);

    if (FAILED(hr))
    {
        free_list(list, count);
        return hr;
    }

    *n_names = count;

    if (count)
    {
        *names = list;
        *start_index = index;
        return hr;
    }

    free(list);
    *names = NULL;
    return *start_index ? S_FALSE : S_OK;
}

HRESULT __cdecl SchRpcEnumTasks(const WCHAR *path, DWORD flags, DWORD *start_index, DWORD n_requested,
                                DWORD *n_names, TASK_NAMES *names)
{
    static const WCHAR allW[] = {'\\','*',0};
    HRESULT hr = S_OK;
    WCHAR *full_name;
    WCHAR pathW[MAX_PATH];
    WIN32_FIND_DATAW data;
    HANDLE handle;
    DWORD allocated, count, index;
    TASK_NAMES list;
    struct caller caller;

    TRACE("%s,%#lx,%lu,%lu,%p,%p\n", debugstr_w(path), flags, *start_index, n_requested, n_names, names);

    *n_names = 0;
    *names = NULL;

    if (flags & ~TASK_ENUM_HIDDEN) return E_INVALIDARG;

    if (!n_requested) n_requested = ~0u;

#ifdef __REACTOS__
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    schedsvc_end_call(&caller);
    if (!schedsvc_valid_path(path)) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
#endif
    full_name = get_full_name(path, NULL);
    if (!full_name) return E_OUTOFMEMORY;

    /* the name, the two characters of "\*" and the terminator have to fit in pathW */
    if (lstrlenW(full_name) + 2 + 1 > MAX_PATH)
    {
        free(full_name);
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    }

    lstrcpyW(pathW, full_name);
    lstrcatW(pathW, allW);

    free(full_name);

    allocated = 64;
    list = malloc(allocated * sizeof(list[0]));
    if (!list) return E_OUTOFMEMORY;

    index = count = 0;

    handle = FindFirstFileW(pathW, &data);
    if (handle == INVALID_HANDLE_VALUE)
    {
        free(list);
        if (GetLastError() == ERROR_PATH_NOT_FOUND)
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        return HRESULT_FROM_WIN32(GetLastError());
    }

    do
    {
        if (is_file(&data) && index++ >= *start_index)
        {
            if (count >= allocated)
            {
                TASK_NAMES new_list;
                allocated *= 2;
                new_list = realloc(list, allocated * sizeof(list[0]));
                if (!new_list)
                {
                    hr = E_OUTOFMEMORY;
                    break;
                }
                list = new_list;
            }

            TRACE("adding %s\n", debugstr_w(data.cFileName));

            list[count] = wcsdup(data.cFileName);
            if (!list[count])
            {
                hr = E_OUTOFMEMORY;
                break;
            }

            count++;

            if (count >= n_requested)
            {
                hr = S_FALSE;
                break;
            }
        }
    } while (FindNextFileW(handle, &data));

    FindClose(handle);

    if (FAILED(hr))
    {
        free_list(list, count);
        return hr;
    }

    *n_names = count;

    if (count)
    {
        *names = list;
        *start_index = index;
        return hr;
    }

    free(list);
    *names = NULL;
    return *start_index ? S_FALSE : S_OK;
}

/*
 * IRegisteredTask::put_Enabled: set <Settings><Enabled> in the task XML, text only, and write the file and the
 * record back. The record keeps its registrant: this is not a registration.
 */
static HRESULT patch_enabled(const WCHAR *xml, BOOL enable, WCHAR **out)
{
    const WCHAR *value = enable ? L"true" : L"false";
    const WCHAR *settings, *settings_end, *enabled, *enabled_end, *at = NULL, *skip;
    WCHAR element[64], *result;
    SIZE_T prefix, len;

    _snwprintf(element, ARRAYSIZE(element), L"<Enabled>%s</Enabled>", value);
    *out = NULL;

    if ((settings = wcsstr(xml, L"<Settings>")))
    {
        if (!(settings_end = wcsstr(settings, L"</Settings>"))) return SCHED_E_MALFORMEDXML;
        enabled = wcsstr(settings, L"<Enabled>");
        if (enabled && enabled < settings_end)
        {
            if (!(enabled_end = wcsstr(enabled, L"</Enabled>")) || enabled_end > settings_end)
                return SCHED_E_MALFORMEDXML;
            prefix = enabled - xml;
            skip = enabled_end + wcslen(L"</Enabled>");
        }
        else
        {
            prefix = settings + wcslen(L"<Settings>") - xml;
            skip = xml + prefix;
        }
    }
    else if ((settings = wcsstr(xml, L"<Settings/>")))
    {
        prefix = settings - xml;
        skip = settings + wcslen(L"<Settings/>");
        _snwprintf(element, ARRAYSIZE(element), L"<Settings><Enabled>%s</Enabled></Settings>", value);
    }
    else if (wcsstr(xml, L"Settings"))
        return SCHED_E_MALFORMEDXML;    /* a form this does not edit: do not guess */
    else
    {
        const WCHAR *p = xml;

        while ((p = wcsstr(p, L"</Task>"))) { at = p; p++; }
        if (!at) return SCHED_E_MALFORMEDXML;
        prefix = at - xml;
        skip = at;
        _snwprintf(element, ARRAYSIZE(element), L"<Settings><Enabled>%s</Enabled></Settings>", value);
    }

    len = prefix + wcslen(element) + wcslen(skip) + 1;
    if (!(result = malloc(len * sizeof(WCHAR)))) return E_OUTOFMEMORY;
    memcpy(result, xml, prefix * sizeof(WCHAR));
    wcscpy(result + prefix, element);
    wcscpy(result + prefix + wcslen(element), skip);
    *out = result;
    return S_OK;
}

/* the XML without the BOM and the leading comment that the service itself writes into every file */
static const WCHAR *strip_file_header(const WCHAR *xml)
{
    const WCHAR *end;

    if (*xml == 0xfeff) xml++;
    while (iswspace(*xml)) xml++;
    if (!wcsncmp(xml, L"<!--", 4) && (end = wcsstr(xml, L"-->")))
    {
        xml = end + 3;
        while (iswspace(*xml)) xml++;
    }
    return xml;
}

HRESULT __cdecl SchRpcEnumInstances(const WCHAR *path, DWORD flags, DWORD *n_guids, GUID **guids)
{
    struct caller caller;
    HRESULT hr;

    TRACE("%s,%#lx,%p,%p\n", debugstr_w(path), flags, n_guids, guids);

    *n_guids = 0;
    *guids = NULL;
    if (flags) return E_INVALIDARG;
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    if (path && !schedsvc_valid_path(path))
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    else
        hr = schedsvc_enum_instances(&caller, path, n_guids, guids);
    schedsvc_end_call(&caller);
    return hr;
}

HRESULT __cdecl SchRpcGetInstanceInfo(GUID guid, WCHAR **path, DWORD *task_state, WCHAR **action,
                                      WCHAR **info, DWORD *n_instances, GUID **instances, DWORD *pid)
{
    struct caller caller;
    HRESULT hr;

    TRACE("%s,%p,%p,%p,%p,%p,%p,%p\n", wine_dbgstr_guid(&guid), path, task_state, action,
          info, n_instances, instances, pid);

    *path = *action = *info = NULL;
    *instances = NULL;
    *n_instances = 0;
    *task_state = TASK_STATE_UNKNOWN;
    *pid = 0;
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    hr = schedsvc_instance_info(&caller, &guid, path, task_state, action, info, n_instances, instances, pid);
    schedsvc_end_call(&caller);
    return hr;
}

HRESULT __cdecl SchRpcStopInstance(GUID guid, DWORD flags)
{
    struct caller caller;
    HRESULT hr;

    TRACE("%s,%#lx\n", wine_dbgstr_guid(&guid), flags);

    if (flags) return E_INVALIDARG;
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    hr = schedsvc_stop(&caller, NULL, &guid);
    schedsvc_end_call(&caller);
    return hr;
}

HRESULT __cdecl SchRpcStop(const WCHAR *path, DWORD flags)
{
    struct caller caller;
    HRESULT hr;

    TRACE("%s,%#lx\n", debugstr_w(path), flags);

    if (flags) return E_INVALIDARG;
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    if (path && !schedsvc_valid_path(path))
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    else
        hr = schedsvc_stop(&caller, path, NULL);
    schedsvc_end_call(&caller);
    return hr;
}

HRESULT __cdecl SchRpcRun(const WCHAR *path, DWORD n_args, const WCHAR **args, DWORD flags,
                          DWORD session_id, const WCHAR *user, GUID *guid)
{
#ifdef __REACTOS__
    struct caller caller;
    HRESULT hr;

    TRACE("%s,%lu,%p,%#lx,%#lx,%s,%p\n", debugstr_w(path), n_args, args, flags,
          session_id, debugstr_w(user), guid);
    memset(guid, 0, sizeof(*guid));
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    if (!schedsvc_valid_path(path))
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    else
        hr = schedsvc_run_task(&caller, path, guid);
    schedsvc_end_call(&caller);
    return hr;
#else
    FIXME("%s,%lu,%p,%#lx,%#lx,%s,%p: stub\n", debugstr_w(path), n_args, args, flags,
          session_id, debugstr_w(user), guid);
    return E_NOTIMPL;
#endif
}

HRESULT __cdecl SchRpcDelete(const WCHAR *path, DWORD flags)
{
    WCHAR *full_name;
    HRESULT hr = S_OK;
    struct caller caller;
    DWORD attrs;

    TRACE("%s,%#lx\n", debugstr_w(path), flags);

    if (flags) return E_INVALIDARG;

#ifdef __REACTOS__
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
#endif
    while (*path == '\\' || *path == '/') path++;
    if (!*path)
    {
        hr = E_ACCESSDENIED;
        goto done;
    }

#ifdef __REACTOS__
    if (!schedsvc_valid_path(path))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        goto done;
    }
#endif
    full_name = get_full_name(path, NULL);
    if (!full_name)
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }

#ifdef __REACTOS__
    schedsvc_lock();
    attrs = GetFileAttributesW(full_name);
    if (attrs == INVALID_FILE_ATTRIBUTES)
        hr = HRESULT_FROM_WIN32(GetLastError());
    else if (attrs & FILE_ATTRIBUTE_DIRECTORY)
    {
        /* a folder has no owner; only an empty one goes */
        if (!RemoveDirectoryW(full_name)) hr = HRESULT_FROM_WIN32(GetLastError());
        else schedsvc_folder_forgotten(path);
    }
    else
    {
        /* only the owner or an administrator deletes a task; the record goes first, so a task
           whose file cannot be deleted stops running */
        hr = schedsvc_check_owner(&caller, path);
        if (hr == S_OK) hr = schedsvc_task_deleted(path);
        if (hr == S_OK && !DeleteFileW(full_name)) hr = HRESULT_FROM_WIN32(GetLastError());
    }
    schedsvc_unlock();
#else
    if (!RemoveDirectoryW(full_name))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        if (hr == HRESULT_FROM_WIN32(ERROR_DIRECTORY))
            hr = DeleteFileW(full_name) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
#endif

    free(full_name);
done:
#ifdef __REACTOS__
    schedsvc_end_call(&caller);
#endif
    return hr;
}

HRESULT __cdecl SchRpcRename(const WCHAR *path, const WCHAR *name, DWORD flags)
{
    FIXME("%s,%s,%#lx: stub\n", debugstr_w(path), debugstr_w(name), flags);
    return E_NOTIMPL;
}

HRESULT __cdecl SchRpcScheduledRuntimes(const WCHAR *path, SYSTEMTIME *start, SYSTEMTIME *end, DWORD flags,
                                        DWORD n_requested, DWORD *n_runtimes, SYSTEMTIME **runtimes)
{
    struct caller caller;
    HRESULT hr;

    TRACE("%s,%p,%p,%#lx,%lu,%p,%p\n", debugstr_w(path), start, end, flags,
          n_requested, n_runtimes, runtimes);

    *n_runtimes = 0;
    *runtimes = NULL;
    if (flags) return E_INVALIDARG;
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    if (!schedsvc_valid_path(path))
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    else
        hr = schedsvc_scheduled_runtimes(&caller, path, start, end, n_requested, n_runtimes, runtimes);
    schedsvc_end_call(&caller);
    return hr;
}

HRESULT __cdecl SchRpcGetLastRunInfo(const WCHAR *path, SYSTEMTIME *last_runtime, DWORD *last_return_code)
{
    struct caller caller;
    HRESULT hr;

    TRACE("%s,%p,%p\n", debugstr_w(path), last_runtime, last_return_code);

    memset(last_runtime, 0, sizeof(*last_runtime));
    *last_return_code = SCHED_S_TASK_HAS_NOT_RUN;
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    if (!schedsvc_valid_path(path))
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    else
        hr = schedsvc_get_last_run(&caller, path, last_runtime, last_return_code);
    schedsvc_end_call(&caller);
    return hr;
}

HRESULT __cdecl SchRpcGetTaskInfo(const WCHAR *path, DWORD flags, DWORD *enabled, DWORD *task_state)
{
    WCHAR *full_name, *xml;
    struct task_info info;
    struct caller caller;
    HRESULT hr;

    TRACE("%s,%#lx,%p,%p\n", debugstr_w(path), flags, enabled, task_state);

#ifdef __REACTOS__
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    if (!schedsvc_valid_path(path))
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    if (FAILED(hr))
    {
        schedsvc_end_call(&caller);
        return hr;
    }
#endif
    full_name = get_full_name(path, NULL);
    if (!full_name)
    {
        schedsvc_end_call(&caller);
        return E_OUTOFMEMORY;
    }

    schedsvc_lock();
    hr = schedsvc_check_owner(&caller, path);
    if (hr == S_OK) hr = read_xml(full_name, &xml);
    schedsvc_unlock();
    schedsvc_end_call(&caller);
    free(full_name);
    if (hr != S_OK) return hr;
    hr = read_task_info_from_xml(xml, &info);
    free(xml);
    if (FAILED(hr)) return hr;

    *enabled = info.enabled;
    if (flags & SCH_FLAG_STATE)
        *task_state = !*enabled ? TASK_STATE_DISABLED :
                      schedsvc_task_running(path) ? TASK_STATE_RUNNING : TASK_STATE_READY;
    else
        *task_state = TASK_STATE_UNKNOWN;
    return S_OK;
}

HRESULT __cdecl SchRpcGetNumberOfMissedRuns(const WCHAR *path, DWORD *runs)
{
    struct caller caller;
    SYSTEMTIME last;
    DWORD result;
    HRESULT hr;

    TRACE("%s,%p\n", debugstr_w(path), runs);

    /* missed runs are not tracked (StartWhenAvailable catch-up is phase 2): none, for a task the caller may see */
    *runs = 0;
    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    if (!schedsvc_valid_path(path))
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    else
        hr = schedsvc_get_last_run(&caller, path, &last, &result);
    schedsvc_end_call(&caller);
    return hr;
}

HRESULT __cdecl SchRpcEnableTask(const WCHAR *path, DWORD enabled)
{
    WCHAR *full_name, *xml = NULL, *patched = NULL;
    struct caller caller;
    HRESULT hr;

    TRACE("%s,%lu\n", debugstr_w(path), enabled);

    if (FAILED(hr = schedsvc_begin_call(&caller))) return hr;
    if (!schedsvc_valid_path(path) || !*path)
    {
        schedsvc_end_call(&caller);
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    }
    if (!(full_name = get_full_name(path, NULL)))
    {
        schedsvc_end_call(&caller);
        return E_OUTOFMEMORY;
    }

    /*
     * Only the owner or an administrator changes a task; check, read and write are one step. The XML to
     * patch is the record's, not the file's: the file is not trusted, and a change to it must not slip
     * into what the service runs just because somebody enabled the task.
     */
    schedsvc_lock();
    hr = schedsvc_check_owner(&caller, path);
    if (hr == S_OK) hr = schedsvc_task_get_xml(path, &xml);
    if (hr == S_OK) hr = patch_enabled(strip_file_header(xml), enabled != 0, &patched);
    if (hr == S_OK) hr = schedsvc_validate_xml(patched);
    if (hr == S_OK) hr = write_xml_utf8(full_name, OPEN_EXISTING, patched);
    if (hr == S_OK) hr = schedsvc_task_update_xml(path, patched);
    schedsvc_unlock();

    free(patched);
    free(xml);
    free(full_name);
    schedsvc_end_call(&caller);
    return hr;
}
