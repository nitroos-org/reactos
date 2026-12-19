/*
 * PROJECT:     Disk Management snap-in
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The identifiers of the snap-in: all of them in one place, so that they are easy to change
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * These are our own GUIDs. Whether the snap-in should answer to the identifiers that Windows uses for its
 * Disk Management snap-in is a decision that waits for a measurement; changing it means changing this file only.
 */

#ifndef _DMGUIDS_H_
#define _DMGUIDS_H_

#include <guiddef.h>

/* the snap-in object (IComponentData) */
DEFINE_GUID(CLSID_DiskMgmtSnapin,
            0xAE50D7A3, 0x1691, 0x4A03, 0xA2, 0xF6, 0x6D, 0x87, 0xDF, 0xE4, 0xBB, 0x83);

/* its ISnapinAbout */
DEFINE_GUID(CLSID_DiskMgmtAbout,
            0x0314E4A2, 0x1414, 0x45ED, 0xAD, 0xD7, 0xDC, 0x81, 0xDB, 0xD4, 0x63, 0xDC);

/* the windowed control that shows the disks in the result pane */
DEFINE_GUID(CLSID_DiskMgmtControl,
            0xB2633016, 0x7E74, 0x4138, 0xA5, 0x3A, 0x4F, 0x9F, 0x7F, 0x06, 0xF0, 0x8C);

/* the type of its one scope node (what a data object answers to CCF_NODETYPE) */
DEFINE_GUID(NODETYPE_DiskMgmtRoot,
            0x04E99725, 0x5B87, 0x477A, 0xBD, 0x36, 0x81, 0xA3, 0x4E, 0x8D, 0x1A, 0x4E);

#endif /* _DMGUIDS_H_ */
