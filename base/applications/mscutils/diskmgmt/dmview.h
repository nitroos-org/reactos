/*
 * PROJECT:     Disk Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Disk Management view, for the C code of the program
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _DMVIEW_H_
#define _DMVIEW_H_

#include "diskmgmt.h"
#include "dmviewapi.h"

/* Shows a model that was not collected from this machine (the view owns it from now on): for tests. */
VOID DmViewSetModel(HWND hView, PDM_MODEL Model);

#endif /* _DMVIEW_H_ */
