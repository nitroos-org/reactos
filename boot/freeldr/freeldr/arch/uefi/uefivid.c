/*
 * PROJECT:     FreeLoader UEFI Support
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Video output
 * COPYRIGHT:   Copyright 2022 Justin Miller <justinmiller100@gmail.com>
 */

#include <uefildr.h>
#include "../vidfb.h"

#include <debug.h>
DBG_DEFAULT_CHANNEL(UI);

/* GLOBALS ********************************************************************/

extern EFI_SYSTEM_TABLE* GlobalSystemTable;
extern EFI_HANDLE GlobalImageHandle;
EFI_GUID EfiGraphicsOutputProtocol = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
EFI_GUID AppleGraphInfoProtocol = APPLE_GRAPH_INFO_PROTOCOL_GUID;

/* The EDID protocols of the UEFI specification (Graphics Output Protocol chapter); both have this layout */
static EFI_GUID EfiEdidActiveProtocol =
    {0xbd8c1056, 0x9f36, 0x44ec, {0x92, 0xa8, 0xa6, 0x33, 0x7f, 0x81, 0x79, 0x86}};
static EFI_GUID EfiEdidDiscoveredProtocol =
    {0x1c0c34f6, 0xd380, 0x41fa, {0xa0, 0x49, 0x8a, 0xd0, 0x6c, 0x1a, 0x66, 0xaa}};

typedef struct _UEFI_EDID_PROTOCOL
{
    UINT32 SizeOfEdid;
    UINT8* Edid;
} UEFI_EDID_PROTOCOL;

/* The resolution of the mode the firmware had set, 0 if not known */
static ULONG FirmwareWidth, FirmwareHeight;

ULONG_PTR VramAddress;
ULONG VramSize;
PCM_FRAMEBUF_DEVICE_DATA FrameBufferData = NULL;

typedef struct _UEFI_BGRT_LOGO
{
    BOOLEAN Valid;
    BOOLEAN TopDown;
    UCHAR Orientation;
    PUCHAR PixelData;
    ULONG Width;
    ULONG Height;
    ULONG RowStride;
    USHORT BitsPerPixel;
    ULONG SourceX;
    ULONG SourceY;
    ULONG PositionX;
    ULONG PositionY;
    ULONG DrawWidth;
    ULONG DrawHeight;
} UEFI_BGRT_LOGO, *PUEFI_BGRT_LOGO;

static UEFI_BGRT_LOGO UefiBgrtLogo = {0};

#define BMP_SIGNATURE 0x4D42
#define BI_RGB        0

#define BGRT_STATUS_ORIENTATION_MASK  (0x3 << 1)
#define BGRT_ORIENTATION_0            0
#define BGRT_ORIENTATION_90           1
#define BGRT_ORIENTATION_180          2
#define BGRT_ORIENTATION_270          3

#include <pshpack1.h>
typedef struct _BMP_FILE_HEADER
{
    USHORT Type;
    ULONG Size;
    USHORT Reserved1;
    USHORT Reserved2;
    ULONG BitsOffset;
} BMP_FILE_HEADER, *PBMP_FILE_HEADER;

typedef struct _BMP_INFO_HEADER
{
    ULONG Size;
    LONG Width;
    LONG Height;
    USHORT Planes;
    USHORT BitCount;
    ULONG Compression;
    ULONG SizeImage;
    LONG XPelsPerMeter;
    LONG YPelsPerMeter;
    ULONG ClrUsed;
    ULONG ClrImportant;
} BMP_INFO_HEADER, *PBMP_INFO_HEADER;
#include <poppack.h>

C_ASSERT(sizeof(BMP_FILE_HEADER) == 14);
C_ASSERT(sizeof(BMP_INFO_HEADER) == 40);

/* FUNCTIONS ******************************************************************/

/* EFI 1.x */
#ifdef EFI_UGA_DRAW_PROTOCOL_GUID

/* NOTE: EFI UGA does not support any other format than 32-bit xRGB, and
 * no direct access to the underlying hardware framebuffer is offered */
C_ASSERT(sizeof(EFI_UGA_PIXEL) == sizeof(ULONG));

#endif /* EFI */

/* UEFI support, see efi/GraphicsOutput.h */
#ifdef EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID // __GRAPHICS_OUTPUT_H__

C_ASSERT(sizeof(EFI_GRAPHICS_OUTPUT_BLT_PIXEL) == sizeof(ULONG));

/**
 * @brief   Maps UEFI GOP pixel format to pixel masks.
 * @see     EFI_PIXEL_BITMASK
 **/
static EFI_PIXEL_BITMASK EfiPixelMasks[] =
{ /* Red,        Green,      Blue,       Reserved */
    {0x000000FF, 0x0000FF00, 0x00FF0000, 0xFF000000},   // PixelRedGreenBlueReserved8BitPerColor
    {0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000},   // PixelBlueGreenRedReserved8BitPerColor
    {0,          0,          0,          0}             // PixelBitMask, PixelBltOnly, ...
};

#endif /* UEFI */

BOOLEAN
UefiCalculateBmpRowStride(
    _In_ ULONG Width,
    _In_ USHORT BitsPerPixel,
    _Out_ PULONG RowStride)
{
    ULONGLONG BitsPerRow, Stride;

    BitsPerRow = (ULONGLONG)Width * BitsPerPixel;
    Stride = ROUND_UP(BitsPerRow, 32) / 8;
    if (Stride > MAXULONG)
        return FALSE;

    *RowStride = (ULONG)Stride;
    return TRUE;
}

