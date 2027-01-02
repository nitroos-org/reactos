
#define STANDALONE
#include <apitest.h>

extern void func_AddFontMemResourceEx(void);
extern void func_AddFontResource(void);
extern void func_AddFontResourceEx(void);
extern void func_AlphaBlendWide(void);
extern void func_ArcFullSweep(void);
extern void func_AngleArcPixels(void);
extern void func_AngleArcScaled(void);
extern void func_ArcFlipDirection(void);
extern void func_ArcHugeBox(void);
extern void func_ArcToPosition(void);
extern void func_BeginPath(void);
extern void func_BezierExtremeCoords(void);
extern void func_BitBltBrushOrigin(void);
extern void func_BitBltPointer(void);
extern void func_BitmapSizeOverflow(void);
extern void func_BlitSourceOutside(void);
extern void func_ClipExtremeCoords(void);
extern void func_LineToHugeCoordinate(void);
extern void func_LineRop2(void);
extern void func_LineRop2Formats(void);
extern void func_CombineRgn(void);
extern void func_CombineTransform(void);
extern void func_Dib4bppOddLeft(void);
extern void func_DIBSectionLifetime(void);
extern void func_DIBSectionMany(void);
extern void func_CreateBitmap(void);
extern void func_CreateBitmapIndirect(void);
extern void func_CreateCompatibleBitmap(void);
extern void func_CreateCompatibleDC(void);
extern void func_CreateDIBitmap(void);
extern void func_ColorSpace(void);
extern void func_CreateDIBPatternBrush(void);
extern void func_CreateDIBSection(void);
extern void func_DIBSectionCallerSection(void);
extern void func_DeletePalette(void);
extern void func_ResetDC(void);
extern void func_ResizePalette(void);
extern void func_CreateFont(void);
extern void func_CreateFontIndirect(void);
extern void func_CreateFontLongName(void);
extern void func_CreateIconIndirect(void);
extern void func_CreatePen(void);
extern void func_CreateRectRgn(void);
extern void func_DIBSectionReserveImage(void);
extern void func_D3DKMTCheckOcclusion(void);
extern void func_D3DKMTCreateDCFromMemory(void);
extern void func_D3DKMTEnumAdapters2(void);
extern void func_D3DKMTWow64Thunks(void);
extern void func_DcAttrPool(void);
extern void func_DcMiterLimit(void);
extern void func_DevmodeAllocFailure(void);
extern void func_DPtoLP(void);
extern void func_DrawNestedPrimitives(void);
extern void func_EllipseFilled(void);
extern void func_EllipseThin(void);
extern void func_EmulatedBoldWidths(void);
extern void func_EngAcquireSemaphore(void);
extern void func_EngCreateSemaphore(void);
extern void func_EngReleaseSemaphore(void);
extern void func_EmfFontRecord(void);
extern void func_EmfDrawRecords(void);
extern void func_EmfPatternBrush(void);
extern void func_EmfObjectRecords(void);
extern void func_EmfPenRecord(void);
extern void func_EmfPlaybackDcState(void);
extern void func_EmfRegionRecords(void);
extern void func_EnumFontFamilies(void);
extern void func_EnumFontFamiliesArial(void);
extern void func_EnumFontFamiliesSize(void);
extern void func_ExactWidths(void);
extern void func_ExcludeClipRect(void);
extern void func_ExtCreatePen(void);
extern void func_ExtCreateRegion(void);
extern void func_ExtCreateRegionList(void);
extern void func_FontCharsetFallback(void);
extern void func_FontFaceNameLength(void);
extern void func_FontLinkCJK(void);
extern void func_FontFileMemFailure(void);
extern void func_FontNameAllocFailure(void);
extern void func_FontNullLifetime(void);
extern void func_FontRequestState(void);
extern void func_FontSizeRace(void);
extern void func_FillRgnAfterSelect(void);
extern void func_FillRgnPaletteRefs(void);
extern void func_FontTableMetrics(void);
extern void func_FrameRgn(void);
extern void func_FreeTypeAllocFailure(void);
extern void func_GdiConvertBitmap(void);
extern void func_GdiConvertBrush(void);
extern void func_GdiConvertDC(void);
extern void func_GdiConvertFont(void);
extern void func_GdiConvertPalette(void);
extern void func_GdiConvertRegion(void);
extern void func_GdiDeleteLocalDC(void);
extern void func_GdiDrawStream(void);
extern void func_GdiInputContracts(void);
extern void func_GdiBatchDcGone(void);
extern void func_GdiBatchFlush(void);
extern void func_OneBppEdges(void);
extern void func_PatternBrushDirection(void);
extern void func_SaveDcDibSection(void);
extern void func_ProbeFollowupsGdi(void);
extern void func_GdiPrinterFile(void);
extern void func_GdiGetCharDimensions(void);
extern void func_GdiGetLocalBrush(void);
extern void func_GdiGetLocalDC(void);
extern void func_GdiReleaseLocalDC(void);
extern void func_GdiSetAttrs(void);
extern void func_GetCharABCWidthsI(void);
extern void func_GetCharWidth(void);
extern void func_GetCharWidthRangeA(void);
extern void func_ExtTextOutMono(void);
extern void func_ExtTextOutW(void);
extern void func_FloodFillArea(void);
extern void func_FloodFillWindow(void);
extern void func_GetClipBox(void);
extern void func_GetNearestColor(void);
extern void func_GetClipRgn(void);
extern void func_GetCurrentObject(void);
extern void func_GetDIBColorTable(void);
extern void func_GetDIBits(void);
extern void func_GdiRealizationInfo(void);
extern void func_GetFontFileInfo(void);
extern void func_GetFontResourceInfoW(void);
extern void func_GetGlyphIndices(void);
extern void func_GetGlyphOutline(void);
extern void func_GetGlyphOutlineAdvance(void);
extern void func_GetGlyphOutlineEnlarged(void);
extern void func_GetObject(void);
extern void func_GetPathMapping(void);
extern void func_GetPixel(void);
extern void func_GetPathPolyline(void);
extern void func_GetRandomRgn(void);
extern void func_GetStockObject(void);
extern void func_GetTextExtentExPoint(void);
extern void func_TahomaWidths(void);
extern void func_TextClipped(void);
extern void func_TextGlyphGap(void);
extern void func_SmoothedLetterPlace(void);
extern void func_GetCharPlacementReorder(void);
extern void func_GetTextExtentKerning(void);
extern void func_GetTextExtentQuality(void);
extern void func_GetTextFace(void);
extern void func_GetTextMetrics(void);
extern void func_GlyphCacheLarge(void);
extern void func_GradientFill(void);
extern void func_HotPatchEntry(void);
extern void func_LPtoDP(void);
extern void func_LineDashDirection(void);
extern void func_LineDashGaps(void);
extern void func_LineHugeCoords(void);
extern void func_LineToMetafileDC(void);
extern void func_MappedTextCompatible(void);
extern void func_TextMappedClearType(void);
extern void func_MaskBlt(void);
extern void func_MetafileColorTable(void);
extern void func_MetafileFontName(void);
extern void func_NaturalWidths(void);
extern void func_NtGdiAddFontResource(void);
extern void func_NextBand(void);
extern void func_OffsetClipRgn(void);
extern void func_OffsetRgn(void);
extern void func_PaletteIndexBrush(void);
extern void func_PaletteIndexDcColors(void);
extern void func_PaintRgn(void);
extern void func_PathPointCounts(void);
extern void func_PatBlt(void);
extern void func_PenBrushes(void);
extern void func_DbgEscapePrivilege(void);
extern void func_DeleteSelectedFont(void);
extern void func_PatternBrushRealizeFailure(void);
extern void func_PaletteBrushNoEntries(void);
extern void func_PathAllocFailure(void);
extern void func_PathArcRobustness(void);
extern void func_PathPolyBezierTo(void);
extern void func_PolyDrawFigures(void);
extern void func_PolyPatBlt(void);
extern void func_PolygonRegionBound(void);
extern void func_ProcessSetupFailure(void);
extern void func_PolyFillMode(void);
extern void func_PolygonClipInvariance(void);
extern void func_Rectangle(void);
extern void func_RegionAllocFailClip(void);
extern void func_RegionAllocFailVis(void);
extern void func_RegionAllocFailCombine(void);
extern void func_RegionDataHeader(void);
extern void func_RegionFillBrushColors(void);
extern void func_RegionWorldTransform(void);
extern void func_RoundRectRgnCorners(void);
extern void func_RealizePalette(void);
extern void func_RemoveFontResourceEx(void);
extern void func_ScaleExtents(void);
extern void func_ScreenCopyFormats(void);
extern void func_SelectBitmapOwner(void);
extern void func_SelectClipRgnWindow(void);
extern void func_SelectObject(void);
extern void func_SetBoundsRect(void);
extern void func_SetBrushOrgEx(void);
extern void func_SetDCPenColor(void);
extern void func_SetDIBits(void);
extern void func_SetDIBitsCore(void);
extern void func_SetDIBitsToDevice(void);
extern void func_SetDIBitsToDeviceRle(void);
extern void func_SetLayout(void);
extern void func_SetLayoutDrawing(void);
extern void func_SetMapMode(void);
extern void func_SetPixel(void);
extern void func_SetSysColors(void);
extern void func_SetWindowExtEx(void);
extern void func_SetWorldTransform(void);
extern void func_ShapeFillRop2(void);
extern void func_ShapeRobustness(void);
extern void func_ShapesMetafileDC(void);
extern void func_ShapeTransform(void);
extern void func_TextOutLong(void);
extern void func_WidePen(void);
extern void func_WidePenBrush(void);
extern void func_WidePenShapes(void);
extern void func_WindowMemoryDC(void);
extern void func_SmallFontsWidth(void);
extern void func_StretchBlt(void);
extern void func_UniscribeForwarders(void);
extern void func_UnknownFaceName(void);
extern void func_TextOutPosition(void);
extern void func_TextTransform(void);
extern void func_ThreadContextGdi(void);
extern void func_TransformPointsBadPointer(void);
extern void func_TransformPointsIdentityHistory(void);
extern void func_TranslateCharsetInfo(void);
extern void func_TransparentBltMono(void);
extern void func_WmfDrawRecords(void);
extern void func_CreateHalftonePalette(void);

