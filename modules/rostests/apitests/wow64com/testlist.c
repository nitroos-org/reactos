/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_CrossBitness(void);
extern void func_Registrations(void);

const struct test winetest_testlist[] =
{
    { "CrossBitness", func_CrossBitness },
    { "Registrations", func_Registrations },
    { 0, 0 }
};
