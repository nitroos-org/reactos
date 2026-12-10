/*
 * PROJECT:     NitroOS Hardware Abstraction Layer
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The types of the HAL for its PDB (symbols package only)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Never linked into an image. With NITRO_PDB_PUBLICS the symbols package (ninja nitro_symbols) compiles this file with
 * the definitions, include directories and options of each HAL image and with DWARF (-g); sdk/tools/pdbtypes turns that DWARF into
 * the type records of its PDB. See sdk/tools/pdbtypes/README.md.
 */

#include <hal.h>
