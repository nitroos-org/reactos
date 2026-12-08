/*
 * PROJECT:     FreeLoader UEFI Support
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SBAT revocation metadata of the UEFI loader
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * When the loader is started by a UEFI Secure Boot shim, the shim refuses a second stage that has no .sbat
 * section ("Verification failed: (0x1A) Security Violation"), even when its signature is trusted.
 * The section holds the SBAT metadata (https://github.com/rhboot/shim/blob/main/SBAT.md): a CSV with the SBAT
 * version line first and one line per component: name, generation, vendor name, package, version, URL.
 * Raise the generation of "nitroos.freeldr" only to make shims with a newer SBAT level refuse older loaders.
 * The firmware itself never looks at the section, so the loader behaves the same on every other boot path.
 */

#if defined(_MSC_VER) && !defined(__clang__)
#pragma section(".sbat", read)
__declspec(allocate(".sbat"))
#else
__attribute__((section(".sbat"), used))
#endif
const char UefiLoaderSbat[] =
    "sbat,1,SBAT Version,sbat,1,https://github.com/rhboot/shim/blob/main/SBAT.md\n"
    "nitroos.freeldr,1,NitroOS,freeldr,1,https://github.com/nitroos-org/reactos\n";
