/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the renderer of ink
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define SIZE 200

static HDC hdc;
static DWORD *bits;
static IInkRenderer *renderer;
static IInkDisp *ink;

/* Pixels to ink units */
static LONG Units(int pixels)
{
    return MulDiv(pixels, 2540, GetDeviceCaps(hdc, LOGPIXELSX));
}

static void Fill(DWORD color)
{
    int i;

    GdiFlush();
    for (i = 0; i < SIZE * SIZE; i++) bits[i] = color;
}

static DWORD Pixel(int x, int y)
{
    GdiFlush();
    return bits[y * SIZE + x] & 0xffffff;
}

static int CountOther(DWORD color)
{
    int i, n = 0;

    GdiFlush();
    for (i = 0; i < SIZE * SIZE; i++) n += (bits[i] & 0xffffff) != color;
    return n;
}

/* A line between two pixels */
static IInkStrokeDisp *Line(int x1, int y1, int x2, int y2)
{
    LONG values[4];

    values[0] = Units(x1);
    values[1] = Units(y1);
    values[2] = Units(x2);
    values[3] = Units(y2);
    return NewStroke(ink, values, 4);
}

static IInkDrawingAttributes *Pen(COLORREF color, int pixels)
{
    IInkDrawingAttributes *attrs = NULL;

    Create(&CLSID_InkDrawingAttributes, &IID_IInkDrawingAttributes, (void **)&attrs);
    IInkDrawingAttributes_put_Color(attrs, color);
    IInkDrawingAttributes_put_Width(attrs, (float)Units(pixels));
    IInkDrawingAttributes_put_Height(attrs, (float)Units(pixels));
    return attrs;
}

static void Draw(IInkStrokeDisp *stroke, IInkDrawingAttributes *attrs, const char *what)
{
    HRESULT hr = IInkRenderer_DrawStroke(renderer, (LONG_PTR)hdc, stroke, attrs);
    ok(hr == S_OK, "%s: 0x%08lx\n", what, hr);
}

static void Test_Measure(void)
{
    static const LONG points[] = { 0, 0, 20, 20 };
    IInkStrokeDisp *stroke = NewStroke(ink, points, 4);
    IInkTransform *transform;
    IInkRectangle *rect;
    IInkStrokes *strokes;
    RECT r;
    HRESULT hr;

    /* The numbers of the public documentation: pen 53, scale 50, points in (0,0)-(1000,1000) */
    Create(&CLSID_InkTransform, &IID_IInkTransform, (void **)&transform);
    IInkTransform_ScaleTransform(transform, 50.0f, 50.0f);
    hr = IInkRenderer_SetViewTransform(renderer, transform);
    ok(hr == S_OK, "0x%08lx\n", hr);
    hr = IInkRenderer_MeasureStroke(renderer, stroke, NULL, &rect);
    ok(hr == S_OK, "0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        IInkRectangle_get_Data(rect, &r);
        ok(r.left == -1325 && r.top == -1325 && r.right == 2326 && r.bottom == 2326, "%ld,%ld,%ld,%ld\n", r.left, r.top, r.right, r.bottom);
        IInkRectangle_Release(rect);
    }

    /* The object transform moves the points and leaves the pen */
    IInkRenderer_SetObjectTransform(renderer, transform);
    IInkRenderer_SetViewTransform(renderer, NULL);
    IInkDisp_get_Strokes(ink, &strokes);
    hr = IInkRenderer_Measure(renderer, strokes, &rect);
    ok(hr == S_OK, "0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        IInkRectangle_get_Data(rect, &r);
        ok(r.left == -26 && r.top == -26 && r.right == 1027 && r.bottom == 1027, "%ld,%ld,%ld,%ld\n", r.left, r.top, r.right, r.bottom);
        IInkRectangle_Release(rect);
    }
    IInkStrokes_Release(strokes);
    IInkRenderer_SetObjectTransform(renderer, NULL);
    IInkTransform_Release(transform);
    IInkDisp_DeleteStroke(ink, stroke);
    IInkStrokeDisp_Release(stroke);
}

