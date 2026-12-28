/*
 * PROJECT:     NitroOS hardware report
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Writes one text file that describes the machine: PCI devices, the PnP device tree with
 *              status and problem codes, CPU, memory, firmware, SMBIOS, ACPI table names, HAL and
 *              interrupt mode, disks, display. Console program, no window, no key press, ends by itself.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * It uses only what the system already shows to user mode: Configuration Manager, the registry,
 * GetSystemFirmwareTable, the disk IOCTLs and the display API. Where a call is not implemented the
 * output says so on its own line. Serial numbers, UUIDs, MAC addresses, asset tags, volume labels and
 * computer or user names are never printed.
 */

#define WIN32_NO_STATUS
#include <windows.h>
#include <winioctl.h>
#include <ntddstor.h>
#include <cfgmgr32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#define REPORT_FORMAT 1

static FILE *g_out;

static CRITICAL_SECTION g_lock;
static DWORD g_abandoned[16];
static volatile LONG g_abandonedCount;

static void P(const char *fmt, ...)
{
    va_list ap;
    LONG i, n = g_abandonedCount;
    DWORD me = GetCurrentThreadId();

    /* a section that was given up is not allowed to write any more */
    for (i = 0; i < n && i < 16; i++)
        if (g_abandoned[i] == me)
            return;
    EnterCriticalSection(&g_lock);
    va_start(ap, fmt);
    vfprintf(g_out, fmt, ap);
    va_end(ap);
    LeaveCriticalSection(&g_lock);
}

/* Printable ASCII only, the file is plain text */
static void Clean(char *s)
{
    for (; *s; s++)
    {
        if ((unsigned char)*s < 0x20 || (unsigned char)*s > 0x7E)
            *s = '?';
    }
}

static void Trim(char *s)
{
    size_t n = strlen(s);

    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = 0;
}

/* ------------------------------------------------------------------ registry helpers */

static BOOL RegStr(HKEY root, const char *key, const char *value, char *buf, DWORD size)
{
    HKEY k;
    DWORD type, len = size - 1;
    LONG r;

    buf[0] = 0;
    if (RegOpenKeyExA(root, key, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return FALSE;
    r = RegQueryValueExA(k, value, NULL, &type, (LPBYTE)buf, &len);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ && type != REG_MULTI_SZ))
    {
        buf[0] = 0;
        return FALSE;
    }
    buf[len < size ? len : size - 1] = 0;
    buf[size - 1] = 0;
    Clean(buf);
    Trim(buf);
    return TRUE;
}

