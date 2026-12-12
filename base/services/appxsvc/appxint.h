/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Helpers shared by the deployment code (not an interface of the service)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef APPXINT_H
#define APPXINT_H

/* ERROR_PROCESS_ABORTED when the env's step hook says the "crash" is here */
DWORD appx_hook(const struct appx_env *env, const char *step);
#define APPX_STEP(env, name) do { DWORD hook_ = appx_hook((env), (name)); if (hook_) return hook_; } while (0)

DWORD appx_reg_delete_tree(HKEY parent, const WCHAR *sub);
BOOL appx_valid_sid(const WCHAR *sid);
DWORD appx_store_path(const struct appx_env *env, const WCHAR *a, const WCHAR *b, const WCHAR *c, WCHAR *out, DWORD count);

/* step 3c: the package's services, firewall rules and startup tasks (extras.c) */
DWORD appx_extras_record(const struct appx_env *env, HKEY package_key, const WCHAR *full_name, const struct appxrec_package *package,
                         BOOL manifest_derived);

#endif