static void Test_Convert(void)
{
    LONG dpi = GetDeviceCaps(hdc, LOGPIXELSX), x = dpi, y = -2 * dpi, i;
    VARIANT v;
    HRESULT hr;

    hr = IInkRenderer_PixelToInkSpace(renderer, (LONG_PTR)hdc, &x, &y);
    ok(hr == S_OK && x == 2540 && y == -5080, "0x%08lx: %ld,%ld\n", hr, x, y);
    IInkRenderer_ScaleTransform(renderer, 2.0f, 2.0f, VARIANT_TRUE);
    IInkRenderer_Move(renderer, 2540.0f, 0.0f);
    hr = IInkRenderer_InkSpaceToPixel(renderer, (LONG_PTR)hdc, &x, &y);
    ok(hr == S_OK && x == 3 * dpi && y == -4 * dpi, "0x%08lx: %ld,%ld\n", hr, x, y);
    hr = IInkRenderer_PixelToInkSpace(renderer, (LONG_PTR)hdc, &x, &y);
    ok(hr == S_OK && x == 2540 && y == -5080, "0x%08lx: %ld,%ld\n", hr, x, y);
    IInkRenderer_SetViewTransform(renderer, NULL);

    x = dpi;
    y = dpi * 3;
    {
        LONG values[2];
        values[0] = x;
        values[1] = y;
        v = LongArray(values, 2);
    }
    hr = IInkRenderer_PixelToInkSpaceFromPoints(renderer, (LONG_PTR)hdc, &v);
    ok(hr == S_OK, "0x%08lx\n", hr);
    i = 1;
    SafeArrayGetElement(V_ARRAY(&v), &i, &y);
    ok(y == 7620, "%ld\n", y);
    VariantClear(&v);

    hr = IInkRenderer_PixelToInkSpace(renderer, 0, &x, &y);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
}