const struct test winetest_testlist[] =
{
    { "AddFontMemResourceEx", func_AddFontMemResourceEx },
    { "AddFontResource", func_AddFontResource },
    { "AddFontResourceEx", func_AddFontResourceEx },
    { "AlphaBlendWide", func_AlphaBlendWide },
    { "ArcFullSweep", func_ArcFullSweep },
    { "AngleArcPixels", func_AngleArcPixels },
    { "AngleArcScaled", func_AngleArcScaled },
    { "ArcFlipDirection", func_ArcFlipDirection },
    { "ArcHugeBox", func_ArcHugeBox },
    { "ArcToPosition", func_ArcToPosition },
    { "BeginPath", func_BeginPath },
    { "BezierExtremeCoords", func_BezierExtremeCoords },
    { "BitBltBrushOrigin", func_BitBltBrushOrigin },
    { "BitBltPointer", func_BitBltPointer },
    { "BitmapSizeOverflow", func_BitmapSizeOverflow },
    { "BlitSourceOutside", func_BlitSourceOutside },
    { "ClipExtremeCoords", func_ClipExtremeCoords },
    { "LineToHugeCoordinate", func_LineToHugeCoordinate },
    { "LineRop2", func_LineRop2 },
    { "LineRop2Formats", func_LineRop2Formats },
    { "CombineRgn", func_CombineRgn },
    { "CombineTransform", func_CombineTransform },
    { "Dib4bppOddLeft", func_Dib4bppOddLeft },
    { "DIBSectionLifetime", func_DIBSectionLifetime },
    { "DIBSectionMany", func_DIBSectionMany },
    { "CreateBitmap", func_CreateBitmap },
    { "CreateBitmapIndirect", func_CreateBitmapIndirect },
    { "CreateCompatibleBitmap", func_CreateCompatibleBitmap },
    { "CreateCompatibleDC", func_CreateCompatibleDC },
    { "CreateDIBitmap", func_CreateDIBitmap },
    { "ColorSpace", func_ColorSpace },
    { "CreateDIBPatternBrush", func_CreateDIBPatternBrush },
    { "CreateDIBSection", func_CreateDIBSection },
    { "DIBSectionCallerSection", func_DIBSectionCallerSection },
    { "DeletePalette", func_DeletePalette },
    { "ResetDC", func_ResetDC },
    { "ResizePalette", func_ResizePalette },
    { "CreateFont", func_CreateFont },
    { "CreateFontIndirect", func_CreateFontIndirect },
    { "CreateFontLongName", func_CreateFontLongName },
    { "CreateIconIndirect", func_CreateIconIndirect },
    { "CreatePen", func_CreatePen },
    { "CreateRectRgn", func_CreateRectRgn },
    { "DIBSectionReserveImage", func_DIBSectionReserveImage },
    { "D3DKMTCheckOcclusion", func_D3DKMTCheckOcclusion },
    { "D3DKMTCreateDCFromMemory", func_D3DKMTCreateDCFromMemory },
    { "D3DKMTEnumAdapters2", func_D3DKMTEnumAdapters2 },
    { "D3DKMTWow64Thunks", func_D3DKMTWow64Thunks },
    { "DcAttrPool", func_DcAttrPool },
    { "DcMiterLimit", func_DcMiterLimit },
    { "DevmodeAllocFailure", func_DevmodeAllocFailure },
    { "DPtoLP", func_DPtoLP },
    { "DrawNestedPrimitives", func_DrawNestedPrimitives },
    { "EllipseFilled", func_EllipseFilled },
    { "EllipseThin", func_EllipseThin },
    { "EmulatedBoldWidths", func_EmulatedBoldWidths },
    { "EngAcquireSemaphore", func_EngAcquireSemaphore },
    { "EngCreateSemaphore", func_EngCreateSemaphore },
    { "EngReleaseSemaphore", func_EngReleaseSemaphore },
    { "EmfFontRecord", func_EmfFontRecord },
    { "EmfDrawRecords", func_EmfDrawRecords },
    { "EmfPatternBrush", func_EmfPatternBrush },
    { "EmfObjectRecords", func_EmfObjectRecords },
    { "EmfPenRecord", func_EmfPenRecord },
    { "EmfPlaybackDcState", func_EmfPlaybackDcState },
    { "EmfRegionRecords", func_EmfRegionRecords },
    { "EnumFontFamilies", func_EnumFontFamilies },
    { "EnumFontFamiliesArial", func_EnumFontFamiliesArial },
    { "EnumFontFamiliesSize", func_EnumFontFamiliesSize },
    { "ExactWidths", func_ExactWidths },
    { "ExcludeClipRect", func_ExcludeClipRect },
    { "ExtCreatePen", func_ExtCreatePen },
    { "ExtCreateRegion", func_ExtCreateRegion },
    { "ExtCreateRegionList", func_ExtCreateRegionList },
    { "FontCharsetFallback", func_FontCharsetFallback },
    { "FontFaceNameLength", func_FontFaceNameLength },
    { "FontLinkCJK", func_FontLinkCJK },
    { "FontFileMemFailure", func_FontFileMemFailure },
    { "FontNameAllocFailure", func_FontNameAllocFailure },
    { "FontNullLifetime", func_FontNullLifetime },
    { "FontRequestState", func_FontRequestState },
    { "FontSizeRace", func_FontSizeRace },
    { "FillRgnAfterSelect", func_FillRgnAfterSelect },
    { "FillRgnPaletteRefs", func_FillRgnPaletteRefs },
    { "FontTableMetrics", func_FontTableMetrics },
    { "FrameRgn", func_FrameRgn },
    { "FreeTypeAllocFailure", func_FreeTypeAllocFailure },
    { "GdiConvertBitmap", func_GdiConvertBitmap },
    { "GdiConvertBrush", func_GdiConvertBrush },
    { "GdiConvertDC", func_GdiConvertDC },
    { "GdiConvertFont", func_GdiConvertFont },
    { "GdiConvertPalette", func_GdiConvertPalette },
    { "GdiConvertRegion", func_GdiConvertRegion },
    { "GdiDeleteLocalDC", func_GdiDeleteLocalDC },
    { "GdiDrawStream", func_GdiDrawStream },
    { "GdiInputContracts", func_GdiInputContracts },
    { "GdiBatchDcGone", func_GdiBatchDcGone },
    { "GdiBatchFlush", func_GdiBatchFlush },
    { "OneBppEdges", func_OneBppEdges },
    { "PatternBrushDirection", func_PatternBrushDirection },
    { "SaveDcDibSection", func_SaveDcDibSection },
    { "ProbeFollowupsGdi", func_ProbeFollowupsGdi },
    { "GdiPrinterFile", func_GdiPrinterFile },
    { "GdiGetCharDimensions", func_GdiGetCharDimensions },
    { "GdiGetLocalBrush", func_GdiGetLocalBrush },
    { "GdiGetLocalDC", func_GdiGetLocalDC },
    { "GdiReleaseLocalDC", func_GdiReleaseLocalDC },
    { "GdiSetAttrs", func_GdiSetAttrs },
    { "GetCharABCWidthsI", func_GetCharABCWidthsI },
    { "GetCharWidth", func_GetCharWidth },
    { "GetCharWidthRangeA", func_GetCharWidthRangeA },
    { "ExtTextOutMono", func_ExtTextOutMono },
    { "ExtTextOutW", func_ExtTextOutW },
    { "FloodFillArea", func_FloodFillArea },
    { "FloodFillWindow", func_FloodFillWindow },
    { "GetClipBox", func_GetClipBox },
    { "GetNearestColor", func_GetNearestColor },
    { "GetClipRgn", func_GetClipRgn },
    { "GetCurrentObject", func_GetCurrentObject },
    { "GetDIBColorTable", func_GetDIBColorTable },
    { "GetDIBits", func_GetDIBits },
    { "GdiRealizationInfo", func_GdiRealizationInfo },
    { "GetFontFileInfo", func_GetFontFileInfo },
    { "GetFontResourceInfoW", func_GetFontResourceInfoW },
    { "GetGlyphIndices", func_GetGlyphIndices },
    { "GetGlyphOutline", func_GetGlyphOutline },
    { "GetGlyphOutlineAdvance", func_GetGlyphOutlineAdvance },
    { "GetGlyphOutlineEnlarged", func_GetGlyphOutlineEnlarged },
    { "GetPixel", func_GetPixel },
    { "GetObject", func_GetObject },
    { "GetPathMapping", func_GetPathMapping },
    { "GetRandomRgn", func_GetRandomRgn },
    { "GetPathPolyline", func_GetPathPolyline },
    { "GetStockObject", func_GetStockObject },
    { "GetTextExtentExPoint", func_GetTextExtentExPoint },
    { "TahomaWidths", func_TahomaWidths },
    { "TextClipped", func_TextClipped },
    { "TextGlyphGap", func_TextGlyphGap },
    { "SmoothedLetterPlace", func_SmoothedLetterPlace },
    { "GetCharPlacementReorder", func_GetCharPlacementReorder },
    { "GetTextExtentKerning", func_GetTextExtentKerning },
    { "GetTextExtentQuality", func_GetTextExtentQuality },
    { "GetTextMetrics", func_GetTextMetrics },
    { "GetTextFace", func_GetTextFace },
    { "GlyphCacheLarge", func_GlyphCacheLarge },
    { "GradientFill", func_GradientFill },
    { "HotPatchEntry", func_HotPatchEntry },
    { "LPtoDP", func_LPtoDP },
    { "LineDashDirection", func_LineDashDirection },
    { "LineDashGaps", func_LineDashGaps },
    { "LineHugeCoords", func_LineHugeCoords },
    { "LineToMetafileDC", func_LineToMetafileDC },
    { "MappedTextCompatible", func_MappedTextCompatible },
    { "TextMappedClearType", func_TextMappedClearType },
    { "MaskBlt", func_MaskBlt },
    { "MetafileColorTable", func_MetafileColorTable },
    { "MetafileFontName", func_MetafileFontName },
    { "NaturalWidths", func_NaturalWidths },
    { "NtGdiAddFontResource", func_NtGdiAddFontResource},
    { "NextBand", func_NextBand },
    { "OffsetClipRgn", func_OffsetClipRgn },
    { "OffsetRgn", func_OffsetRgn },
    { "PaletteIndexBrush", func_PaletteIndexBrush },
    { "PaletteIndexDcColors", func_PaletteIndexDcColors },
    { "PaintRgn", func_PaintRgn },
    { "PathPointCounts", func_PathPointCounts },
    { "PatBlt", func_PatBlt },
    { "PenBrushes", func_PenBrushes },
    { "DbgEscapePrivilege", func_DbgEscapePrivilege },
    { "DeleteSelectedFont", func_DeleteSelectedFont },
    { "PatternBrushRealizeFailure", func_PatternBrushRealizeFailure },
    { "PaletteBrushNoEntries", func_PaletteBrushNoEntries },
    { "PathAllocFailure", func_PathAllocFailure },
    { "PathArcRobustness", func_PathArcRobustness },
    { "PathPolyBezierTo", func_PathPolyBezierTo },
    { "PolyDrawFigures", func_PolyDrawFigures },
    { "PolyPatBlt", func_PolyPatBlt },
    { "PolygonRegionBound", func_PolygonRegionBound },
    { "ProcessSetupFailure", func_ProcessSetupFailure },
    { "PolyFillMode", func_PolyFillMode },
    { "PolygonClipInvariance", func_PolygonClipInvariance },
    { "Rectangle", func_Rectangle },
    { "RegionAllocFailClip", func_RegionAllocFailClip },
    { "RegionAllocFailVis", func_RegionAllocFailVis },
    { "RegionAllocFailCombine", func_RegionAllocFailCombine },
    { "RegionDataHeader", func_RegionDataHeader },
    { "RegionFillBrushColors", func_RegionFillBrushColors },
    { "RegionWorldTransform", func_RegionWorldTransform },
    { "RoundRectRgnCorners", func_RoundRectRgnCorners },
    { "RealizePalette", func_RealizePalette },
    { "RemoveFontResourceEx", func_RemoveFontResourceEx },
    { "ScaleExtents", func_ScaleExtents },
    { "ScreenCopyFormats", func_ScreenCopyFormats },
    { "SelectBitmapOwner", func_SelectBitmapOwner },
    { "SelectClipRgnWindow", func_SelectClipRgnWindow },
    { "SelectObject", func_SelectObject },
    { "SetBoundsRect", func_SetBoundsRect },
    { "SetBrushOrgEx", func_SetBrushOrgEx },
    { "SetDCPenColor", func_SetDCPenColor },
    { "SetDIBits", func_SetDIBits },
    { "SetDIBitsCore", func_SetDIBitsCore },
    { "SetDIBitsToDevice", func_SetDIBitsToDevice },
    { "SetDIBitsToDeviceRle", func_SetDIBitsToDeviceRle },
    { "SetLayout", func_SetLayout },
    { "SetLayoutDrawing", func_SetLayoutDrawing },
    { "SetMapMode", func_SetMapMode },
    { "SetPixel", func_SetPixel },
    { "SetSysColors", func_SetSysColors },
    { "SetWindowExtEx", func_SetWindowExtEx },
    { "SetWorldTransform", func_SetWorldTransform },
    { "ShapeFillRop2", func_ShapeFillRop2 },
    { "ShapeRobustness", func_ShapeRobustness },
    { "ShapesMetafileDC", func_ShapesMetafileDC },
    { "ShapeTransform", func_ShapeTransform },
    { "TextOutLong", func_TextOutLong },
    { "WidePen", func_WidePen },
    { "WidePenBrush", func_WidePenBrush },
    { "WidePenShapes", func_WidePenShapes },
    { "WindowMemoryDC", func_WindowMemoryDC },
    { "SmallFontsWidth", func_SmallFontsWidth },
    { "StretchBlt", func_StretchBlt },
    { "UniscribeForwarders", func_UniscribeForwarders },
    { "UnknownFaceName", func_UnknownFaceName },
    { "TextOutPosition", func_TextOutPosition },
    { "TextTransform", func_TextTransform },
    { "ThreadContextGdi", func_ThreadContextGdi },
    { "TransformPointsBadPointer", func_TransformPointsBadPointer },
    { "TransformPointsIdentityHistory", func_TransformPointsIdentityHistory },
    { "TranslateCharsetInfo", func_TranslateCharsetInfo },
    { "TransparentBltMono", func_TransparentBltMono },
    { "WmfDrawRecords", func_WmfDrawRecords },
    { "CreateHalftonePalette", func_CreateHalftonePalette },

    { 0, 0 }
};