static
VOID
UefiPrepareCenteredLogoAxis(
    _In_ ULONG BitmapSize,
    _In_ ULONG ScreenSize,
    _Out_ PULONG SourceOffset,
    _Out_ PULONG DestinationOffset,
    _Out_ PULONG DrawSize)
{
    if (BitmapSize >= ScreenSize)
    {
        *SourceOffset = (BitmapSize - ScreenSize) / 2;
        *DestinationOffset = 0;
        *DrawSize = ScreenSize;
        return;
    }

    *SourceOffset = 0;
    *DrawSize = BitmapSize;
    *DestinationOffset = (ScreenSize - BitmapSize) / 2;
}

static
VOID
UefiPreparePositionedLogoAxis(
    _In_ ULONG BitmapSize,
    _In_ ULONG ScreenSize,
    _In_ ULONG RequestedOffset,
    _Out_ PULONG SourceOffset,
    _Out_ PULONG DestinationOffset,
    _Out_ PULONG DrawSize)
{
    *SourceOffset = 0;
    *DestinationOffset = RequestedOffset;

    if (RequestedOffset >= ScreenSize)
    {
        *DrawSize = 0;
        return;
    }

    *DrawSize = min(BitmapSize, ScreenSize - RequestedOffset);
}

static
VOID
UefiGetRotatedLogoSize(
    _In_ PUEFI_BGRT_LOGO Logo,
    _Out_ PULONG Width,
    _Out_ PULONG Height)
{
    if ((Logo->Orientation == BGRT_ORIENTATION_90) ||
        (Logo->Orientation == BGRT_ORIENTATION_270))
    {
        *Width = Logo->Height;
        *Height = Logo->Width;
        return;
    }

    *Width = Logo->Width;
    *Height = Logo->Height;
}

static
VOID
UefiGetLogoSourceCoordinates(
    _In_ PUEFI_BGRT_LOGO Logo,
    _In_ ULONG X,
    _In_ ULONG Y,
    _Out_ PULONG SourceX,
    _Out_ PULONG SourceY)
{
    switch (Logo->Orientation)
    {
        case BGRT_ORIENTATION_90:
            *SourceX = Y;
            *SourceY = Logo->Height - 1 - X;
            break;

        case BGRT_ORIENTATION_180:
            *SourceX = Logo->Width - 1 - X;
            *SourceY = Logo->Height - 1 - Y;
            break;

        case BGRT_ORIENTATION_270:
            *SourceX = Logo->Width - 1 - Y;
            *SourceY = X;
            break;

        case BGRT_ORIENTATION_0:
        default:
            *SourceX = X;
            *SourceY = Y;
            break;
    }
}

static
__inline
PUCHAR
UefiGetLogoPixelAddress(
    _In_ PUEFI_BGRT_LOGO Logo,
    _In_ ULONG X,
    _In_ ULONG Y)
{
    ULONG SourceRowIndex;

    SourceRowIndex = (Logo->TopDown ? Y : (Logo->Height - 1 - Y));
    return Logo->PixelData +
           SourceRowIndex * Logo->RowStride +
           X * (Logo->BitsPerPixel / 8);
}

