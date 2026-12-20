/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The guard shared by the partition manager rows that repartition a disk
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/*
 * The signature (MBR) or disk id (GPT, first field) that every row of this directory gives the disk it makes: the
 * high 16 bits. A disk that carries one is a scratch disk of these rows.
 */
#define PARTMGR_ROW_SIGNATURE_MASK  0xFFFF0000UL
#define PARTMGR_ROW_SIGNATURE       0x0DCE0000UL

/*
 * PartmgrGetScratchDisk
 *
 * Decides whether a row may repartition a disk. TRUE (and the disk number in *Number) only when ALL of these hold:
 *  - the environment variable PARTMGR_TEST_DISK is set and is a plain decimal number (empty or anything else: no);
 *  - the disk is not the disk of the volume of the Windows directory;
 *  - the disk is not the disk of the system partition (HKLM\SYSTEM\Setup\SystemPartition: the disk that holds the
 *    boot loader), which can be another disk than the Windows one;
 *  - its current layout is empty (no disk layout, RAW, or an MBR with no partition entry) or carries a signature of
 *    these rows (PARTMGR_ROW_SIGNATURE): the positive rule. A disk with anything else on it is never touched.
 * Whatever cannot be found out counts as "no". In every "no" case the function calls skip() with the reason and
 * returns FALSE: the row must return at once without opening the disk for writing.
 */
BOOL PartmgrGetScratchDisk(PULONG Number);