static BOOL RegDword(HKEY root, const char *key, const char *value, DWORD *out)
{
    HKEY k;
    DWORD type, len = sizeof(*out);
    LONG r;

    if (RegOpenKeyExA(root, key, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return FALSE;
    r = RegQueryValueExA(k, value, NULL, &type, (LPBYTE)out, &len);
    RegCloseKey(k);
    return r == ERROR_SUCCESS && type == REG_DWORD;
}

/* ------------------------------------------------------------------ sections: system, firmware */

static void SectionSystem(void)
{
    static const char *Vals[] = { "ProductName", "DisplayVersion", "CurrentBuild", "BuildLab", "BuildLabEx", "EditionID" };
    char buf[256];
    SYSTEMTIME st;
    OSVERSIONINFOA vi;
    unsigned i;

    P("[SYSTEM]\n");
    GetSystemTime(&st);
    P("report format %d, tool built %s %s, made %04u-%02u-%02u %02u:%02u:%02u UTC\n", REPORT_FORMAT, __DATE__, __TIME__,
      st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
#ifdef _WIN64
    P("tool is 64-bit\n");
#else
    P("tool is 32-bit\n");
#endif
    for (i = 0; i < sizeof(Vals) / sizeof(Vals[0]); i++)
    {
        if (RegStr(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", Vals[i], buf, sizeof(buf)))
            P("os %s: %s\n", Vals[i], buf);
        else
            P("os %s: not set\n", Vals[i]);
    }
    memset(&vi, 0, sizeof(vi));
    vi.dwOSVersionInfoSize = sizeof(vi);
    if (GetVersionExA(&vi))
        P("os reported version: %lu.%lu build %lu\n", vi.dwMajorVersion, vi.dwMinorVersion, vi.dwBuildNumber);
    if (RegStr(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control", "SystemStartOptions", buf, sizeof(buf)))
    {
        char shown[1024], *tok;
        size_t used = 0;

        shown[0] = 0;
        for (tok = strtok(buf, " "); tok; tok = strtok(NULL, " "))
        {
            const char *name = tok + (tok[0] == '/' || tok[0] == '-' ? 1 : 0);

            /* network debugging options carry a host address, a port and a key: not printed */
            if (!_strnicmp(name, "HOSTIP", 6) || !_strnicmp(name, "PORT=", 5) || !_strnicmp(name, "KEY=", 4) ||
                !_strnicmp(name, "TARGETNAME", 10))
                continue;
            if (used + strlen(tok) + 2 < sizeof(shown))
                used += sprintf(shown + used, "%s%s", used ? " " : "", tok);
        }
        P("start options: %s\n", shown);
    }
    else
        P("start options: not set\n");
    P("\n");
}

typedef BOOL (WINAPI *PFN_GETFIRMWARETYPE)(PDWORD);
typedef UINT (WINAPI *PFN_GETSYSTEMFIRMWARETABLE)(DWORD, DWORD, PVOID, DWORD);
typedef DWORD (WINAPI *PFN_GETFWENV)(LPCSTR, LPCSTR, PVOID, DWORD);

static const char *SmbStr(const BYTE *s, const BYTE *end, UINT idx, char *out, size_t outsz)
{
    UINT i;

    out[0] = 0;
    if (idx == 0)
        return out;
    for (i = 1; ; i++)
    {
        const BYTE *e;
        size_t n;

        if (s >= end)
            return out;
        e = (const BYTE *)memchr(s, 0, (size_t)(end - s));
        if (!e)
            return out;
        if (i == idx)
        {
            n = (size_t)(e - s);
            if (n >= outsz)
                n = outsz - 1;
            memcpy(out, s, n);
            out[n] = 0;
            Clean(out);
            Trim(out);
            return out;
        }
        if (e == s)
            return out;
        s = e + 1;
    }
}

static void ParseSmbios(const BYTE *t, DWORD len)
{
    DWORD off = 0;
    char a[128], b[128], c[128], d[128];
    unsigned dimms = 0;
    ULONGLONG dimmMb = 0;

    while (off + 4 <= len)
    {
        BYTE type = t[off], hl = t[off + 1];
        const BYTE *strs, *send;
        DWORD next;

        if (hl < 4 || off + hl > len)
        {
            P("smbios: structure at %lu runs past the table, stopped\n", off);
            break;
        }
        strs = t + off + hl;
        next = off + hl;
        while (next + 1 < len && !(t[next] == 0 && t[next + 1] == 0))
            next++;
        next += 2;
        send = t + (next < len ? next : len);

        switch (type)
        {
            case 0: /* BIOS information */
                if (hl >= 9)
                {
                    P("smbios bios: vendor '%s' version '%s' date '%s'", SmbStr(strs, send, t[off + 4], a, sizeof(a)),
                      SmbStr(strs, send, t[off + 5], b, sizeof(b)), SmbStr(strs, send, t[off + 8], c, sizeof(c)));
                    if (hl >= 0x18)
                        P(" release %u.%u firmware %u.%u", t[off + 0x14], t[off + 0x15], t[off + 0x16], t[off + 0x17]);
                    P("\n");
                }
                break;
            case 1: /* System information: serial number (7), UUID (8..0x17), SKU left out */
                if (hl >= 8)
                {
                    P("smbios system: manufacturer '%s' product '%s' version '%s'",
                      SmbStr(strs, send, t[off + 4], a, sizeof(a)), SmbStr(strs, send, t[off + 5], b, sizeof(b)),
                      SmbStr(strs, send, t[off + 6], c, sizeof(c)));
                    if (hl >= 0x1B)
                        P(" family '%s'", SmbStr(strs, send, t[off + 0x1A], d, sizeof(d)));
                    P("\n");
                }
                break;
            case 2: /* Baseboard: serial number (7) and asset tag (8) left out */
                if (hl >= 8)
                    P("smbios board: manufacturer '%s' product '%s' version '%s'\n", SmbStr(strs, send, t[off + 4], a, sizeof(a)),
                      SmbStr(strs, send, t[off + 5], b, sizeof(b)), SmbStr(strs, send, t[off + 6], c, sizeof(c)));
                break;
            case 3: /* Chassis: serial number (7) and asset tag (8) left out */
                if (hl >= 9)
                    P("smbios chassis: manufacturer '%s' type %u version '%s'\n", SmbStr(strs, send, t[off + 4], a, sizeof(a)),
                      t[off + 5] & 0x7F, SmbStr(strs, send, t[off + 6], b, sizeof(b)));
                break;
            case 17: /* Memory device: serial number, asset tag and part number left out */
                if (hl >= 0x15)
                {
                    USHORT size = *(const USHORT UNALIGNED *)&t[off + 0x0C];
                    ULONGLONG mb = 0;

                    if (size == 0x7FFF && hl >= 0x20)
                        mb = *(const ULONG UNALIGNED *)&t[off + 0x1C] & 0x7FFFFFFF;
                    else if (size != 0 && size != 0xFFFF)
                        mb = (size & 0x8000) ? (size & 0x7FFF) / 1024 : size;
                    if (mb)
                    {
                        dimms++;
                        dimmMb += mb;
                    }
                    P("smbios memory device: locator '%s' size %I64u MB type %u speed %u MT/s manufacturer '%s'\n",
                      SmbStr(strs, send, t[off + 0x10], a, sizeof(a)), mb, hl >= 0x13 ? t[off + 0x12] : 0,
                      hl >= 0x17 ? *(const USHORT UNALIGNED *)&t[off + 0x15] : 0,
                      hl >= 0x18 ? SmbStr(strs, send, t[off + 0x17], b, sizeof(b)) : "");
                }
                break;
            case 127:
                off = len;
                continue;
        }
        off = next;
    }
    P("smbios memory devices with a module: %u, together %I64u MB\n", dimms, dimmMb);
}

static void SectionFirmware(void)
{
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    PFN_GETFIRMWARETYPE pType = k32 ? (PFN_GETFIRMWARETYPE)GetProcAddress(k32, "GetFirmwareType") : NULL;
    PFN_GETSYSTEMFIRMWARETABLE pTab = k32 ? (PFN_GETSYSTEMFIRMWARETABLE)GetProcAddress(k32, "GetSystemFirmwareTable") : NULL;
    PFN_GETFWENV pEnv = k32 ? (PFN_GETFWENV)GetProcAddress(k32, "GetFirmwareEnvironmentVariableA") : NULL;
    char buf[128];

    P("[FIRMWARE]\n");
    if (pType)
    {
        DWORD ft = 0;

        if (pType(&ft))
            P("firmware type (GetFirmwareType): %lu = %s\n", ft, ft == 1 ? "legacy BIOS" : ft == 2 ? "UEFI" : "unknown");
        else
            P("firmware type (GetFirmwareType): call failed, error %lu\n", GetLastError());
    }
    else
        P("firmware type (GetFirmwareType): not implemented by kernel32\n");
    if (pEnv)
    {
        /* A legacy BIOS answers ERROR_INVALID_FUNCTION to a read of an EFI variable (the documented probe) */
        SetLastError(0);
        pEnv("", "{00000000-0000-0000-0000-000000000000}", NULL, 0);
        P("firmware type probe (EFI variable read): last error %lu (1 = legacy BIOS)\n", GetLastError());
    }
    else
        P("firmware type probe (EFI variable read): not implemented by kernel32\n");
    if (RegStr(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System", "SystemBiosDate", buf, sizeof(buf)))
        P("registry system BIOS date: %s\n", buf);
    if (RegStr(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System", "Identifier", buf, sizeof(buf)))
        P("registry system identifier: %s\n", buf);

    if (!pTab)
        P("smbios: GetSystemFirmwareTable not implemented by kernel32\n");
    else
    {
        UINT size = pTab('RSMB', 0, NULL, 0);

        if (size == 0)
            P("smbios: GetSystemFirmwareTable RSMB returned nothing, error %lu\n", GetLastError());
        else
        {
            BYTE *raw = (BYTE *)malloc(size);

            if (raw && pTab('RSMB', 0, raw, size) == size && size >= 8)
            {
                DWORD tl = *(DWORD UNALIGNED *)&raw[4];

                P("smbios version %u.%u, dmi revision %u, table length %lu\n", raw[1], raw[2], raw[3], tl);
                if (tl > size - 8)
                    tl = size - 8;
                ParseSmbios(raw + 8, tl);
            }
            else
                P("smbios: GetSystemFirmwareTable RSMB failed to read, error %lu\n", GetLastError());
            free(raw);
        }
    }
    P("\n");
}

/* ------------------------------------------------------------------ cpu, memory, acpi, hal */

static void SectionCpu(void)
{
    SYSTEM_INFO si;
    char key[128], buf[256];
    unsigned i;

    P("[CPU]\n");
    GetSystemInfo(&si);
    P("logical processors: %lu, active mask 0x%lX, architecture %u level %u revision 0x%04X\n", si.dwNumberOfProcessors,
      (unsigned long)si.dwActiveProcessorMask, si.wProcessorArchitecture, si.wProcessorLevel, si.wProcessorRevision);
    for (i = 0; i < 256; i++)
    {
        DWORD v;

        sprintf(key, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\%u", i);
        if (!RegStr(HKEY_LOCAL_MACHINE, key, "Identifier", buf, sizeof(buf)))
            break;
        P("cpu %u: identifier '%s'", i, buf);
        if (RegStr(HKEY_LOCAL_MACHINE, key, "VendorIdentifier", buf, sizeof(buf)))
            P(" vendor '%s'", buf);
        if (RegStr(HKEY_LOCAL_MACHINE, key, "ProcessorNameString", buf, sizeof(buf)))
            P(" brand '%s'", buf);
        if (RegDword(HKEY_LOCAL_MACHINE, key, "~MHz", &v))
            P(" %lu MHz", v);
        if (RegDword(HKEY_LOCAL_MACHINE, key, "FeatureSet", &v))
            P(" featureset 0x%08lX", v);
        P("\n");
    }
    P("\n");
}

static void SectionMemory(void)
{
    MEMORYSTATUSEX ms;

    P("[MEMORY]\n");
    memset(&ms, 0, sizeof(ms));
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms))
        P("physical memory: %I64u bytes (%I64u MB), available %I64u MB\n", ms.ullTotalPhys, ms.ullTotalPhys >> 20,
          ms.ullAvailPhys >> 20);
    else
        P("physical memory: GlobalMemoryStatusEx failed, error %lu\n", GetLastError());
    P("\n");
}

static void SectionAcpi(void)
{
    static const char *Names[] = { "DSDT", "FACS", "FADT", "RSDT", "XSDT", "SSDT", "APIC", "MCFG", "HPET", "DMAR", "FACP", "BGRT", "MSDM", "TPM2" };
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    PFN_GETSYSTEMFIRMWARETABLE pTab = k32 ? (PFN_GETSYSTEMFIRMWARETABLE)GetProcAddress(k32, "GetSystemFirmwareTable") : NULL;
    HKEY hAcpi;
    unsigned i, count = 0;
    UINT n;

    P("[ACPI TABLES]\n");
    P("names only: signature, OEM id, OEM table id, revision (no table contents). Source: HKLM\\HARDWARE\\ACPI as the system registered it.\n");
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\ACPI", 0, KEY_READ, &hAcpi) != ERROR_SUCCESS)
        P("registry HARDWARE\\ACPI: not present\n");
    else
    {
        char sig[64];
        DWORD si;

        for (si = 0; RegEnumKeyA(hAcpi, si, sig, sizeof(sig)) == ERROR_SUCCESS; si++)
        {
            HKEY hSig;
            char oem[64];
            DWORD oi;

            if (RegOpenKeyExA(hAcpi, sig, 0, KEY_READ, &hSig) != ERROR_SUCCESS)
                continue;
            for (oi = 0; RegEnumKeyA(hSig, oi, oem, sizeof(oem)) == ERROR_SUCCESS; oi++)
            {
                HKEY hOem;
                char tid[64];
                DWORD ti;

                if (RegOpenKeyExA(hSig, oem, 0, KEY_READ, &hOem) != ERROR_SUCCESS)
                    continue;
                for (ti = 0; RegEnumKeyA(hOem, ti, tid, sizeof(tid)) == ERROR_SUCCESS; ti++)
                {
                    HKEY hT;
                    char rev[64];
                    DWORD ri;

                    if (RegOpenKeyExA(hOem, tid, 0, KEY_READ, &hT) != ERROR_SUCCESS)
                        continue;
                    for (ri = 0; RegEnumKeyA(hT, ri, rev, sizeof(rev)) == ERROR_SUCCESS; ri++)
                    {
                        char s1[64], s2[64], s3[64], s4[64];

                        strcpy(s1, sig); strcpy(s2, oem); strcpy(s3, tid); strcpy(s4, rev);
                        Clean(s1); Clean(s2); Clean(s3); Clean(s4);
                        P("acpi table %s: oem id '%s' table id '%s' revision %s\n", s1, s2, s3, s4);
                        count++;
                    }
                    RegCloseKey(hT);
                }
                RegCloseKey(hOem);
            }
            RegCloseKey(hSig);
        }
        RegCloseKey(hAcpi);
        P("registry lists %u ACPI tables\n", count);
    }
    if (!pTab)
        P("GetSystemFirmwareTable not implemented by kernel32: no ACPI provider\n");
    else
    {
        n = pTab('ACPI', 0, NULL, 0);
        if (n == 0)
            P("GetSystemFirmwareTable ACPI table list: not available (error %lu)\n", GetLastError());
        else
        {
            DWORD *sigs = (DWORD *)malloc(n);

            if (sigs && pTab('ACPI', 0, sigs, n) == n)
            {
                P("GetSystemFirmwareTable ACPI table list (%u tables):", n / 4);
                for (i = 0; i < n / 4; i++)
                {
                    char s[5];

                    memcpy(s, &sigs[i], 4);
                    s[4] = 0;
                    Clean(s);
                    P(" %s", s);
                }
                P("\n");
            }
            free(sigs);
        }
    }
    (void)Names;
    P("\n");
}

static void SectionHal(const char *rootHalIds)
{
    HKEY h;
    char name[128];

    P("[HAL AND INTERRUPT MODE]\n");
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\RESOURCEMAP\\Hardware Abstraction Layer", 0, KEY_READ, &h) == ERROR_SUCCESS)
    {
        DWORD i;

        for (i = 0; RegEnumKeyA(h, i, name, sizeof(name)) == ERROR_SUCCESS; i++)
        {
            Clean(name);
            P("hal: %s\n", name);
        }
        RegCloseKey(h);
    }
    else
        P("hal: HARDWARE\\RESOURCEMAP\\Hardware Abstraction Layer not present\n");
    if (rootHalIds && rootHalIds[0])
    {
        char low[128];
        size_t i;

        P("hal device node hardware id: %s\n", rootHalIds);
        for (i = 0; rootHalIds[i] && i < sizeof(low) - 1; i++)
            low[i] = (char)((rootHalIds[i] >= 'A' && rootHalIds[i] <= 'Z') ? rootHalIds[i] + 32 : rootHalIds[i]);
        low[i] = 0;
        if (strstr(low, "apic"))
            P("interrupt mode: APIC (from the hal device id)\n");
        else if (strstr(low, "pic"))
            P("interrupt mode: PIC, 8259 (from the hal device id)\n");
        else
            P("interrupt mode: not told by the hal device id\n");
        P("hal processors: %s\n", strstr(low, "_mp") ? "multiprocessor" : strstr(low, "_up") ? "uniprocessor" : "unknown");
    }
    else
        P("interrupt mode: no hal device node found in the device tree\n");
    P("\n");
}

/* ------------------------------------------------------------------ device tree */

static const char *ProblemName(ULONG p)
{
    static const char *N[] = {
        "none", "NOT_CONFIGURED", "DEVLOADER_FAILED", "OUT_OF_MEMORY", "ENTRY_IS_WRONG_TYPE", "LACKED_ARBITRATOR",
        "BOOT_CONFIG_CONFLICT", "FAILED_FILTER", "DEVLOADER_NOT_FOUND", "INVALID_DATA", "FAILED_START", "LIAR",
        "NORMAL_CONFLICT", "NOT_VERIFIED", "NEED_RESTART", "REENUMERATION", "PARTIAL_LOG_CONF", "UNKNOWN_RESOURCE",
        "REINSTALL", "REGISTRY", "VXDLDR", "WILL_BE_REMOVED", "DISABLED", "DEVLOADER_NOT_READY", "DEVICE_NOT_THERE",
        "MOVED", "TOO_EARLY", "NO_VALID_LOG_CONF", "FAILED_INSTALL", "HARDWARE_DISABLED", "CANT_SHARE_IRQ",
        "FAILED_ADD", "DISABLED_SERVICE", "TRANSLATION_FAILED", "NO_SOFTCONFIG", "BIOS_TABLE", "IRQ_TRANSLATION_FAILED",
        "FAILED_DRIVER_ENTRY", "DRIVER_FAILED_PRIOR_UNLOAD", "DRIVER_FAILED_LOAD", "DRIVER_SERVICE_KEY_INVALID",
        "LEGACY_SERVICE_NO_DEVICES", "DUPLICATE_DEVICE", "FAILED_POST_START", "HALTED", "PHANTOM", "SYSTEM_SHUTDOWN",
        "HELD_FOR_EJECT", "DRIVER_BLOCKED", "REGISTRY_TOO_LARGE", "SETPROPERTIES_FAILED", "WAITING_ON_DEPENDENCY",
        "UNSIGNED_DRIVER"
    };

    return p < sizeof(N) / sizeof(N[0]) ? N[p] : "UNKNOWN";
}

typedef struct _NODE
{
    DEVINST inst;
    int depth;
    char id[200];           /* device id without the instance part */
    char desc[128];
    char cls[64];
    char svc[64];
    char loc[128];
    char hw[512];           /* hardware ids, joined with ' ' */
    char compat[512];
    ULONG status, problem;
    BOOL hasStatus;
    ULONG bus, addr;
    BOOL hasBus, hasAddr;
    BOOL isPci;
} NODE;

static NODE *g_nodes;
static unsigned g_nodeCount, g_nodeMax;
static volatile LONG g_walkOk;
static volatile LONG g_rootAttempts;
static volatile DWORD g_rootWaitMs, g_rootFirstCr;

static void StripInstance(char *id)
{
    char *p = strrchr(id, '\\');

    if (p)
        *p = 0;
}

static BOOL DevProp(DEVINST inst, ULONG prop, char *buf, ULONG size, BOOL multi)
{
    ULONG type = 0, len = size - 1;
    CONFIGRET cr;

    buf[0] = 0;
    if (multi)
    {
        /* The ANSI call hands back only the first string of a multi-string value: read it wide, join with spaces */
        WCHAR w[1024];
        ULONG wl = sizeof(w) - 2;
        const WCHAR *s = w;
        char *o = buf;

        memset(w, 0, sizeof(w));
        if (CM_Get_DevNode_Registry_PropertyW(inst, prop, &type, w, &wl, 0) != CR_SUCCESS)
            return FALSE;
        while (*s)
        {
            while (*s)
            {
                WCHAR c = *s++;

                if (o < buf + size - 2)
                    *o++ = (c >= 0x20 && c <= 0x7E) ? (char)c : '?';
            }
            s++;
            if (*s && o < buf + size - 2)
                *o++ = ' ';
        }
        *o = 0;
        Trim(buf);
        return TRUE;
    }
    cr = CM_Get_DevNode_Registry_PropertyA(inst, prop, &type, buf, &len, 0);
    if (cr != CR_SUCCESS)
    {
        buf[0] = 0;
        return FALSE;
    }
    buf[len < size ? len : size - 1] = 0;
    buf[size - 1] = 0;
    if (multi)
    {
        /* REG_MULTI_SZ: join the strings with a space */
        char tmp[1024];
        char *s = buf, *o = tmp;
        size_t room = sizeof(tmp) - 1;

        while (*s && room > 1)
        {
            size_t n = strlen(s);

            if (n + 1 >= room)
                break;
            memcpy(o, s, n);
            o += n;
            *o++ = ' ';
            room -= n + 1;
            s += n + 1;
        }
        if (o > tmp)
            o--;
        *o = 0;
        strncpy(buf, tmp, size - 1);
        buf[size - 1] = 0;
    }
    Clean(buf);
    Trim(buf);
    return TRUE;
}

static void AddNode(DEVINST inst, int depth)
{
    NODE *n;
    char id[400];
    ULONG v;

    if (g_nodeCount == g_nodeMax)
    {
        unsigned nm = g_nodeMax ? g_nodeMax * 2 : 256;
        NODE *p = (NODE *)realloc(g_nodes, nm * sizeof(NODE));

        if (!p)
            return;
        g_nodes = p;
        g_nodeMax = nm;
    }
    n = &g_nodes[g_nodeCount++];
    memset(n, 0, sizeof(*n));
    n->inst = inst;
    n->depth = depth;
    if (CM_Get_Device_IDA(inst, id, sizeof(id), 0) == CR_SUCCESS)
    {
        Clean(id);
        StripInstance(id);       /* the instance part can be a serial number: never kept */
        strncpy(n->id, id, sizeof(n->id) - 1);
    }
    else
        strcpy(n->id, "(no device id)");
    DevProp(inst, CM_DRP_DEVICEDESC, n->desc, sizeof(n->desc), FALSE);
    if (DevProp(inst, CM_DRP_FRIENDLYNAME, id, sizeof(n->desc), FALSE) && id[0])
        strncpy(n->desc, id, sizeof(n->desc) - 1);
    DevProp(inst, CM_DRP_CLASS, n->cls, sizeof(n->cls), FALSE);
    DevProp(inst, CM_DRP_SERVICE, n->svc, sizeof(n->svc), FALSE);
    DevProp(inst, CM_DRP_LOCATION_INFORMATION, n->loc, sizeof(n->loc), FALSE);
    DevProp(inst, CM_DRP_HARDWAREID, n->hw, sizeof(n->hw), TRUE);
    DevProp(inst, CM_DRP_COMPATIBLEIDS, n->compat, sizeof(n->compat), TRUE);
    n->hasStatus = (CM_Get_DevNode_Status(&n->status, &n->problem, inst, 0) == CR_SUCCESS);
    {
        ULONG len = sizeof(v), type;

        if (CM_Get_DevNode_Registry_PropertyA(inst, CM_DRP_BUSNUMBER, &type, &v, &len, 0) == CR_SUCCESS)
        {
            n->bus = v;
            n->hasBus = TRUE;
        }
        len = sizeof(v);
        if (CM_Get_DevNode_Registry_PropertyA(inst, CM_DRP_ADDRESS, &type, &v, &len, 0) == CR_SUCCESS)
        {
            n->addr = v;
            n->hasAddr = TRUE;
        }
    }
    {
        unsigned b, d, f;

        /* the location text is the most reliable source of bus, device and function here */
        if (sscanf(n->loc, "PCI-Bus %u, Device %u, Function %u", &b, &d, &f) == 3)
        {
            n->bus = b;
            n->addr = (d << 16) | f;
            n->hasBus = n->hasAddr = TRUE;
        }
    }
    n->isPci = (_strnicmp(n->id, "PCI\\VEN_", 8) == 0);
}

static void Walk(DEVINST inst, int depth)
{
    DEVINST child;

    AddNode(inst, depth);
    if (CM_Get_Child(&child, inst, 0) == CR_SUCCESS)
    {
        for (;;)
        {
            DEVINST next;

            Walk(child, depth + 1);
            if (CM_Get_Sibling(&next, child, 0) != CR_SUCCESS)
                break;
            child = next;
        }
    }
}

static void PrintResources(DEVINST inst, const char *prefix)
{
    LOG_CONF lc;
    RES_DES rd, nrd;
    RESOURCEID rid;
    CONFIGRET cr;
    int any = 0;

    cr = CM_Get_First_Log_Conf(&lc, inst, ALLOC_LOG_CONF);
    if (cr == CR_NO_MORE_LOG_CONF)
        return;
    if (cr != CR_SUCCESS)
    {
        P("%sresources: not available (CM_Get_First_Log_Conf error %lu)\n", prefix, (unsigned long)cr);
        return;
    }
    rd = (RES_DES)lc;
    rid = ResType_All;
    for (;;)
    {
        ULONG sz = 0;
        BYTE *data;

        cr = CM_Get_Next_Res_Des(&nrd, rd, ResType_All, &rid, 0);
        if (any)
            CM_Free_Res_Des_Handle(rd);
        if (cr != CR_SUCCESS)
        {
            if (cr != CR_NO_MORE_RES_DES && cr != CR_NO_MORE_LOG_CONF && cr != CR_NO_SUCH_VALUE)
                P("%sresources: CM_Get_Next_Res_Des error %lu\n", prefix, (unsigned long)cr);
            break;
        }
        any = 1;
        rd = nrd;
        if (CM_Get_Res_Des_Data_Size(&sz, rd, 0) != CR_SUCCESS || sz == 0)
        {
            P("%sresource type %lu: size not available\n", prefix, (unsigned long)rid);
            continue;
        }
        data = (BYTE *)malloc(sz);
        if (!data)
            continue;
        if (CM_Get_Res_Des_Data(rd, data, sz, 0) != CR_SUCCESS)
        {
            P("%sresource type %lu: data not available\n", prefix, (unsigned long)rid);
            free(data);
            continue;
        }
        switch (rid)
        {
            case ResType_Mem:
                P("%smemory 0x%I64X-0x%I64X\n", prefix, ((MEM_RESOURCE *)data)->MEM_Header.MD_Alloc_Base,
                  ((MEM_RESOURCE *)data)->MEM_Header.MD_Alloc_End);
                break;
            case ResType_IO:
                P("%sio 0x%I64X-0x%I64X\n", prefix, ((IO_RESOURCE *)data)->IO_Header.IOD_Alloc_Base,
                  ((IO_RESOURCE *)data)->IO_Header.IOD_Alloc_End);
                break;
            case ResType_IRQ:
                P("%sirq %lu\n", prefix, (unsigned long)((IRQ_RESOURCE *)data)->IRQ_Header.IRQD_Alloc_Num);
                break;
            case ResType_DMA:
                P("%sdma channel %lu\n", prefix, (unsigned long)((DMA_RESOURCE *)data)->DMA_Header.DD_Alloc_Chan);
                break;
            default:
                P("%sresource type 0x%lX (not decoded)\n", prefix, (unsigned long)rid);
                break;
        }
        free(data);
    }
    CM_Free_Log_Conf_Handle(lc);

}

static int ParseCC(const NODE *n, unsigned *cc, unsigned *ss, unsigned *pp)
{
    const char *s[2];
    int i;

    s[0] = n->hw;
    s[1] = n->compat;
    for (i = 0; i < 2; i++)
    {
        const char *p = s[i];

        while ((p = strstr(p, "CC_")) != NULL)
        {
            unsigned v;
            char hex[7];
            int k;

            p += 3;
            for (k = 0; k < 6 && ((p[k] >= '0' && p[k] <= '9') || (p[k] >= 'A' && p[k] <= 'F') || (p[k] >= 'a' && p[k] <= 'f')); k++)
                hex[k] = p[k];
            hex[k] = 0;
            if (k == 6)
            {
                v = strtoul(hex, NULL, 16);
                *cc = v >> 16;
                *ss = (v >> 8) & 0xFF;
                *pp = v & 0xFF;
                return 6;
            }
            if (k == 4)
            {
                v = strtoul(hex, NULL, 16);
                *cc = v >> 8;
                *ss = v & 0xFF;
                *pp = 0;
                return 4;
            }
        }
    }
    return 0;
}

static unsigned HexAfter(const char *s, const char *tag, unsigned digits, int *found)
{
    const char *p = strstr(s, tag);
    char hex[9];
    unsigned k;

    *found = 0;
    if (!p)
        return 0;
    p += strlen(tag);
    for (k = 0; k < digits && k < 8 && ((p[k] >= '0' && p[k] <= '9') || (p[k] >= 'A' && p[k] <= 'F') || (p[k] >= 'a' && p[k] <= 'f')); k++)
        hex[k] = p[k];
    hex[k] = 0;
    if (k == 0)
        return 0;
    *found = 1;
    return strtoul(hex, NULL, 16);
}

static int CmpPci(const void *a, const void *b)
{
    const NODE *x = *(NODE * const *)a, *y = *(NODE * const *)b;
    ULONG kx = (x->bus << 16) | (((x->addr >> 16) & 0xFF) << 8) | (x->addr & 0xFF);
    ULONG ky = (y->bus << 16) | (((y->addr >> 16) & 0xFF) << 8) | (y->addr & 0xFF);

    return kx < ky ? -1 : kx > ky;
}

static void SectionPci(void)
{
    NODE **list;
    unsigned i, count = 0;

    P("[PCI DEVICES]\n");
    P("One block per PCI device the PnP manager has a node for. Vendor, device, subsystem and revision come from the hardware id,\n");
    P("class, subclass and programming interface from the PCI class code in the ids; bus, device, function from the node.\n");
    P("Interrupt line, interrupt pin, raw BARs and the capability list (MSI, MSI-X, power management) are in PCI configuration space,\n");
    P("which user mode cannot read on this system: they are not in this report. Resources per device, where the Configuration Manager reports them, follow each device; the system-wide list is in [ASSIGNED RESOURCES].\n");
    list = (NODE **)malloc(sizeof(NODE *) * (g_nodeCount ? g_nodeCount : 1));
    if (!list)
        return;
    for (i = 0; i < g_nodeCount; i++)
        if (g_nodes[i].isPci)
            list[count++] = &g_nodes[i];
    qsort(list, count, sizeof(NODE *), CmpPci);
    for (i = 0; i < count; i++)
    {
        NODE *n = list[i];
        int f1, f2, f3, f4;
        unsigned ven = HexAfter(n->id, "VEN_", 4, &f1), dev = HexAfter(n->id, "DEV_", 4, &f2);
        unsigned sub = HexAfter(n->id, "SUBSYS_", 8, &f3), rev = HexAfter(n->id, "REV_", 2, &f4);
        unsigned cc, ss, pp;
        int ccdig = ParseCC(n, &cc, &ss, &pp);

        P("pci %02lX:%02lX.%lu  %04X:%04X", n->hasBus ? n->bus : 0, n->hasAddr ? (n->addr >> 16) & 0xFF : 0,
          n->hasAddr ? n->addr & 0xFF : 0, f1 ? ven : 0, f2 ? dev : 0);
        if (!n->hasBus || !n->hasAddr)
            P("  (bus/device/function not reported)");
        if (ccdig == 6)
            P("  class %02X subclass %02X prog-if %02X", cc, ss, pp);
        else if (ccdig == 4)
            P("  class %02X subclass %02X prog-if not in the id", cc, ss);
        else
            P("  class not in the ids");
        if (f4)
            P("  rev %02X", rev);
        if (f3)
            P("  subsystem %04X:%04X", sub & 0xFFFF, sub >> 16);   /* SUBSYS_ is subsystem-device then subsystem-vendor */
        P("\n");
        P("    driver/service: %s", n->svc[0] ? n->svc : "none");
        if (n->hasStatus)
        {
            P("  status 0x%08lX", n->status);
            if (n->problem)
                P("  PROBLEM %lu %s", n->problem, ProblemName(n->problem));
            else
                P("  no problem");
        }
        P("\n    desc: %s%s%s\n", n->desc[0] ? n->desc : "(none)", n->loc[0] ? "  location: " : "", n->loc);
        P("    ids: %s\n", n->hw);
        PrintResources(n->inst, "    ");
    }
    if (count == 0)
        P("no PCI node in the device tree\n");
    free(list);
    P("\n");
}

static void SectionTree(void)
{
    unsigned i, problems = 0;

    P("[PNP DEVICE TREE]\n");
    if (g_rootAttempts)
        P("the device tree root was located after %lu failed attempts in %lu ms, the first with Configuration Manager error 0x%lX\n",
          (unsigned long)g_rootAttempts, (unsigned long)g_rootWaitMs, (unsigned long)g_rootFirstCr);
    P("device id (without the instance part), description, class, service, status flags and problem code. Hardware ids follow each node.\n");
    for (i = 0; i < g_nodeCount; i++)
        if (g_nodes[i].hasStatus && g_nodes[i].problem)
            problems++;
    P("nodes: %u, nodes with a problem code: %u\n", g_nodeCount, problems);
    if (problems)
    {
        P("-- nodes with a problem --\n");
        for (i = 0; i < g_nodeCount; i++)
            if (g_nodes[i].hasStatus && g_nodes[i].problem)
                P("PROBLEM %lu %s: %s  service '%s'  desc '%s'\n", g_nodes[i].problem, ProblemName(g_nodes[i].problem),
                  g_nodes[i].id, g_nodes[i].svc, g_nodes[i].desc);
        P("-- all nodes --\n");
    }
    for (i = 0; i < g_nodeCount; i++)
    {
        NODE *n = &g_nodes[i];
        int d;

        for (d = 0; d < n->depth && d < 20; d++)
            P("  ");
        P("%s%s", (n->hasStatus && n->problem) ? "!! " : "", n->id);
        P("  [%s]  class '%s'  service '%s'", n->desc[0] ? n->desc : "no description", n->cls, n->svc[0] ? n->svc : "none");
        if (n->hasStatus)
        {
            P("  status 0x%08lX", n->status);
            P("%s%s", (n->status & DN_STARTED) ? " started" : " not-started", (n->status & DN_DRIVER_LOADED) ? " driver-loaded" : "");
            if (n->problem)
                P("  PROBLEM %lu %s", n->problem, ProblemName(n->problem));
        }
        else
            P("  status not available");
        P("\n");
        if (n->hw[0])
        {
            for (d = 0; d < n->depth && d < 20; d++)
                P("  ");
            P("    hwid: %s\n", n->hw);
        }
        if (n->loc[0])
        {
            for (d = 0; d < n->depth && d < 20; d++)
                P("  ");
            P("    location: %s\n", n->loc);
        }
    }
    P("\n");
}


static void DumpResList(const char *name, const BYTE *d, DWORD len)
{
    DWORD off = 0, nf, i;

    if (len < 4)
        return;
    nf = *(const DWORD UNALIGNED *)d;
    off = 4;
    for (i = 0; i < nf; i++)
    {
        DWORD it, bus, cnt, j;

        if (off + 16 > len)
            return;
        it = *(const DWORD UNALIGNED *)(d + off);
        bus = *(const DWORD UNALIGNED *)(d + off + 4);
        cnt = *(const DWORD UNALIGNED *)(d + off + 12);
        off += 16;
        P("%s: interface type %lu bus %lu, %lu descriptors\n", name, it, bus, cnt);
        for (j = 0; j < cnt; j++)
        {
            const BYTE *p;
            unsigned type;

            if (off + 20 > len)
                return;
            p = d + off;
            type = p[0];
            off += 20;
            switch (type)
            {
                case 1:
                    P("    port 0x%I64X length 0x%lX\n", *(const ULONGLONG UNALIGNED *)(p + 4), *(const DWORD UNALIGNED *)(p + 12));
                    break;
                case 2:
                    P("    interrupt vector %lu level %lu\n", *(const DWORD UNALIGNED *)(p + 8), *(const DWORD UNALIGNED *)(p + 4));
                    break;
                case 3:
                case 7:
                    P("    memory 0x%I64X length 0x%lX\n", *(const ULONGLONG UNALIGNED *)(p + 4), *(const DWORD UNALIGNED *)(p + 12));
                    break;
                case 4:
                    P("    dma channel %lu port %lu\n", *(const DWORD UNALIGNED *)(p + 4), *(const DWORD UNALIGNED *)(p + 8));
                    break;
                case 5:
                {
                    DWORD dsz = *(const DWORD UNALIGNED *)(p + 4);   /* device specific data: skipped */

                    P("    device specific data (not decoded)\n");
                    if (dsz > len - off)
                        return;
                    off += dsz;
                }
                    break;
                case 6:
                    P("    bus number %lu length %lu\n", *(const DWORD UNALIGNED *)(p + 4), *(const DWORD UNALIGNED *)(p + 12));
                    break;
                default:
                    P("    resource type %u (not decoded)\n", type);
                    break;
            }
        }
    }
}

static void SectionAssigned(void)
{
    HKEY h;
    DWORD i, count = 0;

    P("[ASSIGNED RESOURCES]\n");
    P("Raw resource lists the PnP manager recorded, one per device object (the name is a kernel object name, not a device id):\n");
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\RESOURCEMAP\\PnP Manager\\PnpManager", 0, KEY_READ, &h) != ERROR_SUCCESS)
        P("HARDWARE\\RESOURCEMAP\\PnP Manager\\PnpManager not present\n");
    else
    {
        for (i = 0;; i++)
        {
            char name[200];
            DWORD nl = sizeof(name), vl = 0, type;
            BYTE *data;

            if (RegEnumValueA(h, i, name, &nl, NULL, &type, NULL, &vl) != ERROR_SUCCESS)
                break;
            nl = strlen(name);
            if (nl < 4 || strcmp(name + nl - 4, ".Raw") != 0 || type != REG_RESOURCE_LIST || vl < 4)
                continue;
            data = (BYTE *)malloc(vl);
            if (!data)
                continue;
            nl = sizeof(name);
            if (RegEnumValueA(h, i, name, &nl, NULL, &type, data, &vl) == ERROR_SUCCESS)
            {
                Clean(name);
                DumpResList(name, data, vl);
                count++;
            }
            free(data);
        }
        RegCloseKey(h);
        P("lists: %lu\n", count);
    }
    P("\n");
}

/* ------------------------------------------------------------------ storage, display */

/* Copies a string of a storage descriptor only from inside the bytes the driver returned. */
static void CopyDesc(char *dst, size_t dstsz, const BYTE *buf, DWORD ret, DWORD off)
{
    size_t n;

    dst[0] = 0;
    if (!off || off >= ret)
        return;
    n = ret - off;
    if (n > dstsz - 1)
        n = dstsz - 1;
    strncpy(dst, (const char *)buf + off, n);
    dst[n] = 0;
}

static void SectionStorage(void)
{
    unsigned i;
    int found = 0;

    P("[STORAGE]\n");
    P("controllers (PnP classes SCSIAdapter, hdc, NVMe, USB host controllers are in the tree above):\n");
    for (i = 0; g_walkOk && i < g_nodeCount; i++)
    {
        NODE *n = &g_nodes[i];

        if (!_stricmp(n->cls, "SCSIAdapter") || !_stricmp(n->cls, "hdc") || !_stricmp(n->cls, "NVMe"))
        {
            P("controller: %s  [%s]  service '%s'%s%s\n", n->id, n->desc, n->svc[0] ? n->svc : "none",
              (n->hasStatus && n->problem) ? "  PROBLEM " : "", (n->hasStatus && n->problem) ? ProblemName(n->problem) : "");
            found = 1;
        }
    }
    if (!g_walkOk)
        P("not available: the device tree could not be read completely\n");
    else if (!found)
        P("none found by class\n");
    P("disks (model strings only; serial number and disk signature are not read):\n");
    found = 0;
    for (i = 0; i < 32; i++)
    {
        char path[40];
        HANDLE h;
        STORAGE_PROPERTY_QUERY q;
        BYTE buf[1024];
        DWORD ret = 0;
        GET_LENGTH_INFORMATION li;

        sprintf(path, "\\\\.\\PhysicalDrive%u", i);
        h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE)
            h = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        found = 1;
        P("disk %u:", i);
        memset(&q, 0, sizeof(q));
        q.PropertyId = StorageDeviceProperty;
        q.QueryType = PropertyStandardQuery;
        memset(buf, 0, sizeof(buf));
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), buf, sizeof(buf), &ret, NULL))
        {
            STORAGE_DEVICE_DESCRIPTOR *d = (STORAGE_DEVICE_DESCRIPTOR *)buf;
            char v[64] = "", p[64] = "", r[32] = "";

            if (ret < sizeof(STORAGE_DEVICE_DESCRIPTOR))
                P(" storage property answer too short (%lu bytes)", ret);
            else
            {
                CopyDesc(v, sizeof(v), buf, ret, d->VendorIdOffset);
                CopyDesc(p, sizeof(p), buf, ret, d->ProductIdOffset);
                CopyDesc(r, sizeof(r), buf, ret, d->ProductRevisionOffset);
                Clean(v); Clean(p); Clean(r);
                Trim(v); Trim(p); Trim(r);
                P(" vendor '%s' product '%s' revision '%s' bus type %u removable %u", v, p, r, (unsigned)d->BusType,
                  (unsigned)d->RemovableMedia);
            }
        }
        else
            P(" storage property query not available (error %lu)", GetLastError());
        if (DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &li, sizeof(li), &ret, NULL))
            P(" size %I64u bytes (%I64u MB)", (ULONGLONG)li.Length.QuadPart, (ULONGLONG)li.Length.QuadPart >> 20);
        else
            P(" size not available (error %lu)", GetLastError());
        P("\n");
        CloseHandle(h);
    }
    if (!found)
        P("no PhysicalDrive could be opened\n");
    P("\n");
}

typedef struct _DDEV
{
    DWORD cb;
    CHAR DeviceName[32];
    CHAR DeviceString[128];
    DWORD StateFlags;
    CHAR DeviceID[128];
    CHAR DeviceKey[128];
} DDEV;

typedef BOOL (WINAPI *PFN_ENUMDD)(LPCSTR, DWORD, DDEV *, DWORD);
typedef BOOL (WINAPI *PFN_ENUMDS)(LPCSTR, DWORD, DEVMODEA *);

static void SectionDisplay(void)
{
    HMODULE u = LoadLibraryA("user32.dll");
    PFN_ENUMDD pdd = u ? (PFN_ENUMDD)GetProcAddress(u, "EnumDisplayDevicesA") : NULL;
    PFN_ENUMDS pds = u ? (PFN_ENUMDS)GetProcAddress(u, "EnumDisplaySettingsA") : NULL;
    DWORD i, listed = 0;
    HKEY h;

    P("[DISPLAY]\n");
    if (!pdd || !pds)
        P("EnumDisplayDevices/EnumDisplaySettings not available\n");
    else
    {
        for (i = 0; i < 16; i++)
        {
            DDEV dd;
            DEVMODEA dm;

            memset(&dd, 0, sizeof(dd));
            dd.cb = sizeof(dd);
            if (!pdd(NULL, i, &dd, 0))
                break;
            Clean(dd.DeviceName); Clean(dd.DeviceString); Clean(dd.DeviceID);
            P("display adapter %lu: %s '%s' state 0x%lX id '%s'", i, dd.DeviceName, dd.DeviceString, dd.StateFlags, dd.DeviceID);
            memset(&dm, 0, sizeof(dm));
            dm.dmSize = sizeof(dm);
            if (pds(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm))
                P(" current mode %lux%lu, %lu bit, %lu Hz", dm.dmPelsWidth, dm.dmPelsHeight, dm.dmBitsPerPel, dm.dmDisplayFrequency);
            else
                P(" current mode not available");
            P("\n");
            listed++;
        }
        if (!listed)
            P("EnumDisplayDevices listed no adapter (error %lu)\n", GetLastError());
    }
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\VIDEO", 0, KEY_READ, &h) == ERROR_SUCCESS)
    {
        char name[64], val[256];
        DWORD vi, nl, vl, type;

        for (vi = 0;; vi++)
        {
            nl = sizeof(name);
            vl = sizeof(val) - 1;
            if (RegEnumValueA(h, vi, name, &nl, NULL, &type, (LPBYTE)val, &vl) != ERROR_SUCCESS)
                break;
            val[vl < sizeof(val) ? vl : sizeof(val) - 1] = 0;
            Clean(name);
            if (type == REG_DWORD && vl >= 4)
            {
                P("registry video map: %s = %lu\n", name, *(DWORD *)val);
                continue;
            }
            Clean(val);
            P("registry video map: %s = %s\n", name, val);
        }
        RegCloseKey(h);
    }
    P("\n");
}

/* ------------------------------------------------------------------ main: every section runs in its own thread with a time limit */

static char g_halIds[256];
static void DoWalk(void)
{
    DEVINST root;
    unsigned i;
    CONFIGRET cr;
    DWORD start = GetTickCount(), waited;

    /* early in the boot the Plug and Play service may not answer yet: ask again every 500 ms for up to 15 s */
    for (;;)
    {
        cr = CM_Locate_DevNodeA(&root, NULL, CM_LOCATE_DEVNODE_NORMAL);
        if (cr == CR_SUCCESS)
            break;
        if (!g_rootAttempts)
            g_rootFirstCr = cr;
        g_rootAttempts++;
        waited = GetTickCount() - start;
        if (waited >= 15000)
            break;
        Sleep(500);
    }
    g_rootWaitMs = GetTickCount() - start;
    if (cr != CR_SUCCESS)
    {
        P("[PNP DEVICE TREE]\nthe device tree root could not be located: Configuration Manager error 0x%lX, %lu attempts in %lu ms, gave up\n\n",
          (unsigned long)cr, (unsigned long)g_rootAttempts, (unsigned long)g_rootWaitMs);
        return;
    }
    Walk(root, 0);
    for (i = 0; i < g_nodeCount; i++)
    {
        if (_strnicmp(g_nodes[i].id, "ROOT\\ACPI_HAL", 13) == 0 || _strnicmp(g_nodes[i].id, "ROOT\\*PNP0C08", 13) == 0 ||
            (_strnicmp(g_nodes[i].id, "ROOT\\", 5) == 0 && strstr(g_nodes[i].hw, "acpi") != NULL && strstr(g_nodes[i].id, "HAL")))
        {
            strncpy(g_halIds, g_nodes[i].hw, sizeof(g_halIds) - 1);
            break;
        }
    }
    g_walkOk = 1;
}

static void DoHal(void)
{
    SectionHal(g_halIds);
}

typedef struct _TASK
{
    const char *name;
    void (*fn)(void);
} TASK;

static DWORD WINAPI TaskThread(LPVOID p)
{
    ((TASK *)p)->fn();
    return 0;
}

/* Runs fn in a thread; a call that does not return in time is given up and the report goes on */
static void RunTimed(const char *name, void (*fn)(void), DWORD ms)
{
    static TASK tasks[32];
    static unsigned nt;
    TASK *t = &tasks[nt++ % 32];
    HANDLE h;
    DWORD tid;

    t->name = name;
    t->fn = fn;
    h = CreateThread(NULL, 0, TaskThread, t, 0, &tid);
    if (!h)
    {
        P("[%s]\nnot available: the section could not be started (error %lu)\n\n", name, GetLastError());
        return;
    }
    if (WaitForSingleObject(h, ms) != WAIT_OBJECT_0)
    {
        /* its output stops here: the thread may still be inside a call that never returns */
        LONG n = g_abandonedCount;

        if (n < 16)
        {
            g_abandoned[n] = tid;
            g_abandonedCount = n + 1;
        }
        P("[%s]\nnot available: no answer within %lu seconds, section given up\n\n", name, ms / 1000);
    }
    CloseHandle(h);
    fflush(g_out);
}

static LONG WINAPI Filter(PEXCEPTION_POINTERS ep)
{
    if (g_out)
    {
        fprintf(g_out, "\nreport stopped by an exception 0x%08lX\nend of report\n", ep->ExceptionRecord->ExceptionCode);
        fflush(g_out);
        if (g_out != stdout)
            fclose(g_out);
    }
    TerminateProcess(GetCurrentProcess(), 0);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* \\.\x, \\?\x, \??\x and the same with forward slashes name a device or an object namespace, not a file. */
static int IsDevicePath(const char *a)
{
#define SLASH(c) ((c) == '\\' || (c) == '/')
    if (!a[0] || !a[1] || !a[2] || !a[3])
        return 0;
    if (SLASH(a[0]) && SLASH(a[1]) && (a[2] == '.' || a[2] == '?') && SLASH(a[3]))
        return 1;
    if (SLASH(a[0]) && a[1] == '?' && a[2] == '?' && SLASH(a[3]))
        return 1;
    return 0;
#undef SLASH
}

int main(int argc, char **argv)
{
    InitializeCriticalSection(&g_lock);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(Filter);
    g_out = stdout;
    if (argc > 1 && IsDevicePath(argv[1]))
        fprintf(stderr, "hwreport: %s is a device or namespace path, not a file, the report goes to the standard output\n", argv[1]);
    else if (argc > 1)
    {
        g_out = fopen(argv[1], "w");
        if (!g_out)
        {
            fprintf(stderr, "hwreport: cannot write %s, the report goes to the standard output\n", argv[1]);
            g_out = stdout;
        }
    }

    P("NitroOS hardware report\n\n");
    RunTimed("SYSTEM", SectionSystem, 10000);
    RunTimed("FIRMWARE", SectionFirmware, 10000);
    RunTimed("CPU", SectionCpu, 10000);
    RunTimed("MEMORY", SectionMemory, 10000);
    RunTimed("ACPI TABLES", SectionAcpi, 10000);
    RunTimed("PNP DEVICE TREE", DoWalk, 30000);
    RunTimed("HAL AND INTERRUPT MODE", DoHal, 10000);
    if (g_walkOk)
    {
        RunTimed("PCI DEVICES", SectionPci, 10000);
        RunTimed("PNP DEVICE TREE", SectionTree, 10000);
    }
    else
        P("[PCI DEVICES] and [PNP DEVICE TREE]\nnot available: the device tree could not be read completely\n\n");
    RunTimed("ASSIGNED RESOURCES", SectionAssigned, 10000);
    RunTimed("STORAGE", SectionStorage, 15000);
    RunTimed("DISPLAY", SectionDisplay, 10000);
    P("end of report\n");
    if (g_out != stdout)
        fclose(g_out);
    else
        fflush(stdout);
    fflush(stderr);
    /* a section that was given up may still hold the loader lock: leave without DLL detach */
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}
