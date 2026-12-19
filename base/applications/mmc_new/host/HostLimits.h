/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Limits that keep a console file or a snap-in from exhausting the host
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/* A console file is a document from anywhere; a snap-in is code that may be wrong. These bound what either can ask for. */

/* Bytes a snap-in may persist (and a console file may carry) per component data */
#define MMC_MAX_PERSIST_BYTES       (16 * 1024 * 1024)

/* The same limit in characters of the base64 text of a console file element */
#define MMC_MAX_PERSIST_CHARS       (((MMC_MAX_PERSIST_BYTES + 2) / 3) * 4)

/* Scope items in one console (static and inserted ones); the handle table cannot hold more than 0xFFFE anyway */
#define MMC_MAX_SCOPE_ITEMS         0xFFFE

/* Depth of the scope tree, and of nested nodes in a console file */
#define MMC_MAX_SCOPE_DEPTH         64

/* Longest display name that the host keeps (characters, without the terminator) */
#define MMC_MAX_NAME_CHARS          1024

/* Virtual image indexes a snap-in may use in its scope image list */
#define MMC_MAX_IMAGE_INDEX         4095

/* Nodes in a console file */
#define MMC_MAX_FILE_NODES          4096

/* Size of a console file (bytes). Snap-in data is at most MMC_MAX_PERSIST_BYTES per snap-in, in base64. */
#define MMC_MAX_FILE_BYTES          (64 * 1024 * 1024)
