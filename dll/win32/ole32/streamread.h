/*
 * PROJECT:     ReactOS OLE32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     How ole32 itself reads streams
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/*
 * IStream::Read of a stream in a compound file that ends inside the stream
 * counts only what the file has. The readers inside ole32 (IStream::CopyTo
 * among them), and ReadClassStm and GetConvertStg in coml2, take the missing
 * part of the last sector as zeros. A missing whole sector ends their read
 * with an error, or with a short count when it follows whole sectors of one
 * larger read.
 *
 * Exported by ole32 for coml2.
 */
HRESULT WINAPI StgStream_ReadFilled(IStream *stream, void *buffer, ULONG size, ULONG *read);

#undef IStream_Read
#define IStream_Read(stream, buffer, size, read) StgStream_ReadFilled(stream, buffer, size, read)