static
VOID
UefiInitializeBgrtLogo(VOID)
{
    PBGRT_TABLE BgrtTable;
    PBMP_FILE_HEADER FileHeader;
    PBMP_INFO_HEADER InfoHeader;
    ULONG RowStride, HeaderSize;
    ULONG Width, Height;
    ULONG RotatedWidth, RotatedHeight;
    ULONGLONG ImageSize;
    LONGLONG SignedHeight;
    BOOLEAN UseFirmwarePlacement;

    RtlZeroMemory(&UefiBgrtLogo, sizeof(UefiBgrtLogo));

    if ((FrameBufferData == NULL) ||
        (FrameBufferData->BitsPerPixel != 32) ||
        (FrameBufferData->ScreenWidth == 0) ||
        (FrameBufferData->ScreenHeight == 0))
    {
        return;
    }

    BgrtTable = (PBGRT_TABLE)UefiFindAcpiTable(BGRT_SIGNATURE);
    if (BgrtTable == NULL)
    {
        TRACE("No BGRT table found\n");
        return;
    }

    if (BgrtTable->Header.Length < sizeof(*BgrtTable))
    {
        WARN("BGRT table is too small (%lu)\n", BgrtTable->Header.Length);
        return;
    }

    if ((BgrtTable->Status & BGRT_STATUS_IMAGE_VALID) == 0)
    {
        TRACE("BGRT image is not marked valid\n");
        return;
    }

    if (BgrtTable->ImageType != BgrtImageTypeBitmap)
    {
        WARN("Unsupported BGRT image type %u\n", BgrtTable->ImageType);
        return;
    }

    if ((BgrtTable->LogoAddress == 0) ||
        (BgrtTable->LogoAddress != (ULONGLONG)(ULONG_PTR)BgrtTable->LogoAddress))
    {
        WARN("Unsupported BGRT logo address 0x%llx\n", BgrtTable->LogoAddress);
        return;
    }

    FileHeader = (PBMP_FILE_HEADER)(ULONG_PTR)BgrtTable->LogoAddress;
    if (FileHeader->Type != BMP_SIGNATURE)
    {
        WARN("BGRT logo does not contain a BMP signature\n");
        return;
    }

    if (FileHeader->Size < sizeof(*FileHeader) + sizeof(*InfoHeader))
    {
        WARN("BGRT BMP is too small for a BITMAPINFOHEADER (%lu)\n",
             FileHeader->Size);
        return;
    }

    InfoHeader = (PBMP_INFO_HEADER)(FileHeader + 1);
    if ((InfoHeader->Size < sizeof(*InfoHeader)) ||
        (InfoHeader->Size > FileHeader->Size - sizeof(*FileHeader)))
    {
        WARN("Unsupported BMP info header size %lu\n", InfoHeader->Size);
        return;
    }

    SignedHeight = (LONGLONG)InfoHeader->Height;
    if ((InfoHeader->Width <= 0) || (SignedHeight == 0))
    {
        WARN("Unsupported BMP dimensions %ld x %ld\n",
             InfoHeader->Width, InfoHeader->Height);
        return;
    }

    if (InfoHeader->Planes != 1)
    {
        WARN("Unsupported BMP plane count %u\n", InfoHeader->Planes);
        return;
    }

    if ((InfoHeader->BitCount != 24) && (InfoHeader->BitCount != 32))
    {
        WARN("Unsupported BMP bit depth %u\n", InfoHeader->BitCount);
        return;
    }

    if (InfoHeader->Compression != BI_RGB)
    {
        WARN("Unsupported BMP compression %lu\n", InfoHeader->Compression);
        return;
    }

    Width = (ULONG)InfoHeader->Width;
    Height = (ULONG)ABS(SignedHeight);

    if (!UefiCalculateBmpRowStride(Width, InfoHeader->BitCount, &RowStride))
    {
        WARN("BMP row stride overflows\n");
        return;
    }

    if (InfoHeader->Size > MAXULONG - sizeof(*FileHeader))
    {
        WARN("BMP header size overflows\n");
        return;
    }

    HeaderSize = sizeof(*FileHeader) + InfoHeader->Size;
    ImageSize = (ULONGLONG)RowStride * Height;

    if ((FileHeader->BitsOffset < HeaderSize) ||
        (FileHeader->Size < FileHeader->BitsOffset) ||
        (ImageSize > (ULONGLONG)FileHeader->Size - FileHeader->BitsOffset))
    {
        WARN("BGRT BMP image bounds are invalid\n");
        return;
    }

    UefiBgrtLogo.Valid = TRUE;
    UefiBgrtLogo.TopDown = (SignedHeight < 0);
    UefiBgrtLogo.PixelData = (PUCHAR)FileHeader + FileHeader->BitsOffset;
    UefiBgrtLogo.Width = Width;
    UefiBgrtLogo.Height = Height;
    UefiBgrtLogo.RowStride = RowStride;
    UefiBgrtLogo.BitsPerPixel = InfoHeader->BitCount;
    UefiBgrtLogo.Orientation =
        (UCHAR)((BgrtTable->Status & BGRT_STATUS_ORIENTATION_MASK) >> 1);

    UefiGetRotatedLogoSize(&UefiBgrtLogo, &RotatedWidth, &RotatedHeight);

    /* The offsets of the table belong to the firmware's resolution: in another one the logo is centered */
    UseFirmwarePlacement =
        ((FirmwareWidth == 0) ||
         ((FirmwareWidth == FrameBufferData->ScreenWidth) &&
          (FirmwareHeight == FrameBufferData->ScreenHeight))) &&
        (RotatedWidth <= FrameBufferData->ScreenWidth) &&
        (RotatedHeight <= FrameBufferData->ScreenHeight) &&
        (BgrtTable->OffsetX <= FrameBufferData->ScreenWidth - RotatedWidth) &&
        (BgrtTable->OffsetY <= FrameBufferData->ScreenHeight - RotatedHeight);

    if (UseFirmwarePlacement)
    {
        UefiPreparePositionedLogoAxis(RotatedWidth,
                                      FrameBufferData->ScreenWidth,
                                      BgrtTable->OffsetX,
                                      &UefiBgrtLogo.SourceX,
                                      &UefiBgrtLogo.PositionX,
                                      &UefiBgrtLogo.DrawWidth);

        UefiPreparePositionedLogoAxis(RotatedHeight,
                                      FrameBufferData->ScreenHeight,
                                      BgrtTable->OffsetY,
                                      &UefiBgrtLogo.SourceY,
                                      &UefiBgrtLogo.PositionY,
                                      &UefiBgrtLogo.DrawHeight);
    }
    else
    {
        UefiPrepareCenteredLogoAxis(RotatedWidth,
                                    FrameBufferData->ScreenWidth,
                                    &UefiBgrtLogo.SourceX,
                                    &UefiBgrtLogo.PositionX,
                                    &UefiBgrtLogo.DrawWidth);

        UefiPrepareCenteredLogoAxis(RotatedHeight,
                                    FrameBufferData->ScreenHeight,
                                    &UefiBgrtLogo.SourceY,
                                    &UefiBgrtLogo.PositionY,
                                    &UefiBgrtLogo.DrawHeight);
    }

    TRACE("BGRT logo ready: %lux%lu rot=%u @ (%lu,%lu), crop (%lu,%lu) -> %lux%lu\n",
          UefiBgrtLogo.Width, UefiBgrtLogo.Height,
          UefiBgrtLogo.Orientation * 90,
          UefiBgrtLogo.PositionX, UefiBgrtLogo.PositionY,
          UefiBgrtLogo.SourceX, UefiBgrtLogo.SourceY,
          UefiBgrtLogo.DrawWidth, UefiBgrtLogo.DrawHeight);
}