static void Test_Draw(void)
{
    IInkStrokeDisp *line = Line(20, 100, 180, 100), *dot, *cross, *far_line;
    IInkDrawingAttributes *pen = Pen(RGB(255, 0, 0), 20);
    IInkTransform *transform;
    IInkStrokes *strokes;
    HRGN region;
    POINT org;
    DWORD inside, edge;
    int n, y;
    HRESULT hr;

    /* A red line, 20 pixels wide with round ends; the smoothed edge is between the colors */
    Fill(0xffffff);
    Draw(line, pen, "red line");
    ok(Pixel(100, 100) == 0xff0000, "Middle 0x%06lx\n", Pixel(100, 100));
    ok(Pixel(100, 92) == 0xff0000 && Pixel(100, 107) == 0xff0000, "0x%06lx 0x%06lx\n", Pixel(100, 92), Pixel(100, 107));
    ok(Pixel(100, 87) == 0xffffff && Pixel(100, 112) == 0xffffff, "0x%06lx 0x%06lx\n", Pixel(100, 87), Pixel(100, 112));
    ok(Pixel(12, 100) == 0xff0000 && Pixel(8, 100) == 0xffffff, "0x%06lx 0x%06lx\n", Pixel(12, 100), Pixel(8, 100));
    ok(Pixel(12, 92) == 0xffffff, "The end is not round: 0x%06lx\n", Pixel(12, 92));

    /* The square tip has corners */
    IInkDrawingAttributes_put_PenTip(pen, IPT_Rectangle);
    Fill(0xffffff);
    Draw(line, pen, "square tip");
    ok(Pixel(12, 92) == 0xff0000, "0x%06lx\n", Pixel(12, 92));
    IInkDrawingAttributes_put_PenTip(pen, IPT_Ball);

    /* A line that is not level has steps of coverage, and none without smoothing */
    cross = Line(20, 20, 180, 60);
    Fill(0xffffff);
    Draw(cross, pen, "smooth");
    for (n = 0, y = 0; y < SIZE; y++) n += Pixel(100, y) != 0xffffff && Pixel(100, y) != 0xff0000;
    ok(n > 0, "No smoothed pixel\n");
    IInkDrawingAttributes_put_AntiAliased(pen, VARIANT_FALSE);
    Fill(0xffffff);
    Draw(cross, pen, "not smooth");
    ok(Pixel(100, 40) == 0xff0000, "0x%06lx\n", Pixel(100, 40));
    for (n = 0, y = 0; y < SIZE; y++) n += Pixel(100, y) != 0xffffff && Pixel(100, y) != 0xff0000;
    ok(n == 0, "%d smoothed pixels\n", n);
    IInkDrawingAttributes_put_AntiAliased(pen, VARIANT_TRUE);
    IInkStrokeDisp_Release(cross);

    /* A stroke that covers itself is one layer of transparent ink */
    {
        LONG values[6];
        values[0] = Units(20);
        values[1] = values[3] = values[5] = Units(100);
        values[2] = Units(180);
        values[4] = Units(100);
        cross = NewStroke(ink, values, 6);
    }
    IInkDrawingAttributes_put_Transparency(pen, 128);
    Fill(0xffffff);
    Draw(cross, pen, "transparent");
    inside = Pixel(60, 100);
    edge = Pixel(140, 100);
    ok(inside == edge && (inside & 0xff) > 0x60 && (inside & 0xff) < 0xa0 && (inside >> 16) == 0xff, "0x%06lx 0x%06lx\n", inside, edge);
    IInkDrawingAttributes_put_Transparency(pen, 0);

    /* The highlighter: a raster operation, applied once as well */
    IInkDrawingAttributes_put_RasterOperation(pen, IRO_MaskPen);
    IInkDrawingAttributes_put_Color(pen, RGB(255, 255, 0));
    Fill(0x00ffff);
    Draw(cross, pen, "highlighter");
    ok(Pixel(140, 100) == 0x00ff00, "0x%06lx\n", Pixel(140, 100));
    ok(Pixel(140, 80) == 0x00ffff, "0x%06lx\n", Pixel(140, 80));
    IInkDrawingAttributes_put_RasterOperation(pen, IRO_XOrPen);
    Fill(0);
    Draw(cross, pen, "xor");
    ok(Pixel(140, 100) == 0xffff00 && Pixel(60, 100) == 0xffff00, "0x%06lx 0x%06lx\n", Pixel(140, 100), Pixel(60, 100));
    IInkDrawingAttributes_put_RasterOperation(pen, IRO_CopyPen);
    IInkDrawingAttributes_put_Color(pen, RGB(255, 0, 0));
    IInkStrokeDisp_Release(cross);

    /* One point is a dot */
    {
        LONG values[2];
        values[0] = values[1] = Units(50);
        dot = NewStroke(ink, values, 2);
    }
    Fill(0xffffff);
    Draw(dot, pen, "dot");
    ok(Pixel(50, 50) == 0xff0000 && Pixel(50, 65) == 0xffffff && Pixel(65, 50) == 0xffffff, "0x%06lx\n", Pixel(50, 50));
    IInkStrokeDisp_Release(dot);

    /* Without a pen of the caller the stroke has its own; a thin pen is still seen */
    Fill(0xffffff);
    Draw(line, NULL, "own pen");
    ok(CountOther(0xffffff) >= 160, "%d pixels\n", CountOther(0xffffff));
    IInkDrawingAttributes_put_Width(pen, 0.0f);
    Fill(0xffffff);
    Draw(line, pen, "thin pen");
    ok(CountOther(0xffffff) >= 160, "%d pixels\n", CountOther(0xffffff));
    IInkDrawingAttributes_put_Width(pen, (float)Units(20));

    /* The clip region holds, and the origins of the caller do not move the ink but are there afterwards */
    region = CreateRectRgn(0, 0, 100, SIZE);
    SelectClipRgn(hdc, region);
    SetViewportOrgEx(hdc, 30, 40, NULL);
    SetWindowOrgEx(hdc, 5, 6, NULL);
    Fill(0xffffff);
    Draw(line, pen, "clip and origins");
    ok(Pixel(60, 100) == 0xff0000 && Pixel(110, 100) == 0xffffff, "0x%06lx 0x%06lx\n", Pixel(60, 100), Pixel(110, 100));
    GetViewportOrgEx(hdc, &org);
    ok(org.x == 30 && org.y == 40, "%ld,%ld\n", org.x, org.y);
    GetWindowOrgEx(hdc, &org);
    ok(org.x == 5 && org.y == 6, "%ld,%ld\n", org.x, org.y);
    SetViewportOrgEx(hdc, 0, 0, NULL);
    SetWindowOrgEx(hdc, 0, 0, NULL);
    SelectClipRgn(hdc, NULL);
    DeleteObject(region);

    /* The view moves and scales points and pen */
    Create(&CLSID_InkTransform, &IID_IInkTransform, (void **)&transform);
    IInkTransform_SetTransform(transform, 0.5f, 0.0f, 0.0f, 0.5f, 0.0f, (float)Units(20));
    IInkRenderer_SetViewTransform(renderer, transform);
    Fill(0xffffff);
    Draw(line, pen, "view");
    ok(Pixel(50, 70) == 0xff0000 && Pixel(50, 73) == 0xff0000 && Pixel(50, 77) == 0xffffff && Pixel(100, 70) == 0xffffff,
       "0x%06lx 0x%06lx 0x%06lx 0x%06lx\n", Pixel(50, 70), Pixel(50, 73), Pixel(50, 77), Pixel(100, 70));
    IInkRenderer_SetViewTransform(renderer, NULL);
    IInkTransform_Release(transform);

    /* A line far beyond both sides still crosses the picture */
    {
        LONG values[4] = { -1000000000, 0, 1000000000, 0 };
        values[1] = values[3] = Units(100);
        far_line = NewStroke(ink, values, 4);
    }
    Fill(0xffffff);
    Draw(far_line, pen, "far line");
    ok(Pixel(0, 100) == 0xff0000 && Pixel(SIZE - 1, 100) == 0xff0000 && Pixel(100, 120) == 0xffffff, "0x%06lx 0x%06lx 0x%06lx\n",
       Pixel(0, 100), Pixel(SIZE - 1, 100), Pixel(100, 120));
    IInkDrawingAttributes_put_RasterOperation(pen, IRO_MaskPen);
    Fill(0xffffff);
    Draw(far_line, pen, "far line, plain");
    ok(Pixel(0, 100) == 0xff0000 && Pixel(SIZE - 1, 100) == 0xff0000 && Pixel(100, 120) == 0xffffff, "0x%06lx 0x%06lx 0x%06lx\n",
       Pixel(0, 100), Pixel(SIZE - 1, 100), Pixel(100, 120));
    IInkDisp_DeleteStroke(ink, far_line);
    IInkStrokeDisp_Release(far_line);
    /* From the lower left to the upper right corner, far beyond both */
    {
        LONG values[4] = { -1000000000, 1000000000, 1000000000, -1000000000 };
        values[1] += Units(SIZE);
        values[3] += Units(SIZE);
        far_line = NewStroke(ink, values, 4);
    }
    Fill(0xffffff);
    Draw(far_line, pen, "far diagonal, plain");
    ok(Pixel(10, 190) == 0xff0000 && Pixel(100, 100) == 0xff0000 && Pixel(190, 10) == 0xff0000, "0x%06lx 0x%06lx 0x%06lx\n",
       Pixel(10, 190), Pixel(100, 100), Pixel(190, 10));
    ok(Pixel(20, 20) == 0xffffff && Pixel(180, 180) == 0xffffff, "0x%06lx 0x%06lx\n", Pixel(20, 20), Pixel(180, 180));
    IInkDrawingAttributes_put_RasterOperation(pen, IRO_CopyPen);
    IInkDisp_DeleteStroke(ink, far_line);
    IInkStrokeDisp_Release(far_line);

    /* All strokes of the ink, with their own pens */
    hr = IInkStrokeDisp_putref_DrawingAttributes(line, pen);
    ok(hr == S_OK, "0x%08lx\n", hr);
    IInkDisp_get_Strokes(ink, &strokes);
    Fill(0xffffff);
    hr = IInkRenderer_Draw(renderer, (LONG_PTR)hdc, strokes);
    ok(hr == S_OK, "0x%08lx\n", hr);
    ok(Pixel(170, 94) == 0xff0000 && Pixel(100, 40) != 0xffffff, "0x%06lx 0x%06lx\n", Pixel(170, 94), Pixel(100, 40));
    hr = IInkRenderer_Draw(renderer, 0, strokes);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
    hr = IInkRenderer_Draw(renderer, (LONG_PTR)hdc, NULL);
    ok(FAILED(hr), "0x%08lx\n", hr);
    IInkStrokes_Release(strokes);

    IInkDrawingAttributes_Release(pen);
    IInkStrokeDisp_Release(line);
}

