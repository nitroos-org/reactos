/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A link with a LinkInfo block, made in memory
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

#define HEADER_SIZE     0x4C
#define VOLUME_OFS      28                      /* behind the seven fields of the block */
#define VOLUME_SIZE     (16 + 8)                /* "ROWDISK" and its null */
#define PATH_OFS        (VOLUME_OFS + VOLUME_SIZE)
#define LINKINFO_SIZE   (PATH_OFS + 16 + 1)     /* the path, then an empty one */

static void
PutDword(BYTE *p, DWORD Value)
{
    CopyMemory(p, &Value, sizeof(Value));
}

/* A link that has nothing but a LinkInfo block, with the three sizes and offsets given; returns its length */
static DWORD
BuildLink(BYTE *Link, DWORD TotalSize, DWORD VolumeOfs, DWORD VolumeSize)
{
    BYTE *Info = Link + HEADER_SIZE;

    ZeroMemory(Link, HEADER_SIZE + LINKINFO_SIZE + sizeof(DWORD));
    PutDword(Link, HEADER_SIZE);
    CopyMemory(Link + 4, &CLSID_ShellLink, sizeof(GUID));
    PutDword(Link + 20, SLDF_HAS_LINK_INFO);

    PutDword(Info, TotalSize);
    PutDword(Info + 4, 28);                     /* header size */
    PutDword(Info + 8, 1);                      /* a local volume */
    PutDword(Info + 12, VolumeOfs);
    PutDword(Info + 16, PATH_OFS);
    PutDword(Info + 24, LINKINFO_SIZE - 1);     /* the empty final path */

    PutDword(Info + VOLUME_OFS, VolumeSize);
    PutDword(Info + VOLUME_OFS + 4, DRIVE_FIXED);
    PutDword(Info + VOLUME_OFS + 8, 0x12345678);
    PutDword(Info + VOLUME_OFS + 12, 16);       /* where the label is */
    CopyMemory(Info + VOLUME_OFS + 16, "ROWDISK", 8);
    CopyMemory(Info + PATH_OFS, "C:\\row\\file.txt", 16);

    return HEADER_SIZE + LINKINFO_SIZE + sizeof(DWORD); /* and the end of the data blocks */
}

#define IDLIST_SIZE     18                      /* two items of eight bytes and the end */

/* A link with an id list of two items and a special folder block that names an offset in the list */
static DWORD
BuildFolderLink(BYTE *Link, DWORD Offset)
{
    BYTE *p = Link + HEADER_SIZE;

    ZeroMemory(Link, HEADER_SIZE + sizeof(WORD) + IDLIST_SIZE + 5 * sizeof(DWORD));
    PutDword(Link, HEADER_SIZE);
    CopyMemory(Link + 4, &CLSID_ShellLink, sizeof(GUID));
    PutDword(Link + 20, SLDF_HAS_ID_LIST);

    p[0] = IDLIST_SIZE;
    p[2] = 8;
    CopyMemory(p + 4, "AAAAAA", 6);
    p[10] = 8;
    CopyMemory(p + 12, "BBBBBB", 6);
    p += sizeof(WORD) + IDLIST_SIZE;

    PutDword(p, 16);                            /* block size */
    PutDword(p + 4, EXP_SPECIAL_FOLDER_SIG);
    PutDword(p + 8, CSIDL_WINDOWS);
    PutDword(p + 12, Offset);

    return HEADER_SIZE + sizeof(WORD) + IDLIST_SIZE + 5 * sizeof(DWORD);
}

static BOOL
FindBytes(const BYTE *Data, DWORD Size, const char *Text)
{
    DWORD i, Length = (DWORD)strlen(Text);

    for (i = 0; i + Length <= Size; i++)
    {
        if (!memcmp(Data + i, Text, Length))
            return TRUE;
    }
    return FALSE;
}

/* Loads a link from a memory stream; when that works, saves it again into Saved */
static HRESULT
LoadLink(const BYTE *Link, DWORD Size, BYTE *Saved, DWORD SavedMax, DWORD *SavedSize)
{
    IPersistStream *Persist;
    IStream *Stream, *Out;
    LARGE_INTEGER Zero = {};
    ULONG Read = 0;
    HRESULT hr;

    *SavedSize = 0;
    hr = CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_IPersistStream, (void **)&Persist);
    if (FAILED(hr))
        return E_UNEXPECTED;
    Stream = SHCreateMemStream(Link, Size);
    hr = Persist->Load(Stream);
    Stream->Release();

    if (SUCCEEDED(hr) && SUCCEEDED(CreateStreamOnHGlobal(NULL, TRUE, &Out)))
    {
        if (SUCCEEDED(Persist->Save(Out, FALSE)))
        {
            Out->Seek(Zero, STREAM_SEEK_SET, NULL);
            Out->Read(Saved, SavedMax, &Read);
            *SavedSize = Read;
        }
        Out->Release();
    }

    Persist->Release();
    return hr;
}