/**
 * @brief   Places an 8-bit color channel at the position given by a pixel mask.
 **/
static
ULONG
UefiPackChannel(
    _In_ ULONG Value,
    _In_ ULONG Mask)
{
    ULONG Shift = 0, Bits = 0;

    if (Mask == 0)
        return 0;
    while (!(Mask & (1UL << Shift)))
        ++Shift;
    while ((Shift + Bits < 32) && (Mask & (1UL << (Shift + Bits))))
        ++Bits;
    if (Bits > 8)
        Bits = 8;
    return (Value >> (8 - Bits)) << Shift;
}

static
VOID
UefiDrawBgrtLogo(VOID)
{
    PUCHAR VramBase;
    ULONG BytesPerPixel, Pitch;
    ULONG Row, Col;
    ULONG RedMask, GreenMask, BlueMask, ReservedMask;

    if (!UefiBgrtLogo.Valid || !UiProgressBar.Show)
        return;

    if ((UefiBgrtLogo.DrawWidth == 0) || (UefiBgrtLogo.DrawHeight == 0))
        return;

    if ((FrameBufferData == NULL) || (FrameBufferData->BitsPerPixel != 32))
        return;

    BytesPerPixel = FrameBufferData->BitsPerPixel / 8;
    Pitch = FrameBufferData->PixelsPerScanLine * BytesPerPixel;
    VramBase = (PUCHAR)VramAddress;

    /* The pixel layout of the framebuffer (BGR, RGB, ...) */
    RedMask = FrameBufferData->PixelMasks.RedMask;
    GreenMask = FrameBufferData->PixelMasks.GreenMask;
    BlueMask = FrameBufferData->PixelMasks.BlueMask;
    ReservedMask = FrameBufferData->PixelMasks.ReservedMask;
    if ((RedMask == 0) || (GreenMask == 0) || (BlueMask == 0))
    {
        RedMask = 0x00FF0000;
        GreenMask = 0x0000FF00;
        BlueMask = 0x000000FF;
        ReservedMask = 0xFF000000;
    }

    for (Row = 0; Row < UefiBgrtLogo.DrawHeight; ++Row)
    {
        PULONG DestinationRow;

        DestinationRow = (PULONG)(VramBase +
                                  (UefiBgrtLogo.PositionY + Row) * Pitch +
                                  UefiBgrtLogo.PositionX * BytesPerPixel);

        for (Col = 0; Col < UefiBgrtLogo.DrawWidth; ++Col)
        {
            ULONG SourceX, SourceY;
            PUCHAR SourcePixel;

            UefiGetLogoSourceCoordinates(&UefiBgrtLogo,
                                         UefiBgrtLogo.SourceX + Col,
                                         UefiBgrtLogo.SourceY + Row,
                                         &SourceX,
                                         &SourceY);

            SourcePixel = UefiGetLogoPixelAddress(&UefiBgrtLogo, SourceX, SourceY);

            /* The BMP pixel is stored as blue, green, red */
            DestinationRow[Col] = ReservedMask |
                                  UefiPackChannel(SourcePixel[2], RedMask) |
                                  UefiPackChannel(SourcePixel[1], GreenMask) |
                                  UefiPackChannel(SourcePixel[0], BlueMask);
        }
    }
}

/*
 * The Graphics Output Protocol instance and mode choice.
 *
 * The mode of the GOP is the display mode for the whole life of the system
 * when no display driver of the hardware takes over (the firmware framebuffer
 * driver lfbmp.sys, the boot screen and text-mode Setup draw into it), and it
 * can only be chosen here, while the firmware's boot services still run.
 * By default it is a mode of the display's preferred resolution (the first
 * detailed timing of its EDID), when the firmware has a usable one. Else the
 * mode the firmware set stays, as long as it has a framebuffer and is at least
 * 640x480, and else the mode closest to 1024x768 is chosen. freeldr.ini can
 * name another one:
 *   [Display]
 *   DisplayMode=1280x1024      (a resolution of the GOP mode list)
 *   DisplayMode=GOP3           (a GOP mode number)
 */
static EFI_GRAPHICS_OUTPUT_PROTOCOL* UefiGop = NULL;

#define GOP_MIN_WIDTH       640
#define GOP_MIN_HEIGHT      480
#define GOP_DEFAULT_WIDTH   1024
#define GOP_DEFAULT_HEIGHT  768
#define GOP_NO_MODE         ((UINT32)-1)

