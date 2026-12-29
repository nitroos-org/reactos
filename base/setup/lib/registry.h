/*
 *  ReactOS kernel
 *  Copyright (C) 2003 ReactOS Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Setup Library
 * FILE:            base/setup/lib/registry.h
 * PURPOSE:         Registry creation functions
 * PROGRAMMERS:     ...
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

#pragma once

HANDLE
GetRootKeyByPredefKey(
    IN HANDLE KeyHandle,
    OUT PCWSTR* RootKeyMountPoint OPTIONAL);

HANDLE
GetRootKeyByName(
    IN PCWSTR RootKeyName,
    OUT PCWSTR* RootKeyMountPoint OPTIONAL);

BOOLEAN
ImportRegistryFile(
    IN PCWSTR SourcePath,
    IN PCWSTR FileName,
    IN PCWSTR Section,
    IN LCID LocaleId,
    IN BOOLEAN Delete);

BOOLEAN
AppendRegistryFile(
    IN PCWSTR SourcePath,
    IN PCWSTR FileName,
    IN LCID LocaleId);

BOOLEAN
ImportRegistrySection(
    IN PVOID hInf, // HINF
    IN PCWSTR Section);

/* A line that the filter says TRUE for is not added by ImportRegistryFile / ImportRegistrySection
 * (the lines that belong to components that are left out). NULL: no filter. */
typedef BOOLEAN
(NTAPI *PREGISTRY_LINE_FILTER)(
    IN PCWSTR Root,
    IN PCWSTR Key,
    IN PCWSTR Value OPTIONAL);

VOID
RegistrySetLineFilter(
    IN PREGISTRY_LINE_FILTER Filter OPTIONAL);

BOOLEAN
SetRegistryValue(
    IN PCWSTR RootName,
    IN PCWSTR KeyName,
    IN PCWSTR ValueName OPTIONAL,
    IN ULONG Type,
    IN PVOID Data,
    IN ULONG Size);

/* VerifyRegistryHives(): neither SAM nor SECURITY is there */
#define STATUS_HIVES_NO_SECURITY ((NTSTATUS)0xE0000001L)

/* Forgets what a check of an installed system left: the hives are to be made */
VOID
RegResetHiveStates(VOID);

NTSTATUS
VerifyRegistryHives(
    IN PUNICODE_STRING NtSystemRoot,
    OUT PLONG DamagedHive,
    OUT PLONG ForeignName,
    OUT PLONG BlockedHive);

/* UpdateExisting: the hives of the installed system are loaded and only what is missing in them is added
 * (by ImportRegistryFile, ImportRegistrySection and SetRegistryValue, until RegCleanupRegistry) */
NTSTATUS
RegInitializeRegistry(
    IN PUNICODE_STRING NtSystemRoot,
    IN BOOLEAN UpdateExisting);

/* How many keys and values the last update could not write; First names one, empty if none */
ULONG
RegQueryUpdateFailures(
    _Out_writes_(Length) PWSTR First,
    _In_ ULONG Length);

/* After an update whose every step succeeded and whose hives are unloaded: removes its mark */
NTSTATUS
RegEndRegistryUpdate(
    IN PUNICODE_STRING NtSystemRoot);

/* Unloads the hives. Fails when what an update added could not be written. */
NTSTATUS
RegCleanupRegistry(
    IN PUNICODE_STRING NtSystemRoot);

/* EOF */