/* A slanted line with a round pen of 8 pixels at 96 dpi, and a dot: the pixels of each row */
static void Test_Shapes(void)
{
    static const struct { int y, x, count; } rows[] =
    {
        { 9, 10, 6 }, { 10, 9, 10 }, { 11, 9, 13 }, { 12, 9, 16 }, { 13, 9, 19 }, { 14, 9, 22 }, { 15, 10, 24 }, { 16, 12, 25 },
        { 17, 15, 25 }, { 18, 18, 25 }, { 19, 21, 25 }, { 20, 24, 25 }, { 21, 27, 25 }, { 22, 30, 25 }, { 23, 33, 25 }, { 24, 36, 25 },
        { 25, 39, 24 }, { 26, 42, 22 }, { 27, 45, 19 }, { 28, 48, 17 }, { 29, 51, 13 }, { 30, 54, 10 }, { 31, 57, 6 },
    };
    IInkStrokeDisp *line = Line(12, 12, 60, 28), *dot = Line(20, 20, 20, 20);
    IInkDrawingAttributes *pen = Pen(RGB(0, 0, 0), 8);
    int i, x, y, first, count, sum;

    if (GetDeviceCaps(hdc, LOGPIXELSX) != 96)
    {
        skip("Not 96 dpi\n");
        goto done;
    }
    IInkDrawingAttributes_put_AntiAliased(pen, VARIANT_FALSE);
    Fill(0xffffff);
    Draw(line, pen, "slanted line");
    for (i = 0; i < _countof(rows); i++)
    {
        for (x = 0, first = -1, count = 0; x < SIZE; x++)
        {
            if (Pixel(x, rows[i].y) == 0xffffff) continue;
            if (first < 0) first = x;
            count++;
        }
        ok(abs(first - rows[i].x) <= 1 && abs(count - rows[i].count) <= 1, "Row %d: %d pixels from %d, expected %d from %d\n",
           rows[i].y, count, first, rows[i].count, rows[i].x);
    }

    /* The middle of the smoothed dot is the middle of its pixel */
    IInkDrawingAttributes_put_AntiAliased(pen, VARIANT_TRUE);
    Fill(0xffffff);
    Draw(dot, pen, "dot");
    for (i = 0, sum = 0; i < SIZE * SIZE; i++) sum += 255 - (bits[i] & 0xff);
    ok(sum > 47 * 255 && sum < 53 * 255, "The dot covers %d hundredths of a pixel\n", sum * 100 / 255);
    for (i = -5; i <= 5; i++)
    {
        x = Pixel(20 + i, 20) & 0xff;
        y = Pixel(20, 20 + i) & 0xff;
        if (abs(i) <= 3)
            ok(x < 16 && y < 16, "Pixel %d: 0x%x and 0x%x\n", i, x, y);
        else if (abs(i) == 4)
            ok(x > 80 && x < 220 && y > 80 && y < 220, "Pixel %d: 0x%x and 0x%x\n", i, x, y);
        else
            ok(x == 0xff && y == 0xff, "Pixel %d: 0x%x and 0x%x\n", i, x, y);
    }

done:
    IInkDrawingAttributes_Release(pen);
    IInkDisp_DeleteStroke(ink, line);
    IInkDisp_DeleteStroke(ink, dot);
    IInkStrokeDisp_Release(line);
    IInkStrokeDisp_Release(dot);
}

