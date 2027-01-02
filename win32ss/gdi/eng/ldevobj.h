
extern IMAGE_DOS_HEADER __ImageBase;

static const unsigned GDI_ENGINE_VERSION = DDI_DRIVER_VERSION_NT5_01;

typedef enum
{
    LDEV_DEVICE_DISPLAY = 1,
    LDEV_DEVICE_PRINTER = 2,
    LDEV_DEVICE_META = 3,
    LDEV_DEVICE_MIRROR = 4,
    LDEV_IMAGE = 5,
    LDEV_FONT = 6,
} LDEVTYPE;

typedef struct _LDEVOBJ
{
    LIST_ENTRY leLink;
    SYSTEM_GDI_DRIVER_INFORMATION *pGdiDriverInfo;
    LDEVTYPE ldevtype;
    ULONG cRefs;
    ULONG ulDriverVersion;

    union
    {
        PVOID apfn[INDEX_LAST];
        DRIVER_FUNCTIONS pfn;
    };

} LDEVOBJ, *PLDEVOBJ;

CODE_SEG("INIT")
NTSTATUS
NTAPI
InitLDEVImpl(VOID);

/* Get all available device modes from a driver
 * - pwszDriverName: name of the driver
 * - hDriver: handle of the driver
 * - ppdm: allocated memory containing driver modes or NULL on error
 * Return value: number of bytes allocated for *ppdm buffer or 0 on error
 */
ULONG
LDEVOBJ_ulGetDriverModes(
    _In_ LPWSTR pwszDriverName,
    _In_ HANDLE hDriver,
    _Out_ PDEVMODEW *ppdm);

PLDEVOBJ
LDEVOBJ_pLoadInternal(
    _In_ PFN_DrvEnableDriver pfnEnableDriver,
    _In_ ULONG ldevtype);

PLDEVOBJ
APIENTRY
LDEVOBJ_pLoadDriver(
    _In_z_ LPWSTR pwszDriverName,
    _In_ ULONG ldevtype);

BOOL
LDEVOBJ_bBuildDevmodeList(
    _Inout_ PGRAPHICS_DEVICE pGraphicsDevice);

#if DBG
/* Debug builds only: ExtEscape code that makes one display mode list allocation of the calling thread fail (the
   buffer for a driver's modes, the per-driver copy or the index, in LDEVOBJ_bBuildDevmodeList, which every
   EnumDisplaySettings call runs). Input: a LONG, the number of such allocations to let through first; -1 disarms.
   Returns 2 if a failure was injected since the previous call, 1 if not, -1 on bad input. */
#define GDI_DBG_ESCAPE_FAIL_DEVMODE_ALLOC 0x7FFE444D
INT FASTCALL LDEVOBJ_iDbgArmDevmodeFailure(_In_reads_bytes_opt_(cjIn) PVOID pvIn, _In_ INT cjIn);

/* Debug builds only: ExtEscape code that returns the sum of the reference counts of the loaded display drivers (a
   driver image that a failed PDEV creation did not give back stays counted). -1 before the loader exists. */
#define GDI_DBG_ESCAPE_LDEV_REFS 0x7FFE4C52
INT FASTCALL LDEVOBJ_iDbgRefCount(VOID);
#endif

/* This function selects the best available mode corresponding to requested mode */
BOOL
LDEVOBJ_bProbeAndCaptureDevmode(
    _Inout_ PGRAPHICS_DEVICE pGraphicsDevice,
    _In_ PDEVMODEW RequestedMode,
    _Out_ PDEVMODEW *pSelectedMode,
    _In_ BOOL bSearchClosestMode,
    _In_ BOOL bRequireListedMode);

ULONG
LDEVOBJ_ulGetListedRate(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice,
    _In_ PDEVMODEW RequestedMode,
    _In_ ULONG ulCurrentRate);

CODE_SEG("INIT")
NTSTATUS
APIENTRY
DriverEntry (
    _In_ PDRIVER_OBJECT	DriverObject,
    _In_ PUNICODE_STRING RegistryPath);

