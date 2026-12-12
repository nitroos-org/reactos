/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Staging a package
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef STAGE_H
#define STAGE_H

/* The package root %ProgramFiles%\WindowsApps and its .nitro-staging, made (or brought to their protection) for SYSTEM */
DWORD appx_prepare_root(WCHAR *root, DWORD root_count, WCHAR *staging, DWORD staging_count);

/* Stages the package of an Add or Stage operation as far as the table the worker reads; see stage.c */
DWORD appx_stage_run(struct appx_operation *operation, DWORD *extended);

struct appx_env;
/* The service's env (root and staging prepared); FALSE when the root cannot be prepared */
BOOL appx_service_env(struct appx_env *env, WCHAR *root, DWORD root_count, WCHAR *staging, DWORD staging_count);

#endif