static HRESULT SetView(float m11, float m12, float m21, float m22, float dx, float dy, BOOL object)
{
    IInkTransform *transform;
    HRESULT hr;

    Create(&CLSID_InkTransform, &IID_IInkTransform, (void **)&transform);
    hr = IInkTransform_SetTransform(transform, m11, m12, m21, m22, dx, dy);
    if (SUCCEEDED(hr))
        hr = object ? IInkRenderer_SetObjectTransform(renderer, transform) : IInkRenderer_SetViewTransform(renderer, transform);
    IInkTransform_Release(transform);
    return hr;
}

static void ResetViews(void)
{
    IInkRenderer_SetViewTransform(renderer, NULL);
    IInkRenderer_SetObjectTransform(renderer, NULL);
}

/* Nothing is drawn, and the device context is as before */
static void DrawNothing(IInkStrokeDisp *stroke, IInkDrawingAttributes *pen, HRESULT expected, const char *what)
{
    HGDIOBJ brush = GetCurrentObject(hdc, OBJ_BRUSH), gdipen = GetCurrentObject(hdc, OBJ_PEN), bitmap = GetCurrentObject(hdc, OBJ_BITMAP);
    POINT org;
    HRESULT hr;

    SetROP2(hdc, R2_NOTXORPEN);
    SetMapMode(hdc, MM_ANISOTROPIC);
    SetViewportOrgEx(hdc, 3, 4, NULL);
    Fill(0xffffff);
    hr = IInkRenderer_DrawStroke(renderer, (LONG_PTR)hdc, stroke, pen);
    ok(hr == expected, "%s: 0x%08lx\n", what, hr);
    ok(CountOther(0xffffff) == 0, "%s: %d pixels\n", what, CountOther(0xffffff));
    ok(GetROP2(hdc) == R2_NOTXORPEN, "%s: ROP %d\n", what, GetROP2(hdc));
    ok(GetMapMode(hdc) == MM_ANISOTROPIC, "%s: map mode %d\n", what, GetMapMode(hdc));
    GetViewportOrgEx(hdc, &org);
    ok(org.x == 3 && org.y == 4, "%s: %ld,%ld\n", what, org.x, org.y);
    ok(GetCurrentObject(hdc, OBJ_BRUSH) == brush && GetCurrentObject(hdc, OBJ_PEN) == gdipen &&
       GetCurrentObject(hdc, OBJ_BITMAP) == bitmap, "%s: other objects are selected\n", what);
    SetViewportOrgEx(hdc, 0, 0, NULL);
    SetMapMode(hdc, MM_TEXT);
    SetROP2(hdc, R2_COPYPEN);
}

