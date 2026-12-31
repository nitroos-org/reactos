/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_DwmCloakFrame(void);
extern void func_DwmCompositionStyle(void);
extern void func_DwmCompositionSwitch(void);
extern void func_DwmExtendFrame(void);
extern void func_DwmFlush(void);
extern void func_DwmWindowAttribute(void);
extern void func_DwmNcPolicyProperty(void);
extern void func_DwmNcRendering(void);
extern void func_DwmFrameButtons(void);
extern void func_DwmFrameStrip(void);

const struct test winetest_testlist[] =
{
    { "DwmCloakFrame", func_DwmCloakFrame },
    { "DwmCompositionStyle", func_DwmCompositionStyle },
    { "DwmCompositionSwitch", func_DwmCompositionSwitch },
    { "DwmExtendFrame", func_DwmExtendFrame },
    { "DwmFlush", func_DwmFlush },
    { "DwmWindowAttribute", func_DwmWindowAttribute },
    { "DwmNcPolicyProperty", func_DwmNcPolicyProperty },
    { "DwmNcRendering", func_DwmNcRendering },
    { "DwmFrameButtons", func_DwmFrameButtons },
    { "DwmFrameStrip", func_DwmFrameStrip },

    { 0, 0 }
};
