/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A printer of the test, and running a part of a test as a standard user
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _SPOOLERTEST_H
#define _SPOOLERTEST_H

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <wingdi.h>
#include <winspool.h>
#include <strsafe.h>

/* TRUE if this process may administer the print server */
BOOL IsAdministrator(void);

/* Adds a printer on the given port and returns its handle; NULL (with a skip) if that cannot be done */
HANDLE AddScratchPrinter(PCWSTR pwszPrinter, PCWSTR pwszPort);

/* Deletes the printer and closes the handle */
void DeleteScratchPrinter(HANDLE hPrinter);

/* Runs "winspool_apitest <test> <part> <argument>" as this user without its administrator rights and privileges */
void RunAsStandardUser(PCSTR pszTest, PCSTR pszPart, PCSTR pszArgument);

/* Runs the same with the token of this process */
void RunAsSelf(PCSTR pszTest, PCSTR pszPart, PCSTR pszArgument);

/* The part this process shall run, NULL for the test itself */
PCSTR GetTestPart(PCSTR* ppszArgument);

/* TRUE if EnumPorts lists the port */
BOOL IsPortListed(PCWSTR pwszPort);

#endif
