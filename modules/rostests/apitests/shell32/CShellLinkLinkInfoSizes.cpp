/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     IPersistStream::Load of a link whose LinkInfo sizes do not fit
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "shelltest.h"
#include "linkinfo.h"

START_TEST(CShellLinkLinkInfoSizes)
{
    static const DWORD BlockSizes[] = { 0, 1, 2, 3, 4, 27, LINKINFO_SIZE + 64, 0x100001, 0x7FFFFFFF, 0xFFFFFFFF };
    static const DWORD VolumeSizes[] = { VOLUME_SIZE + 1, 0x1000, 0x7FFFFFFF, 0xFFFFFFFF };
    static const DWORD VolumeOfss[] = { LINKINFO_SIZE - 15, LINKINFO_SIZE, 0xFFFFFFF0, 0xFFFFFFFF };
    static const DWORD FolderOfss[] = { 1, 2, 4, 7, 9, 12, 15, 17, IDLIST_SIZE, 0xFFFFFFFF };
    BYTE Link[256], Saved[1024];
    DWORD Size, SavedSize, i;
    HRESULT hr;

    CoInitialize(NULL);

    /* a special folder offset that is not where an item starts: the id list stays as it is */
    for (i = 0; i < _countof(FolderOfss); i++)
    {
        Size = BuildFolderLink(Link, FolderOfss[i]);
        hr = LoadLink(Link, Size, Saved, sizeof(Saved), &SavedSize);
        ok(hr == S_OK, "folder offset 0x%lx: hr 0x%lx\n", FolderOfss[i], hr);
        ok(SavedSize > HEADER_SIZE + IDLIST_SIZE &&
           !memcmp(Saved + HEADER_SIZE, Link + HEADER_SIZE, sizeof(WORD) + IDLIST_SIZE),
           "folder offset 0x%lx: the id list changed\n", FolderOfss[i]);
    }

    /* a block shorter than its header, or longer than the stream, is not loaded */
    for (i = 0; i < _countof(BlockSizes); i++)
    {
        Size = BuildLink(Link, BlockSizes[i], VOLUME_OFS, VOLUME_SIZE);
        hr = LoadLink(Link, Size, Saved, sizeof(Saved), &SavedSize);
        ok(FAILED(hr), "block size 0x%lx: hr 0x%lx\n", BlockSizes[i], hr);
    }

    /* a volume table that claims more than the block holds: the link loads, and no byte behind the block is used */
    for (i = 0; i < _countof(VolumeSizes); i++)
    {
        Size = BuildLink(Link, LINKINFO_SIZE, VOLUME_OFS, VolumeSizes[i]);
        hr = LoadLink(Link, Size, Saved, sizeof(Saved), &SavedSize);
        ok(hr == S_OK, "volume size 0x%lx: hr 0x%lx\n", VolumeSizes[i], hr);
        ok(FindBytes(Saved, SavedSize, "C:\\row\\file.txt"), "volume size 0x%lx: no path\n", VolumeSizes[i]);
        ok(FindBytes(Saved, SavedSize, "ROWDISK"), "volume size 0x%lx: no label\n", VolumeSizes[i]);
    }

    /* a volume table that does not lie in the block is left out */
    for (i = 0; i < _countof(VolumeOfss); i++)
    {
        Size = BuildLink(Link, LINKINFO_SIZE, VolumeOfss[i], VOLUME_SIZE);
        hr = LoadLink(Link, Size, Saved, sizeof(Saved), &SavedSize);
        ok(hr == S_OK, "volume offset 0x%lx: hr 0x%lx\n", VolumeOfss[i], hr);
        ok(!FindBytes(Saved, SavedSize, "ROWDISK"), "volume offset 0x%lx: a label\n", VolumeOfss[i]);
    }

    CoUninitialize();
}