/* Numbers beyond every surface: refused, or drawn without harm */
static void Test_Extremes(void)
{
    IInkStrokeDisp *line = Line(20, 100, 180, 100), *slant = Line(20, 60, 180, 140);
    IInkDrawingAttributes *pen = Pen(RGB(255, 0, 0), 20);
    IInkRectangle *rect;
    IInkTransform *transform;
    IInkStrokeDisp *zigzag;
    HRGN region;
    LONG x = 10, y = 10, values[400];
    char what[40];
    const float numbers[] = { 1e13f, 1e30f, FLOAT_INFINITE, FLOAT_NAN };
    float width;
    int i, tip;
    HRESULT hr;

    /* The objects take every number. Nothing is drawn, measured or converted with what is not finite or too large. */
    for (i = 0; i < _countof(numbers); i++)
    {
        for (tip = 0; tip < 5; tip++)
        {
            sprintf(what, "number %d, call %d", i, tip);
            if (tip == 0) hr = SetView(numbers[i], 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, FALSE);
            else if (tip == 1) hr = SetView(1.0f, 0.0f, 0.0f, 1.0f, 0.0f, numbers[i], TRUE);
            else if (tip == 2) hr = IInkRenderer_Move(renderer, numbers[i], 0.0f);
            else if (tip == 3) hr = IInkRenderer_Rotate(renderer, 10.0f, numbers[i], 0.0f);
            else hr = IInkRenderer_ScaleTransform(renderer, numbers[i], 1.0f, VARIANT_TRUE);
            ok(hr == S_OK, "%s: 0x%08lx\n", what, hr);
            DrawNothing(line, pen, E_INVALIDARG, what);
            hr = IInkRenderer_MeasureStroke(renderer, line, pen, &rect);
            ok(hr == E_INVALIDARG && !rect, "%s: 0x%08lx\n", what, hr);
            x = y = 10;
            hr = IInkRenderer_PixelToInkSpace(renderer, (LONG_PTR)hdc, &x, &y);
            ok(hr == E_INVALIDARG && x == 10 && y == 10, "%s: 0x%08lx %ld,%ld\n", what, hr, x, y);
            ResetViews();
        }
        Create(&CLSID_InkTransform, &IID_IInkTransform, (void **)&transform);
        hr = IInkTransform_put_eM11(transform, numbers[i]);
        ok(hr == S_OK, "%d: 0x%08lx\n", i, hr);
        IInkTransform_get_eM11(transform, &width);
        ok(!memcmp(&width, &numbers[i], sizeof(width)), "%d: another number\n", i);
        hr = IInkStrokeDisp_Transform(line, transform, VARIANT_TRUE);
        ok(hr == E_INVALIDARG, "%d: 0x%08lx\n", i, hr);
        IInkTransform_Release(transform);
    }
    hr = IInkRenderer_ScaleTransform(renderer, 0.0f, 1.0f, VARIANT_TRUE);
    ok(hr == E_INVALIDARG, "0x%08lx\n", hr);

    /* Two transforms that are fine, but not their product */
    hr = SetView(1e10f, 0.0f, 0.0f, 1e10f, 0.0f, 0.0f, FALSE);
    ok(hr == S_OK, "0x%08lx\n", hr);
    hr = SetView(1e10f, 0.0f, 0.0f, 1e10f, 0.0f, 0.0f, TRUE);
    ok(hr == S_OK, "0x%08lx\n", hr);
    DrawNothing(line, pen, E_INVALIDARG, "product");
    hr = IInkRenderer_MeasureStroke(renderer, line, pen, &rect);
    ok(hr == E_INVALIDARG && !rect, "0x%08lx\n", hr);
    hr = IInkRenderer_InkSpaceToPixel(renderer, (LONG_PTR)hdc, &x, &y);
    ok(hr == E_INVALIDARG && x == 10 && y == 10, "0x%08lx %ld,%ld\n", hr, x, y);
    ResetViews();

    /* Far to the right, to the left and below */
    SetView(1.0f, 0.0f, 0.0f, 1.0f, 1e12f, 0.0f, FALSE);
    DrawNothing(line, pen, S_OK, "far right");
    SetView(1.0f, 0.0f, 0.0f, 1.0f, -1e12f, 0.0f, FALSE);
    DrawNothing(line, pen, S_OK, "far left");
    IInkDrawingAttributes_put_RasterOperation(pen, IRO_MaskPen);
    SetView(1e6f, 0.0f, 0.0f, 1e6f, 0.0f, 1e12f, FALSE);
    DrawNothing(line, pen, S_OK, "far below");
    IInkDrawingAttributes_put_RasterOperation(pen, IRO_CopyPen);
    ResetViews();

    /* A pen that grows with each step gets too large, and covers everything before that */
    for (i = 0; i < 200; i++) IInkRenderer_ScaleTransform(renderer, 0.01f, 0.01f, VARIANT_FALSE);
    DrawNothing(line, pen, E_INVALIDARG, "too large a pen");
    SetView(1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, FALSE);
    for (i = 0; i < 3; i++) IInkRenderer_ScaleTransform(renderer, 0.01f, 0.01f, VARIANT_FALSE);
    IInkRenderer_ScaleTransform(renderer, 1000000.0f, 1000000.0f, VARIANT_TRUE);
    Fill(0xffffff);
    Draw(line, pen, "large pen");
    ok(CountOther(0xff0000) == 0, "%d pixels\n", CountOther(0xff0000));
    IInkDrawingAttributes_put_RasterOperation(pen, IRO_MaskPen);
    Fill(0xffffff);
    Draw(line, pen, "large pen, plain");
    ok(CountOther(0xff0000) == 0, "%d pixels\n", CountOther(0xff0000));
    IInkDrawingAttributes_put_RasterOperation(pen, IRO_CopyPen);
    ResetViews();

    /* The pen of a stroke does not leave its range either */
    Create(&CLSID_InkTransform, &IID_IInkTransform, (void **)&transform);
    IInkTransform_ScaleTransform(transform, 1e10f, 1e10f);
    {
        static const LONG origin[] = { 0, 0 };
        IInkStrokeDisp *dot = NewStroke(ink, origin, 2);
        hr = IInkStrokeDisp_Transform(dot, transform, VARIANT_TRUE);
        ok(hr == E_INVALIDARG, "0x%08lx\n", hr);
        hr = IInkStrokeDisp_Transform(dot, transform, VARIANT_FALSE);
        ok(hr == S_OK, "0x%08lx\n", hr);
        IInkDisp_DeleteStroke(ink, dot);
        /* A deleted stroke is not drawn */
        DrawNothing(dot, pen, S_OK, "deleted");
        IInkStrokeDisp_Release(dot);
    }
    IInkTransform_Release(transform);

    /* Outlines in every size and direction, smoothed or not: near points, far points and points on one line */
    for (i = 0; i < 200; i++)
    {
        values[2 * i] = i % 3 ? i * 7919 % 10007 * (i % 5 ? 1 : 200000) : i;
        values[2 * i + 1] = i % 3 ? i * 104729 % 10007 * (i % 7 ? 1 : -200000) : i;
    }
    zigzag = NewStroke(ink, values, 400);
    for (tip = 0; tip < 2; tip++)
    {
        IInkDrawingAttributes_put_PenTip(pen, tip ? IPT_Rectangle : IPT_Ball);
        for (i = 0; i < 12; i++)
        {
            static const float scales[] = { 1e-9f, 1e-3f, 0.37f, 1.0f, 1234.5f, 1e9f };
            float s = scales[i % 6];
            IInkDrawingAttributes_put_RasterOperation(pen, i < 6 ? IRO_CopyPen : IRO_MaskPen);
            SetView(s, s * 0.3f, -s * 0.7f, s, (float)i, 3.0f, FALSE);
            Fill(0xffffff);
            sprintf(what, "outline, tip %d, step %d", tip, i);
            Draw(zigzag, pen, what);
        }
    }
    IInkDrawingAttributes_put_RasterOperation(pen, IRO_CopyPen);
    IInkDrawingAttributes_put_PenTip(pen, IPT_Ball);
    IInkDisp_DeleteStroke(ink, zigzag);
    IInkStrokeDisp_Release(zigzag);

    /* A transform without area: a dot of the thinnest pen */
    hr = SetView(0.0f, 0.0f, 0.0f, 0.0f, (float)Units(50), (float)Units(50), FALSE);
    ok(hr == S_OK, "0x%08lx\n", hr);
    Fill(0xffffff);
    Draw(slant, pen, "no area");
    ok(CountOther(0xffffff) >= 1 && CountOther(0xffffff) <= 9, "%d pixels\n", CountOther(0xffffff));
    x = y = 10;
    hr = IInkRenderer_PixelToInkSpace(renderer, (LONG_PTR)hdc, &x, &y);
    ok(hr == E_INVALIDARG && x == 10 && y == 10, "0x%08lx %ld,%ld\n", hr, x, y);
    ResetViews();

    /* Nothing of the surface is left by the clip region */
    region = CreateRectRgn(0, 0, 0, 0);
    SelectClipRgn(hdc, region);
    DrawNothing(line, pen, S_OK, "empty clip");
    SelectClipRgn(hdc, NULL);
    DeleteObject(region);

    IInkDisp_DeleteStroke(ink, line);
    IInkDisp_DeleteStroke(ink, slant);
    IInkDrawingAttributes_Release(pen);
    IInkStrokeDisp_Release(slant);
    IInkStrokeDisp_Release(line);
}

