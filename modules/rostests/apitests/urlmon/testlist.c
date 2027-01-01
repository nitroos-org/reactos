/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_CertificateAnswer(void);
extern void func_ControlInstall(void);
extern void func_HttpError(void);
extern void func_RedirectedPost(void);
extern void func_RefusedRedirect(void);
extern void func_SecureRedirect(void);
extern void func_TaskQueue(void);

const struct test winetest_testlist[] =
{
    { "CertificateAnswer", func_CertificateAnswer },
    { "ControlInstall", func_ControlInstall },
    { "HttpError", func_HttpError },
    { "RedirectedPost", func_RedirectedPost },
    { "RefusedRedirect", func_RefusedRedirect },
    { "SecureRedirect", func_SecureRedirect },
    { "TaskQueue", func_TaskQueue },
    { 0, 0 }
};