/* Pixel masks and depth of a GOP mode; FALSE for a mode without a framebuffer (BltOnly) */
static
BOOLEAN
UefiGopGetPixelFormat(
    _In_ EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info,
    _Out_ EFI_PIXEL_BITMASK** PixelBitmask,
    _Out_ PULONG BitsPerPixel)
{
    switch (Info->PixelFormat)
    {
        case PixelRedGreenBlueReserved8BitPerColor:
        case PixelBlueGreenRedReserved8BitPerColor:
            *PixelBitmask = &EfiPixelMasks[Info->PixelFormat];
            *BitsPerPixel = RTL_BITS_OF(EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
            return TRUE;

        case PixelBitMask:
            /*
             * When the GOP pixel format is given by PixelBitMask, the pixel
             * element size _may be_ different from 4 bytes.
             * See UEFI Spec Rev.2.10 Section 12.9 "Graphics Output Protocol":
             * example code "GetPixelElementSize()" function.
             */
            *PixelBitmask = &Info->PixelInformation;
            *BitsPerPixel = PixelBitmasksToBpp(Info->PixelInformation.RedMask,
                                               Info->PixelInformation.GreenMask,
                                               Info->PixelInformation.BlueMask,
                                               Info->PixelInformation.ReservedMask);
            return TRUE;

        case PixelBltOnly:
        default:
            *PixelBitmask = NULL;
            *BitsPerPixel = 0;
            return FALSE;
    }
}

/* A mode the framebuffer console can draw to (32 bits per pixel, a framebuffer) */
static
BOOLEAN
UefiGopIsModeUsable(
    _In_ EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info)
{
    EFI_PIXEL_BITMASK* PixelBitmask;
    ULONG BitsPerPixel;

    return UefiGopGetPixelFormat(Info, &PixelBitmask, &BitsPerPixel) &&
           (BitsPerPixel == 32) &&
           (Info->HorizontalResolution > 0) && (Info->VerticalResolution > 0) &&
           (Info->PixelsPerScanLine >= Info->HorizontalResolution);
}

static
EFI_GRAPHICS_OUTPUT_MODE_INFORMATION*
UefiGopQueryMode(
    _In_ UINT32 Mode)
{
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info = NULL;
    UINTN SizeOfInfo = 0;

    if (UefiGop->QueryMode(UefiGop, Mode, &SizeOfInfo, &Info) != EFI_SUCCESS)
        return NULL;
    if (!Info || (SizeOfInfo < sizeof(*Info)))
        return NULL;
    return Info;
}

/* Score of a usable mode for the default choice: the lower the better */
static
ULONGLONG
UefiGopModeDistance(
    _In_ EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info)
{
    LONGLONG Area = (LONGLONG)Info->HorizontalResolution * Info->VerticalResolution;
    LONGLONG Distance = Area - (LONGLONG)GOP_DEFAULT_WIDTH * GOP_DEFAULT_HEIGHT;

    if (Distance < 0)
        Distance = -Distance;
    /* Below 640x480 only if there is nothing else */
    if ((Info->HorizontalResolution < GOP_MIN_WIDTH) || (Info->VerticalResolution < GOP_MIN_HEIGHT))
        Distance += 0x100000000LL;
    return (ULONGLONG)Distance;
}

/*
 * Finds a usable GOP mode: Width x Height if Width is not 0 (GOP_NO_MODE if
 * there is none), else the default choice.
 */
static
UINT32
UefiGopFindMode(
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info;
    UINT32 Mode, Best = GOP_NO_MODE;
    ULONGLONG Distance, BestDistance = ~0ULL;

    for (Mode = 0; Mode < UefiGop->Mode->MaxMode; Mode++)
    {
        Info = UefiGopQueryMode(Mode);
        if (!Info || !UefiGopIsModeUsable(Info))
            continue;

        if (Width != 0)
        {
            if ((Info->HorizontalResolution == Width) && (Info->VerticalResolution == Height))
                return Mode;
            continue;
        }

        Distance = UefiGopModeDistance(Info);
        if (Distance < BestDistance)
        {
            BestDistance = Distance;
            Best = Mode;
        }
    }

    return Best;
}

#if DBG
/* The firmware's GOP modes, in the debug log (as errors: when a DisplayMode was not found) */
#define GOP_LOG(AsError, ...) do { if (AsError) ERR(__VA_ARGS__); else TRACE(__VA_ARGS__); } while (0)

static
VOID
UefiGopTraceModes(
    _In_ BOOLEAN AsError)
{
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info;
    UINT32 Mode;

    GOP_LOG(AsError, "GOP: %lu modes, current %lu, framebuffer 0x%llx (0x%llx bytes)\n",
            UefiGop->Mode->MaxMode, UefiGop->Mode->Mode,
            (ULONGLONG)UefiGop->Mode->FrameBufferBase, (ULONGLONG)UefiGop->Mode->FrameBufferSize);
    for (Mode = 0; Mode < UefiGop->Mode->MaxMode; Mode++)
    {
        Info = UefiGopQueryMode(Mode);
        if (!Info)
            continue;
        GOP_LOG(AsError, "GOP mode %lu: %lux%lu, %lu pixels per scan line, format %lu%s\n",
                Mode, Info->HorizontalResolution, Info->VerticalResolution,
                Info->PixelsPerScanLine, Info->PixelFormat,
                UefiGopIsModeUsable(Info) ? "" : " (not usable)");
    }
}
#endif

/* Sets up the framebuffer console (and its description for the kernel) for the current GOP mode */
static
BOOLEAN
UefiGopUseCurrentMode(VOID)
{
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info = UefiGop->Mode->Info;
    EFI_PIXEL_BITMASK* PixelBitmask;
    ULONG BitsPerPixel;

    VramAddress = 0;
    VramSize = 0;
    FrameBufferData = NULL;
    /* Until a framebuffer is set up: a console that draws nothing */
    VidFbSetNoDisplay();

    if (!UefiGopGetPixelFormat(Info, &PixelBitmask, &BitsPerPixel))
        return FALSE;

#ifndef _WIN64
    /* A 32-bit loader cannot reach a framebuffer above 4 GB */
    if ((UefiGop->Mode->FrameBufferBase + UefiGop->Mode->FrameBufferSize) > 0x100000000ULL)
    {
        ERR("GOP framebuffer at 0x%llx is above 4 GB\n", (ULONGLONG)UefiGop->Mode->FrameBufferBase);
        return FALSE;
    }
#endif

    if ((UefiGop->Mode->FrameBufferBase == 0) || (UefiGop->Mode->FrameBufferSize == 0) ||
        (UefiGop->Mode->FrameBufferSize > MAXULONG))
    {
        return FALSE;
    }

    VramAddress = (ULONG_PTR)UefiGop->Mode->FrameBufferBase;
    VramSize = (ULONG)UefiGop->Mode->FrameBufferSize;
    if (!VidFbInitializeVideo(&FrameBufferData,
                              VramAddress,
                              VramSize,
                              Info->HorizontalResolution,
                              Info->VerticalResolution,
                              Info->PixelsPerScanLine,
                              BitsPerPixel,
                              (PPIXEL_BITMASK)PixelBitmask))
    {
        VramAddress = 0;
        VramSize = 0;
        FrameBufferData = NULL;
        return FALSE;
    }

    TRACE("GOP: using mode %lu, %lux%lu\n", UefiGop->Mode->Mode,
          Info->HorizontalResolution, Info->VerticalResolution);
    return TRUE;
}

/* Switches to a GOP mode and uses it; on failure goes back to the previous mode */
static
BOOLEAN
UefiGopSetMode(
    _In_ UINT32 Mode)
{
    UINT32 PreviousMode = UefiGop->Mode->Mode;

    if (Mode == PreviousMode)
        return UefiGopUseCurrentMode();

    if (UefiGop->SetMode(UefiGop, Mode) == EFI_SUCCESS && UefiGopUseCurrentMode())
        return TRUE;

    ERR("GOP: cannot use mode %lu, staying in mode %lu\n", Mode, PreviousMode);
    if (UefiGop->Mode->Mode != PreviousMode)
        UefiGop->SetMode(UefiGop, PreviousMode);
    return UefiGopUseCurrentMode();
}

/*
 * The resolution of the first detailed timing descriptor of an EDID base block
 * (VESA E-EDID: header, checksum, descriptors of 18 bytes from offset 54), the
 * display's preferred timing. FALSE for a block that does not give one of at
 * least 640x480.
 */
static
BOOLEAN
UefiGopParseEdid(
    _In_ const UEFI_EDID_PROTOCOL* Protocol,
    _Out_ PULONG Width,
    _Out_ PULONG Height)
{
    static const UINT8 Header[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    const UINT8* Edid = Protocol->Edid;
    const UINT8* Timing;
    UINT8 Sum = 0;
    ULONG i;

    if (!Edid || (Protocol->SizeOfEdid < 128) ||
        (RtlCompareMemory(Edid, Header, sizeof(Header)) != sizeof(Header)))
    {
        return FALSE;
    }

    for (i = 0; i < 128; i++)
        Sum += Edid[i];
    if (Sum != 0)
        return FALSE;

    /* No pixel clock: not a timing. Bit 7 of the last byte: interlaced, the height is that of a field */
    Timing = Edid + 54;
    if (((Timing[0] == 0) && (Timing[1] == 0)) || (Timing[17] & 0x80))
        return FALSE;

    *Width = Timing[2] | ((Timing[4] & 0xF0) << 4);
    *Height = Timing[5] | ((Timing[7] & 0xF0) << 4);
    return (*Width >= GOP_MIN_WIDTH) && (*Height >= GOP_MIN_HEIGHT);
}

/*
 * The preferred resolution from an EDID protocol of the display behind UefiGop.
 * The protocol is on the handle of the GOP instance, or, when UefiGop is the
 * console splitter's instance, on that of the instance with the same
 * framebuffer.
 */
static
BOOLEAN
UefiGopGetEdidSize(
    _In_ EFI_GUID* EdidGuid,
    _Out_ PULONG Width,
    _Out_ PULONG Height)
{
    EFI_BOOT_SERVICES* BootServices = GlobalSystemTable->BootServices;
    EFI_GRAPHICS_OUTPUT_PROTOCOL* Gop;
    UEFI_EDID_PROTOCOL* Edid;
    EFI_HANDLE* Handles = NULL;
    UINTN Count = 0, i;
    BOOLEAN Found = FALSE;

    if (BootServices->LocateHandleBuffer(ByProtocol, &EfiGraphicsOutputProtocol,
                                         NULL, &Count, &Handles) != EFI_SUCCESS)
    {
        return FALSE;
    }

    for (i = 0; (i < Count) && !Found; i++)
    {
        if (BootServices->HandleProtocol(Handles[i], &EfiGraphicsOutputProtocol,
                                         (VOID**)&Gop) != EFI_SUCCESS)
        {
            continue;
        }
        if ((Gop != UefiGop) &&
            ((Gop->Mode->FrameBufferBase == 0) ||
             (Gop->Mode->FrameBufferBase != UefiGop->Mode->FrameBufferBase)))
        {
            continue;
        }
        if (BootServices->HandleProtocol(Handles[i], EdidGuid, (VOID**)&Edid) == EFI_SUCCESS)
            Found = UefiGopParseEdid(Edid, Width, Height);
    }

    BootServices->FreePool(Handles);
    return Found;
}

/* Finds the usable mode with the most pixels that is not wider or higher than Width x Height, and only one that has
   more pixels than the current mode */
static
UINT32
UefiGopFindLargestMode(
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info = UefiGop->Mode->Info;
    UINT32 Mode, Best = GOP_NO_MODE;
    ULONGLONG Area, BestArea = 0;

    if (Info && UefiGopIsModeUsable(Info))
        BestArea = (ULONGLONG)Info->HorizontalResolution * Info->VerticalResolution;

    for (Mode = 0; Mode < UefiGop->Mode->MaxMode; Mode++)
    {
        Info = UefiGopQueryMode(Mode);
        if (!Info || !UefiGopIsModeUsable(Info) ||
            (Info->HorizontalResolution > Width) || (Info->VerticalResolution > Height))
        {
            continue;
        }

        Area = (ULONGLONG)Info->HorizontalResolution * Info->VerticalResolution;
        if (Area > BestArea)
        {
            BestArea = Area;
            Best = Mode;
        }
    }

    return Best;
}

/* Switches to a usable mode of the display's preferred resolution, or to the largest one below it, if there is an EDID
   and such a mode */
static
VOID
UefiGopSetPreferredMode(VOID)
{
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info = UefiGop->Mode->Info;
    ULONG Width, Height;
    UINT32 Mode;

    if (!UefiGopGetEdidSize(&EfiEdidActiveProtocol, &Width, &Height) &&
        !UefiGopGetEdidSize(&EfiEdidDiscoveredProtocol, &Width, &Height))
    {
        TRACE("GOP: no preferred resolution from an EDID\n");
        return;
    }
    TRACE("GOP: the EDID prefers %lux%lu\n", Width, Height);

    /* The firmware's mode already has it */
    if (Info && UefiGopIsModeUsable(Info) &&
        (Info->HorizontalResolution == Width) && (Info->VerticalResolution == Height))
    {
        return;
    }

    Mode = UefiGopFindMode(Width, Height);
    if (Mode == GOP_NO_MODE)
        Mode = UefiGopFindLargestMode(Width, Height);
    if (Mode != GOP_NO_MODE)
        UefiGopSetMode(Mode);
}

/* Tells the user, through the firmware's text console, that nothing can be drawn */
static
VOID
UefiGopReportNoFramebuffer(VOID)
{
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* ConOut = GlobalSystemTable->ConOut;

    ERR("GOP: no mode of this display adapter has a 32-bit framebuffer (BltOnly or another format)\n");
    if (!ConOut)
        return;

    ConOut->OutputString(ConOut,
        L"\r\n\r\nThe display adapter offers no 32-bit linear framebuffer to the operating\r\n"
        L"system (UEFI Graphics Output Protocol: BltOnly or another pixel format).\r\n"
        L"The boot menu, the boot screen and Setup cannot be shown on it, and the\r\n"
        L"desktop appears only if a driver for this adapter is installed (virtio-gpu\r\n"
        L"has one).\r\n"
        L"Use a display adapter with a framebuffer (for example QEMU std VGA,\r\n"
        L"virtio-vga, ramfb; VirtualBox VBoxSVGA or VMSVGA) to see the boot.\r\n"
        L"Starting in 10 seconds...\r\n");
    GlobalSystemTable->BootServices->Stall(10 * 1000 * 1000);
}

static
EFI_STATUS
UefiInitializeGop(VOID)
{
    EFI_STATUS Status;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info;
    UINT32 Mode;

    Status = GlobalSystemTable->BootServices->LocateProtocol(&EfiGraphicsOutputProtocol, 0, (void**)&UefiGop);
    if (Status != EFI_SUCCESS)
    {
        TRACE("Failed to find GOP with status %d\n", Status);
        UefiGop = NULL;
        return Status;
    }

#if DBG
    UefiGopTraceModes(FALSE);
#endif

    Info = UefiGop->Mode->Info;
    FirmwareWidth = Info ? Info->HorizontalResolution : 0;
    FirmwareHeight = Info ? Info->VerticalResolution : 0;

    UefiGopSetPreferredMode();

    /* Keep the current mode if it has a framebuffer and is at least 640x480 */
    Info = UefiGop->Mode->Info;
    if (Info && UefiGopIsModeUsable(Info) &&
        (Info->HorizontalResolution >= GOP_MIN_WIDTH) &&
        (Info->VerticalResolution >= GOP_MIN_HEIGHT) &&
        UefiGopUseCurrentMode())
    {
        UefiInitializeBgrtLogo();
        return EFI_SUCCESS;
    }

    /* Else the usable mode closest to 1024x768 */
    Mode = UefiGopFindMode(0, 0);
    if ((Mode != GOP_NO_MODE) && UefiGopSetMode(Mode))
    {
        UefiInitializeBgrtLogo();
        return EFI_SUCCESS;
    }

    ERR("Couldn't initialize video framebuffer\n");
    if (Mode == GOP_NO_MODE)
        UefiGopReportNoFramebuffer();
    return EFI_UNSUPPORTED;
}

static
EFI_STATUS
UefiInitializeAppleGraphics(VOID)
{
    EFI_STATUS Status;
    APPLE_GRAPH_INFO_PROTOCOL *AppleGraph = NULL;
    EFI_PIXEL_BITMASK* pPixelBitmask;

    UINT64 BaseAddress, FrameBufferSize;
    UINT32 BytesPerRow, Width, Height, Depth;

    /* No mode of a GOP is in use here */
    FirmwareWidth = FirmwareHeight = 0;

    Status = GlobalSystemTable->BootServices->LocateProtocol(&AppleGraphInfoProtocol, 0, (VOID**)&AppleGraph);
    if (Status != EFI_SUCCESS)
    {
        ERR("Failed to find Apple Graphics Info with status %d\n", Status);
        return Status;
    }

    Status = AppleGraph->GetInfo(AppleGraph,
                                 &BaseAddress,
                                 &FrameBufferSize,
                                 &BytesPerRow,
                                 &Width,
                                 &Height,
                                 &Depth);

    if (Status != EFI_SUCCESS)
    {
        ERR("Failed to get graphics info from Apple Scren Info: %d\n", Status);
        return Status;
    }

    /* All devices requiring Apple Graphics Info use PixelBlueGreenRedReserved8BitPerColor. */
    pPixelBitmask = &EfiPixelMasks[PixelBlueGreenRedReserved8BitPerColor];

    VramAddress = (ULONG_PTR)BaseAddress;
    VramSize = (ULONG)FrameBufferSize;
    if (!VidFbInitializeVideo(&FrameBufferData,
                              VramAddress,
                              VramSize,
                              Width,
                              Height,
                              (BytesPerRow / 4),
                              Depth,
                              (PPIXEL_BITMASK)pPixelBitmask))
    {
        ERR("Couldn't initialize video framebuffer\n");
        Status = EFI_UNSUPPORTED;
    }
    else
    {
        UefiInitializeBgrtLogo();
    }

    return Status;
}

EFI_STATUS
UefiInitializeVideo(VOID)
{
    EFI_STATUS Status;

    /* First, try GOP */
    Status = UefiInitializeGop();
    if (Status == EFI_SUCCESS)
        return Status;

    /* Try Apple Graphics Info if that fails */
    TRACE("Failed to detect GOP, trying Apple Graphics Info\n");
    Status = UefiInitializeAppleGraphics();
    if (Status == EFI_SUCCESS)
        return Status;

    /* We didn't find GOP or Apple Graphics Info, probably a UGA-only system:
     * the UI still needs a screen size, it just draws nothing */
    ERR("Cannot find framebuffer!\n");
    VidFbSetNoDisplay();
    FrameBufferData = NULL;
    VramAddress = 0;
    VramSize = 0;
    return Status;
}


VOID
UefiVideoClearScreen(UCHAR Attr)
{
    FbConsClearScreen(Attr);
}

VOID
UefiVideoPutChar(int Ch, UCHAR Attr, unsigned X, unsigned Y)
{
    FbConsPutChar(Ch, Attr, X, Y);
}

VOID
UefiVideoGetDisplaySize(PULONG Width, PULONG Height, PULONG Depth)
{
    FbConsGetDisplaySize(Width, Height, Depth);
}

/*
 * [Display] DisplayMode of freeldr.ini, read before the UI starts:
 * "WIDTHxHEIGHT" (an optional "xBPP" is ignored: the console draws in 32 bits)
 * or "GOPn", a mode number of the firmware's list. The mode stays for the
 * whole boot: it is the one the kernel's framebuffer drivers get.
 */
VIDEODISPLAYMODE
UefiVideoSetDisplayMode(PCSTR DisplayMode, BOOLEAN Init)
{
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info;
    ULONG Width = 0, Height = 0;
    UINT32 Mode = GOP_NO_MODE;
    PCHAR End;

    /* We only have one mode, semi-text: just pick the GOP mode it is drawn in */
    if (!Init || !DisplayMode || !*DisplayMode || !UefiGop)
        return VideoTextMode;

    if (_strnicmp(DisplayMode, "GOP", 3) == 0)
    {
        Mode = strtoul(DisplayMode + 3, &End, 10);
        Info = (End != DisplayMode + 3) ? UefiGopQueryMode(Mode) : NULL;
        if (!Info || !UefiGopIsModeUsable(Info))
            Mode = GOP_NO_MODE;
    }
    else
    {
        Width = strtoul(DisplayMode, &End, 10);
        if ((End != DisplayMode) && ((*End == 'x') || (*End == 'X')))
            Height = strtoul(End + 1, &End, 10);
        if ((Width != 0) && (Height != 0))
            Mode = UefiGopFindMode(Width, Height);
    }

    if (Mode == GOP_NO_MODE)
    {
        ERR("DisplayMode '%s': no such usable GOP mode, keeping %lux%lu\n", DisplayMode,
            FrameBufferData ? FrameBufferData->ScreenWidth : 0,
            FrameBufferData ? FrameBufferData->ScreenHeight : 0);
#if DBG
        UefiGopTraceModes(TRUE);
#endif
        return VideoTextMode;
    }

    TRACE("DisplayMode '%s': GOP mode %lu\n", DisplayMode, Mode);
    UefiGopSetMode(Mode);
    UefiInitializeBgrtLogo();
    return VideoTextMode;
}

ULONG
UefiVideoGetBufferSize(VOID)
{
    return FbConsGetBufferSize();
}

VOID
UefiVideoCopyOffScreenBufferToVRAM(PVOID Buffer)
{
    FbConsCopyOffScreenBufferToVRAM(Buffer);
    UefiDrawBgrtLogo();
}

VOID
UefiVideoSetTextCursorPosition(UCHAR X, UCHAR Y)
{
    /* We don't have a cursor yet */
}

VOID
UefiVideoHideShowTextCursor(BOOLEAN Show)
{
    /* We don't have a cursor yet */
}

BOOLEAN
UefiVideoIsPaletteFixed(VOID)
{
    return 0;
}

VOID
UefiVideoSetPaletteColor(UCHAR Color, UCHAR Red,
                         UCHAR Green, UCHAR Blue)
{
    /* Not supported */
}

VOID
UefiVideoGetPaletteColor(UCHAR Color, UCHAR* Red,
                         UCHAR* Green, UCHAR* Blue)
{
    /* Not supported */
}