/* A long stroke does not take long */
static void Test_LongStroke(void)
{
    enum { COUNT = 20000 };
    LONG *values = HeapAlloc(GetProcessHeap(), 0, 2 * COUNT * sizeof(LONG));
    IInkStrokeDisp *stroke;
    DWORD start;
    int i;

    for (i = 0; i < COUNT; i++)
    {
        values[2 * i] = Units(10 + i % 180);
        values[2 * i + 1] = Units(10 + i / 180 % 180);
    }
    stroke = NewStroke(ink, values, 2 * COUNT);
    HeapFree(GetProcessHeap(), 0, values);
    Fill(0xffffff);
    start = GetTickCount();
    Draw(stroke, NULL, "long stroke");
    start = GetTickCount() - start;
    trace("%d points: %lu ms\n", COUNT, start);
    ok(start < 5000, "%lu ms\n", start);
    ok(CountOther(0xffffff) > 10000, "%d pixels\n", CountOther(0xffffff));
    IInkStrokeDisp_Release(stroke);
}

/* A stroke of very many points, nearly all of them outside, is drawn from its first to its last line */
static void Test_ManyPoints(void)
{
    enum { COUNT = 600000 };
    static const struct { int index, x, y; } visible[] =
    {
        { 1022, -1000, 100 }, { 1023, 20, 100 }, { 1024, 180, 100 }, { 1025, 1200, 100 }, { 1026, 1200, -1000 },
        { COUNT - 2, -1000, 150 }, { COUNT - 1, 1200, 150 }
    };
    IInkDrawingAttributes *pen = Pen(RGB(255, 0, 0), 10);
    IInkStrokeDisp *stroke = NULL;
    VARIANT data, none;
    LONG *values;
    HRESULT hr;
    int i;

    values = HeapAlloc(GetProcessHeap(), 0, 2 * COUNT * sizeof(LONG));
    ok(values != NULL, "No memory\n");
    if (!values)
        return;
    for (i = 0; i < 2 * COUNT; i++)
        values[i] = Units(-1000);
    for (i = 0; i < (int)(sizeof(visible) / sizeof(visible[0])); i++)
    {
        values[2 * visible[i].index] = Units(visible[i].x);
        values[2 * visible[i].index + 1] = Units(visible[i].y);
    }
    stroke = NewStroke(ink, values, 2 * COUNT);
    HeapFree(GetProcessHeap(), 0, values);

    for (i = 0; i < 2; i++)
    {
        IInkDrawingAttributes_put_RasterOperation(pen, i ? IRO_MaskPen : IRO_CopyPen);
        Fill(0xffffff);
        Draw(stroke, pen, i ? "many points, plain" : "many points");
        ok(Pixel(5, 100) == 0xff0000 && Pixel(100, 100) == 0xff0000 && Pixel(190, 100) == 0xff0000, "%d: 0x%06lx 0x%06lx 0x%06lx\n",
           i, Pixel(5, 100), Pixel(100, 100), Pixel(190, 100));
        ok(Pixel(100, 150) == 0xff0000, "%d: 0x%06lx\n", i, Pixel(100, 150));
        ok(Pixel(100, 125) == 0xffffff && Pixel(100, 50) == 0xffffff, "%d: 0x%06lx 0x%06lx\n", i, Pixel(100, 125), Pixel(100, 50));
    }
    IInkDrawingAttributes_Release(pen);
    IInkDisp_DeleteStroke(ink, stroke);
    IInkStrokeDisp_Release(stroke);

    /* Even more points: a whole stroke or none */
    VariantInit(&none);
    V_VT(&data) = VT_ARRAY | VT_I4;
    V_ARRAY(&data) = SafeArrayCreateVector(VT_I4, 0, 0x01000002);
    if (!V_ARRAY(&data))
    {
        skip("No memory for the points\n");
        return;
    }
    stroke = NULL;
    hr = IInkDisp_CreateStroke(ink, data, none, &stroke);
    if (SUCCEEDED(hr))
    {
        LONG count = 0;
        IInkStrokeDisp_get_PacketCount(stroke, &count);
        ok(count == 0x00800001, "%ld points\n", count);
        IInkDisp_DeleteStroke(ink, stroke);
        IInkStrokeDisp_Release(stroke);
    }
    else
    {
        ok(stroke == NULL, "0x%08lx, but a stroke\n", hr);
    }
    VariantClear(&data);
}

START_TEST(InkRenderer)
{
    HIGHCONTRASTW contrast;
    BITMAPINFO bmi;
    HBITMAP bitmap;
    HGDIOBJ old;
    HRESULT hr;

    CoInitialize(NULL);
    hr = Create(&CLSID_InkRenderer, &IID_IInkRenderer, (void **)&renderer);
    ok(hr == S_OK, "InkRenderer: 0x%08lx\n", hr);
    if (SUCCEEDED(hr)) hr = Create(&CLSID_InkDisp, &IID_IInkDisp, (void **)&ink);
    if (SUCCEEDED(hr))
    {
        memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
        bmi.bmiHeader.biWidth = SIZE;
        bmi.bmiHeader.biHeight = -SIZE;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        hdc = CreateCompatibleDC(NULL);
        bitmap = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
        old = SelectObject(hdc, bitmap);

        Test_Measure();
        Test_Convert();
        /* With a high contrast scheme all ink has the color of window text */
        contrast.cbSize = sizeof(contrast);
        if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) && (contrast.dwFlags & HCF_HIGHCONTRASTON))
        {
            skip("The colors of ink are not used with high contrast\n");
        }
        else
        {
            Test_Shapes();
            Test_Draw();
            Test_Extremes();
            Test_ManyPoints();
        }
        Test_LongStroke();

        SelectObject(hdc, old);
        DeleteObject(bitmap);
        DeleteDC(hdc);
        ok(IInkDisp_Release(ink) == 0, "The ink stays\n");
        ok(IInkRenderer_Release(renderer) == 0, "The renderer stays\n");
    }
    CoUninitialize();
}
