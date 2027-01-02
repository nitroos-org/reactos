/*
 * PROJECT:     NitroOS win32k
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Redirected window surfaces (fes/2026-11-09-win32k-redirected-window-surfaces.md)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * On amd64 every eligible top-level window draws into a surface of its own (its DCs and its children's DCs
 * select it, in window coordinates), and what it drew there is copied onto the screen through the window's
 * visible region when a DC is released or ends a paint, within a frame for DCs that stay in use, and all of
 * it when the window moved. Covered content is kept: GetDC/GetWindowDC of a covered window reads it, and
 * what a window uncovers is shown from the surfaces of the windows below without WM_PAINT (as on Windows
 * with desktop composition). There is no setting for it. i386 keeps drawing on the screen: the surfaces
 * (up to a quarter of RAM, at most 256 MB per session) do not fit the 32-bit kernel address space.
 *
 * Not redirected: the desktop window, message-only windows, hidden windows, windows past the memory
 * budget, layered windows that have had neither SetLayeredWindowAttributes nor UpdateLayeredWindow, the sheet of
 * glass (NitroSetWindowGlass; a window with a glass strip has a surface), and windows whose DC a process of a lower
 * integrity level took while that DC could not be made to copy into the surface (UserRedirLowerDraw, rare). They
 * draw on the screen as always. A process of a lower integrity level gets a screen DC of a window of a higher
 * one (it reads and draws what the screen shows): what that DC draws is copied from the screen into the window's
 * surface after each primitive (GreRedirMirrorDrawn).
 *
 * Composition of layered windows (gRedirCompose; the comments call it level 2, and the windows without it
 * level 1): a top-level window whose content UpdateLayeredWindow gives has a surface too (a "translucent"
 * record, bTrans), and what the screen shows where one of them is is built bottom up in a frame buffer from
 * the surfaces of the windows there (copied, or blended for the translucent ones) and copied to the screen in
 * one blit (RedirCompose). UpdateLayeredWindow replaces the surface content (premultiplied alpha), and GDI
 * drawing into such a window then shows nothing. Where a window below has no surface, the snapshot of the screen
 * that glassblt.c holds for the translucent window is the base of the blend
 * (RedirBackdropBelow). Where a window below was never drawn into its surface (it is new, or it grew, and has not
 * painted yet), the blend shows what is below that window (Blank).
 *
 * A window with a colour key of SetLayeredWindowAttributes paints itself into its surface like any other and is
 * composed too (bTrans and bKeyed): what is below it shows where its pixels have the key's colour, and where it has
 * not painted yet. The alpha it can have as well is applied with it.
 *
 * A window that has only an alpha of SetLayeredWindowAttributes is shown opaque. The sheet of glass is not composed.
 * The blending of both is in RedirLayerFor and redirgdi.c and is not reached. A layered window that has had neither
 * call is not shown (layered.c). With gRedirCompose FALSE no layered window has a surface, no colour key is applied,
 * and UpdateLayeredWindow blends once on the screen.
 *
 * Lifetime: a record lives while its window has it, a DCE is bound to it, or a DC object is bound to
 * it (cRefs). A DC holds a reference of its own from its binding until it is bound elsewhere or freed,
 * so a record is never freed while a DC can still mark it dirty, also after the DC's handle is gone (a
 * thread that still holds the DC frees it at its last unlock). A DC whose binding could not be changed
 * (another process draws with it) keeps its binding and is bound again later (windc.c,
 * DCE_REDIR_RETRY). The count changes atomically; a record is freed under the USER lock (when a DC
 * freed without it drops the last reference, the frame timer frees the record). The surface has no owner a process could match: only win32k reaches it,
 * by the pointer held here.
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserPainting);

#define REDIR_MAGIC 0x52444952 /* "RIDR" */

/*
 * What DCs drew since the last present, as a few rectangles (surface coordinates): text, lines and blits all over a
 * window are presented where they are, not as their bounding box (the frame of a window, a caret and a status bar).
 * A rectangle that lies inside another one or adds no area to it when merged is merged; when the list is full the
 * pair that wastes the least area is merged.
 */
#define REDIR_DIRTY_RECTS 8
typedef struct _REDIR_DIRTY
{
    ULONG c;
    RECTL rcBound;
    RECTL arc[REDIR_DIRTY_RECTS];
} REDIR_DIRTY, *PREDIR_DIRTY;

/*
 * The most rectangles that the drawn region of a see-through window has: a program can draw any number of separate
 * pixels, and every window below it works with a copy of the region. Beyond it the region is its bounding box.
 */
#define REDIR_DRAWN_RECTS 512

typedef struct _REDIR
{
    ULONG Magic;
    LIST_ENTRY Link;
    volatile LONG cRefs;    /* the window's while attached, one per bound DCE, one per bound DC object */
    LIST_ENTRY DeferLink;   /* in gRedirDeferred: the last reference went without the USER lock */
    PWND pwnd;              /* the top-level window; NULL once detached */
    PSURFACE psurf;         /* 32 bpp surface the size of the window rectangle; our reference */
    LONG cx, cy;
    SIZE_T cjBits;
    KSPIN_LOCK DirtyLock;
    REDIR_DIRTY DirtyRects; /* what DCs drew since the last present (surface coordinates), DirtyLock */
    REDIR_DIRTY LowCov;     /* where a mirror DC (a thread of a lower level) drew without the surface getting it (surface coordinates), DirtyLock */
    /* A WS_EX_TRANSPARENT window covers what is below it only where it was drawn (UserRedirCoverRgn) */
    PREGION Drawn;          /* where that is (surface coordinates); NULL: nowhere (USER lock) */
    REDIR_DIRTY LowDrawn;   /* what mirror DCs drew that is not in Drawn yet (surface coordinates; of any window), DirtyLock */
    BOOLEAN bSeeThrough;    /* the window had WS_EX_TRANSPARENT and lost it: it still covers only where it was drawn (USER lock) */
    PREGION RgnBefore;      /* while the window region changes: the old one (window coordinates); NULL: none (USER lock) */
    LONGLONG LastScroll;    /* performance counter at the last ScrollWindowEx release (USER lock) */
    LONGLONG HoldUntil;     /* during a burst of scrolls, releases present the window once per frame, until this time (USER lock) */
    LONGLONG LastPresent;   /* performance counter at the last present of a burst by a release (USER lock) */
    LONGLONG LastDefer;     /* performance counter at the last release of a burst that left its copy to later (USER lock) */
    volatile LONG Dirty;    /* DirtyRects is not empty (counted in gRedirDirtyCount) */
    volatile LONG Filled;   /* one drawing covered all of the surface */
    /* Level 2 */
    PREGION Blank;          /* where nothing was drawn since the surface was made or grew (surface coordinates); NULL: nowhere (USER lock) */
    BOOLEAN bTrans;         /* the window of UpdateLayeredWindow, or one with a colour key: composed (blended), never copied as it is */
    BOOLEAN bKeyed;         /* with bTrans: it has a colour key and paints itself */
    BOOLEAN bUlw;           /* the content is UpdateLayeredWindow's; GDI drawing into the window shows nothing */
    BOOLEAN bUlwAlpha;      /* that content has per-pixel alpha (a 32 bpp source) */
    BOOLEAN bUlwEmpty;      /* no update has copied any of a source yet */
    DWORD UlwFlags;         /* ULW_ALPHA, ULW_COLORKEY, ULW_OPAQUE */
    BLENDFUNCTION UlwBlend;
    COLORREF UlwKey;
} REDIR, *PREDIR;

/* Top-level windows draw into surfaces of their own (amd64, set once at initialization) */
BOOLEAN gRedirOn = FALSE;
/*
 * Layered windows are redirected too, and those of UpdateLayeredWindow are composed with what is below them (level 2,
 * file header). REDIR_COMPOSE_LAYERED where gRedirOn is set, FALSE without it. FALSE: they draw on the screen (level 1).
 */
#define REDIR_COMPOSE_LAYERED TRUE
BOOLEAN gRedirCompose = FALSE;
PKTIMER gRedirTimer = NULL;
PKTIMER gRedirTailTimer = NULL;
static LIST_ENTRY gRedirList = { &gRedirList, &gRedirList };
static SIZE_T gRedirBytes, gRedirBudget;
static ATOM AtomRedir;
static ATOM AtomRedirLow;    /* a process of a lower integrity level drew into the window on the screen: no surface for it, ever */
static ATOM AtomRedirSeen;   /* the window lost WS_EX_TRANSPARENT while it had a surface: bSeeThrough of each surface it gets after that */
static volatile LONG gRedirTimerArmed;
static volatile LONG gRedirTailArmed;
static LONG gRedirTailBusy;             /* tail-timer passes that found the USER lock held (raw input thread only) */
static LONGLONG gRedirFrameQpc;         /* a frame (REDIR_FRAME_100NS) in performance counter units */
static LONGLONG gRedirQuietQpc;         /* half a frame: no release this long ends a burst of scrolls */
static LONG gRedirBusyFrames;           /* frame-timer passes that found the USER lock held (raw input thread only) */
static volatile LONG gRedirDirtyCount;   /* records with Dirty set: the timer takes the USER lock only then */
static ULONG gRedirCreated, gRedirRefused, gRedirPresents;
static volatile LONG gRedirRetries;     /* DCEs with DCE_REDIR_RETRY (windc.c) */
static ULONG gRedirComposes;
static PSURFACE gRedirFB;               /* frame buffer of the compose passes (USER lock) */

/* Records whose last reference a DC dropped without the USER lock: the frame timer frees them */
static LIST_ENTRY gRedirDeferred = { &gRedirDeferred, &gRedirDeferred };
static KSPIN_LOCK gRedirDeferLock;

static VOID RedirMarkLower(PWND Root);
static PREGION RedirLowCovSplit(PREDIR r, PWND Root, PREGION Part);

#define REDIR_MAX_SIDE      16384
#define REDIR_FRAME_100NS   (16 * 10000)
#define REDIR_RETRY_100NS   (100 * 10000)
#define REDIR_TAIL_100NS    (1 * 10000)     /* due time of the tail timer: it fires at the next clock tick */
#define REDIR_TAIL_BUSY     4               /* tail passes that leave a held USER lock alone before one waits for it */
#define REDIR_RETRY_BUDGET  8               /* busy DCs tried per frame-timer pass */
#define REDIR_BUSY_FRAMES   4               /* frames the timer leaves a held USER lock alone before it waits for it */

static VOID
RedirArmTimer(LONGLONG Due100ns)
{
    if (gRedirTimer && InterlockedExchange(&gRedirTimerArmed, 1) == 0)
    {
        LARGE_INTEGER Due;

        Due.QuadPart = -Due100ns;
        KeSetTimer(gRedirTimer, Due, NULL);
    }
}

/*
 * The tail of a burst of scrolls: a release that leaves its copy to later arms this timer (its own, not the frame timer
 * of the other presents), and the raw input thread shows the window as soon as the releases have stopped (half a
 * frame without one), so the last scroll reaches the screen about a clock tick after it was made.
 */
static VOID
RedirArmTail(VOID)
{
    if (gRedirTailTimer && InterlockedExchange(&gRedirTailArmed, 1) == 0)
    {
        LARGE_INTEGER Due;

        Due.QuadPart = -REDIR_TAIL_100NS;
        KeSetTimer(gRedirTailTimer, Due, NULL);
    }
}

VOID
NTAPI
UserRedirInit(VOID)
{
#ifdef _M_AMD64
    SYSTEM_BASIC_INFORMATION Sbi;

    /* A quarter of RAM, at most 256 MB, of surfaces per session */
    gRedirBudget = 256 * 1024 * 1024;
    if (NT_SUCCESS(ZwQuerySystemInformation(SystemBasicInformation, &Sbi, sizeof(Sbi), NULL)))
    {
        SIZE_T Quarter = ((SIZE_T)Sbi.NumberOfPhysicalPages * Sbi.PageSize) / 4;
        if (Quarter < gRedirBudget)
            gRedirBudget = Quarter;
    }

    gRedirTimer = ExAllocatePoolWithTag(NonPagedPool, sizeof(KTIMER), USERTAG_REDIRSURF);
    AtomRedir = IntAddGlobalAtom(L"NitroRedir", TRUE);
    /* Without this atom a window a lower-integrity process draws into only loses its surface for the moment */
    AtomRedirLow = IntAddGlobalAtom(L"NitroRedirLow", TRUE);
    /* Without this one a window that lost WS_EX_TRANSPARENT covers as a whole when it is hidden and shown again */
    AtomRedirSeen = IntAddGlobalAtom(L"NitroRedirSeen", TRUE);
    if (!gRedirTimer || !AtomRedir)
    {
        /* Out of memory this early: windows draw on the screen */
        ERR("Redirection: no timer or atom, windows draw on the screen\n");
        /* The raw input thread waits on the timer when there is one: no timer that was never initialized */
        if (gRedirTimer)
        {
            ExFreePoolWithTag(gRedirTimer, USERTAG_REDIRSURF);
            gRedirTimer = NULL;
        }
        return;
    }
    gRedirOn = TRUE;
    gRedirCompose = REDIR_COMPOSE_LAYERED;
    /* A synchronization timer: the wait of the raw input thread resets it (a notification timer stays signaled) */
    KeInitializeTimerEx(gRedirTimer, SynchronizationTimer);
    /* Without the tail timer a burst of scrolls is not deferred (gRedirFrameQpc stays 0) */
    gRedirTailTimer = ExAllocatePoolWithTag(NonPagedPool, sizeof(KTIMER), USERTAG_REDIRSURF);
    if (gRedirTailTimer)
    {
        LARGE_INTEGER Freq;

        KeInitializeTimerEx(gRedirTailTimer, SynchronizationTimer);
        KeQueryPerformanceCounter(&Freq);
        gRedirFrameQpc = Freq.QuadPart * 16 / 1000;
        gRedirQuietQpc = Freq.QuadPart * 8 / 1000;
    }
    DbgPrint("win32k: window surfaces on, surface budget %Iu MB\n", gRedirBudget >> 20);
#endif
}

/* The sheet of glass only: a window with a glass strip is composed like any other window, and its strip is blended by
   the DC that draws it, on the screen or into the surface of the window (glassblt.c) */
static BOOL
RedirIsGlassSheet(PWND Wnd)
{
    return UserGetProp(Wnd, gpsi->atomFrostedWindowProp, TRUE) == (HANDLE)1;
}

/* Level 2: a window of UpdateLayeredWindow or with a colour key, composed by blending */
static BOOL
RedirIsTransWnd(PWND Wnd)
{
    return gRedirCompose && (UserIsUlwWindow(Wnd) || UserIsKeyedWindow(Wnd));
}

/* Level 2: a top-level window that has a colour key and a surface */
static BOOL
RedirIsKeyedWnd(PWND Wnd)
{
    PREDIR r;

    if (!gRedirCompose || !(Wnd->ExStyle & WS_EX_LAYERED))
        return FALSE;
    r = UserGetProp(Wnd, AtomRedir, TRUE);
    return r && r->bKeyed;
}

/* Level 2: a top-level window whose content UpdateLayeredWindow gave (kept while it is hidden) */
static BOOL
RedirIsUlwWnd(PWND Wnd)
{
    PREDIR r;

    if (!gRedirCompose || !(Wnd->ExStyle & WS_EX_LAYERED))
        return FALSE;
    r = UserGetProp(Wnd, AtomRedir, TRUE);
    return r && r->bUlw;
}

/*
 * A compose pass blends every translucent window of the place, one after the other, under the USER lock: how many there
 * are and how many pixels they have in all is limited, whatever memory is left. Two overlays of 3840 x 2160 fit. A
 * window beyond that is blended on the screen when it is updated, as one that has no surface.
 */
#define REDIR_TRANS_WINDOWS 256
#define REDIR_TRANS_PIXELS  (16 * 1024 * 1024)

/* Whether the translucent windows of the session, with the one of record r (or a new one) at cx x cy, stay within that */
static BOOL
RedirTransAllowed(PREDIR r, LONG cx, LONG cy)
{
    ULONGLONG cPixels = (ULONGLONG)cx * cy;
    ULONG cWindows = 1;
    PLIST_ENTRY Entry;

    for (Entry = gRedirList.Flink; Entry != &gRedirList; Entry = Entry->Flink)
    {
        PREDIR Other = CONTAINING_RECORD(Entry, REDIR, Link);

        if (Other == r || !Other->pwnd || !Other->bTrans)
            continue;
        cWindows++;
        cPixels += (ULONGLONG)Other->cx * Other->cy;
    }
    return cWindows <= REDIR_TRANS_WINDOWS && cPixels <= REDIR_TRANS_PIXELS;
}

/*
 * Whether a window with record r (or none) can have a surface of cx x cy: its size is in range and, unless r already
 * has that size, the surfaces of the session plus this one stay within the budget, and the translucent ones within
 * their limit (bTrans: the window is one of them). UserRedirGet and UserRedirLayeredFits both ask this, so they never
 * disagree.
 */
static BOOL
RedirSizeAllowed(PREDIR r, LONG cx, LONG cy, BOOL bTrans)
{
    if (r && r->cx == cx && r->cy == cy)
        return TRUE;
    if (cx <= 0 || cy <= 0 || cx > REDIR_MAX_SIDE || cy > REDIR_MAX_SIDE)
        return FALSE;
    if (bTrans && !RedirTransAllowed(r, cx, cy))
        return FALSE;
    return gRedirBytes - (r ? r->cjBits : 0) + (SIZE_T)cx * cy * 4 <= gRedirBudget;
}

/* layered.c, level 2: whether a top-level window of cx x cy can have a surface (else UpdateLayeredWindow blends on the screen) */
BOOL
FASTCALL
UserRedirLayeredFits(PWND Wnd, LONG cx, LONG cy)
{
    if (!gRedirCompose || !Wnd || !Wnd->spwndParent || !UserIsDesktopWindow(Wnd->spwndParent) || UserIsMessageWindow(Wnd))
        return FALSE;
    return RedirSizeAllowed(UserGetProp(Wnd, AtomRedir, TRUE), cx, cy, TRUE);
}

/*
 * layered.c, level 2: UpdateLayeredWindow takes the snapshot path for Wnd (no surface of the new size is possible). A
 * record it has holds an older picture of the window: drop it, or compose would draw that over the blend on the screen.
 */
VOID
FASTCALL
UserRedirLayeredNoSurface(PWND Wnd)
{
    if (gRedirCompose)
        UserRedirDetachWindow(Wnd);
}

/* The top-level window whose surface a DC of Wnd draws into, or NULL (not redirected) */
PWND
FASTCALL
UserRedirRootFor(PWND Wnd)
{
    PWND Root = Wnd;

    if (!gRedirOn || !Wnd)
        return NULL;
    while (Root->spwndParent && !UserIsDesktopWindow(Root->spwndParent))
        Root = Root->spwndParent;
    if (!Root->spwndParent || UserIsDesktopWindow(Root) || UserIsMessageWindow(Root))
        return NULL;
    if ((Root->state & WNDS_DESTROYED) || (Root->state2 & WNDS2_INDESTROY))
        return NULL;
    /* Level 2: a hidden UpdateLayeredWindow window keeps its content (it has no other) */
    if (!(Root->style & WS_VISIBLE) && !RedirIsUlwWnd(Root))
        return NULL;
    if (Root->ExStyle & WS_EX_LAYERED)
    {
        /* Level 2: with SetLayeredWindowAttributes like any other window; of UpdateLayeredWindow once its content is in
           a surface (a window past the budget draws on the screen) */
        if (!gRedirCompose || !(GetLayeredStatus(Root) || RedirIsUlwWnd(Root)))
            return NULL;
    }
    /* Only the sheet of glass draws on the screen: a window with a glass strip has a surface like any other */
    if (RedirIsGlassSheet(Root))
        return NULL;
    /* A process of a lower integrity level draws into it on the screen: a surface would not show what the window shows */
    if (AtomRedirLow && UserGetProp(Root, AtomRedirLow, TRUE))
        return NULL;
    return Root;
}

/* Level 2: a top-level window that is composed with what is below it: windows below that have a surface show through it */
BOOL
FASTCALL
UserRedirIsComposed(PWND Wnd)
{
    return gRedirCompose && ((UserIsUlwWindow(Wnd) && RedirIsUlwWnd(Wnd)) || RedirIsKeyedWnd(Wnd));
}

/* winpos.c, level 2: a window that is composed once it has a surface: it needs the snapshot of the screen below it */
BOOL
FASTCALL
UserRedirNeedsSnapshot(PWND Wnd)
{
    return RedirIsTransWnd(Wnd);
}

/*
 * vis.c, level 2: a composed window with WS_EX_TRANSPARENT does not clip what is drawn on the screen below it, as without
 * composition: only what is in a surface shows through it, and what was cut out here would be drawn nowhere.
 */
BOOL
FASTCALL
UserRedirScreenDrawsBelow(PWND Wnd)
{
    return (Wnd->ExStyle & WS_EX_TRANSPARENT) && UserRedirIsComposed(Wnd);
}

/* vis.c: what Wnd draws goes to the screen: its top-level window has no surface */
BOOL
FASTCALL
UserRedirDrawsOnScreen(PWND Wnd)
{
    PWND Root = UserRedirRootFor(Wnd);

    return !Root || !UserGetProp(Root, AtomRedir, TRUE);
}

/*
 * Whether the current thread may reach the surface of the redirected top-level window Root (a DC that draws into it,
 * PrintWindow copying from it): only a thread of the desktop the window is on. A surface keeps what its window shows
 * also while that desktop is not on the screen (the secure desktop while Default has the input, and the other way
 * round), and none of it may reach another desktop. A thread of another desktop gets a DC as without redirection:
 * it draws on the screen through the window's visible region, which is empty while the window's desktop has not the
 * input.
 */
BOOL
FASTCALL
UserRedirSameDesktop(PWND Root)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();

    return pti && Root && pti->rpdesk && pti->rpdesk == Root->head.rpdesk;
}

/* The mandatory level (RID) of the primary token of a process; 0 when it has none */
static
ULONG
RedirProcessLevel(PEPROCESS Process)
{
    PACCESS_TOKEN Token = PsReferencePrimaryToken(Process);
    ULONG Level = 0;

    if (Token)
    {
        Level = ((PTOKEN)Token)->IntegrityLevel;
        ObDereferenceObject(Token);
    }
    return Level;
}

/*
 * Whether the current thread may reach the surface of the redirected top-level window Root: a thread of its desktop
 * (UserRedirSameDesktop) whose process is not of a LOWER integrity level than the process that owns the window. A
 * lower-integrity process gets a DC and a PrintWindow as without redirection: it reads and draws what the screen shows
 * (as in 2026.11-2), not what the window keeps where it is covered or off the screen.
 *
 * The levels come from the primary tokens of the two processes, read at every call, so a token that changed (a process
 * lowered its own level) is seen by the next GetDC or PrintWindow; a DC that was bound before keeps its binding until the
 * next GetDC of that window (DceRedirBind re-evaluates it there). The same process is the same level: no token is read.
 */
BOOL
FASTCALL
UserRedirMayReach(PWND Root)
{
    return UserRedirMayReachFrom(PsGetCurrentThreadWin32Thread(), Root);
}

/* The same for the thread pti (one that holds a DC of a window of Root: windc.c DceRedirAttachHeld) */
BOOL
FASTCALL
UserRedirMayReachFrom(PTHREADINFO pti, PWND Root)
{
    if (!pti || !Root || !pti->rpdesk || pti->rpdesk != Root->head.rpdesk)
        return FALSE;
    if (pti->ppi == Root->head.pti->ppi)
        return TRUE;
    return RedirProcessLevel(pti->ppi->peProcess) >= RedirProcessLevel(Root->head.pti->ppi->peProcess);
}

/* The record the redirected top-level window Root has now, or NULL; none is made */
PVOID
FASTCALL
UserRedirFind(PWND Root)
{
    return (gRedirOn && Root) ? UserGetProp(Root, AtomRedir, TRUE) : NULL;
}

/* Level 2: GDI drawing through a DC bound to the record shows nothing (windc.c gives it an empty visible region) */
BOOL
FASTCALL
UserRedirIsUlw(PVOID pv)
{
    return pv && ((PREDIR)pv)->bUlw;
}

/* Level 2: no WM_PAINT for what of the window becomes visible (its content is UpdateLayeredWindow's) */
BOOL
FASTCALL
UserRedirNoPaint(PWND Wnd)
{
    if (!gRedirCompose || !Wnd || !Wnd->spwndParent || !UserIsDesktopWindow(Wnd->spwndParent))
        return FALSE;
    return RedirIsUlwWnd(Wnd);
}

/* Level 2: a hidden window keeps its record (UpdateLayeredWindow's content) */
BOOL
FASTCALL
UserRedirKeepOnHide(PWND Wnd)
{
    return Wnd && RedirIsUlwWnd(Wnd);
}

static __inline LONGLONG
RedirArea(const RECTL *prc)
{
    return (LONGLONG)(prc->right - prc->left) * (prc->bottom - prc->top);
}

/* What merging a and b into their bounding box adds to the area they cover (an estimate: their overlap counts twice) */
static LONGLONG
RedirMergeWaste(const RECTL *a, const RECTL *b, PRECTL prcUnion)
{
    RECTL rcI;
    LONGLONG Waste;

    RECTL_bUnionRect(prcUnion, a, b);
    Waste = RedirArea(prcUnion) - RedirArea(a) - RedirArea(b);
    if (RECTL_bIntersectRect(&rcI, a, b))
        Waste += RedirArea(&rcI);
    return Waste;
}

/* Adds a non-empty rectangle (DirtyLock) */
static VOID
RedirDirtyAdd(PREDIR_DIRTY pd, const RECTL *prc)
{
    RECTL rcU, rcBest;
    LONGLONG Waste, BestWaste;
    ULONG i, j, iBest, jBest;

    if (pd->c == 0)
    {
        pd->c = 1;
        pd->arc[0] = *prc;
        pd->rcBound = *prc;
        return;
    }
    RECTL_bUnionRect(&pd->rcBound, &pd->rcBound, prc);
    /* Merged where that adds no area (inside, or one rectangle extending another one) */
    for (i = 0; i < pd->c; i++)
    {
        if (RedirMergeWaste(&pd->arc[i], prc, &rcU) <= 0)
        {
            pd->arc[i] = rcU;
            return;
        }
    }
    if (pd->c < REDIR_DIRTY_RECTS)
    {
        pd->arc[pd->c++] = *prc;
        return;
    }
    /* Full: the new one goes in last and the pair that wastes the least is merged */
    BestWaste = MAXLONGLONG;
    iBest = jBest = 0;
    RtlZeroMemory(&rcBest, sizeof(rcBest));
    for (i = 0; i < REDIR_DIRTY_RECTS; i++)
    {
        const RECTL *a = &pd->arc[i];

        for (j = i + 1; j <= REDIR_DIRTY_RECTS; j++)
        {
            const RECTL *b = (j == REDIR_DIRTY_RECTS) ? prc : &pd->arc[j];

            Waste = RedirMergeWaste(a, b, &rcU);
            if (Waste < BestWaste)
            {
                BestWaste = Waste;
                iBest = i;
                jBest = j;
                rcBest = rcU;
            }
        }
    }
    pd->arc[iBest] = rcBest;
    if (jBest < REDIR_DIRTY_RECTS)
        pd->arc[jBest] = *prc;
}

/* The window lets what is below it show through where it was not drawn, unless it is composed: what it draws is noted (USER lock) */
static BOOL
RedirNotesDrawn(PREDIR r)
{
    return r->pwnd && !r->bUlw && ((r->pwnd->ExStyle & WS_EX_TRANSPARENT) || r->bSeeThrough);
}

/* The window lets what is below it show through where it was not drawn (USER lock) */
static BOOL
RedirIsSeeThrough(PREDIR r)
{
    /* Level 2: of a composed window the compositor draws what is below it */
    return !r->bKeyed && RedirNotesDrawn(r);
}

/* pd was drawn into the surface of a see-through window: it covers what is below it there, with a colour key once the key is
   taken away (USER lock) */
static VOID
RedirDrawnAdd(PREDIR r, const REDIR_DIRTY *pd)
{
    RECTL rcBox;
    ULONG i;

    if (!RedirNotesDrawn(r) || pd->c == 0)
        return;
    ASSERT(UserIsEnteredExclusive());
    if (!r->Drawn)
        r->Drawn = IntSysCreateRectpRgn(0, 0, 0, 0);
    /* No memory: it covers less, as a window that was not drawn */
    for (i = 0; r->Drawn && i < pd->c; i++)
        REGION_UnionRectWithRgn(r->Drawn, &pd->arc[i]);
    if (r->Drawn && r->Drawn->rdh.nCount > REDIR_DRAWN_RECTS)
    {
        rcBox = r->Drawn->rdh.rcBound;
        REGION_SetRectRgn(r->Drawn, rcBox.left, rcBox.top, rcBox.right, rcBox.bottom);
    }
}

/* Level 2: pd was drawn into the surface (USER lock). Without memory, or with too many pieces, all of it counts as drawn */
static VOID
RedirBlankDrawn(PREDIR r, const REDIR_DIRTY *pd)
{
    PREGION Part;
    BOOL bLeft = TRUE;
    ULONG i;

    for (i = 0; r->Blank && i < pd->c; i++)
    {
        Part = IntSysCreateRectpRgnIndirect(&pd->arc[i]);
        bLeft = Part && IntGdiCombineRgn(r->Blank, r->Blank, Part, RGN_DIFF) > NULLREGION &&
                r->Blank->rdh.nCount <= REDIR_DRAWN_RECTS;
        if (Part)
            REGION_Delete(Part);
        if (!bLeft)
        {
            REGION_Delete(r->Blank);
            r->Blank = NULL;
        }
    }
}

/* Level 2: the surface was made (cxOld, cyOld 0) or changed its size: nothing is drawn yet in what is new of it */
static VOID
RedirBlankSized(PREDIR r, LONG cxOld, LONG cyOld)
{
    PREGION All, Old;

    if (!gRedirCompose || (r->bTrans && !r->bKeyed))
        return;
    All = IntSysCreateRectpRgn(0, 0, r->cx, r->cy);
    Old = IntSysCreateRectpRgn(0, 0, cxOld, cyOld);
    if (All && Old && IntGdiCombineRgn(Old, All, Old, RGN_DIFF) != ERROR &&
        (!r->Blank || (IntGdiCombineRgn(r->Blank, r->Blank, All, RGN_AND) != ERROR &&
                       IntGdiCombineRgn(Old, Old, r->Blank, RGN_OR) != ERROR)) &&
        REGION_Complexity(Old) > NULLREGION && Old->rdh.nCount <= REDIR_DRAWN_RECTS)
    {
        PREGION Tmp = r->Blank;

        r->Blank = Old;
        Old = Tmp;
    }
    else if (r->Blank)
    {
        REGION_Delete(r->Blank);
        r->Blank = NULL;
    }
    if (All)
        REGION_Delete(All);
    if (Old)
        REGION_Delete(Old);
}

/* Takes what was drawn since the last present (FALSE: nothing) */
static BOOL
RedirTakeDirty(PREDIR r, PREDIR_DIRTY pd)
{
    KIRQL OldIrql;

    /* The flag first: a draw that comes after it counts again and is presented again */
    if (InterlockedExchange(&r->Dirty, 0))
        InterlockedDecrement(&gRedirDirtyCount);
    KeAcquireSpinLock(&r->DirtyLock, &OldIrql);
    *pd = r->DirtyRects;
    r->DirtyRects.c = 0;
    KeReleaseSpinLock(&r->DirtyLock, OldIrql);
    RedirDrawnAdd(r, pd);
    RedirBlankDrawn(r, pd);
    return pd->c != 0;
}

/* Where the see-through window of the record was drawn, in screen coordinates; NULL: nowhere, or no memory (USER lock) */
static PREGION
RedirDrawnRgn(PREDIR r)
{
    PREGION Rgn;
    REDIR_DIRTY Low;
    KIRQL OldIrql;

    KeAcquireSpinLock(&r->DirtyLock, &OldIrql);
    Low = r->LowDrawn;
    r->LowDrawn.c = 0;
    KeReleaseSpinLock(&r->DirtyLock, OldIrql);
    RedirDrawnAdd(r, &Low);
    RedirBlankDrawn(r, &Low);

    if (!r->Drawn || !r->pwnd)
        return NULL;
    Rgn = IntSysCreateRectpRgn(0, 0, 0, 0);
    if (!Rgn)
        return NULL;
    if (IntGdiCombineRgn(Rgn, r->Drawn, NULL, RGN_COPY) <= NULLREGION ||
        !REGION_bOffsetRgn(Rgn, r->pwnd->rcWindow.left, r->pwnd->rcWindow.top))
    {
        REGION_Delete(Rgn);
        return NULL;
    }
    return Rgn;
}

/* No reference is left: the record goes (USER lock) */
static VOID
RedirFree(PREDIR r)
{
    REDIR_DIRTY Dirty;

    ASSERT(r->cRefs == 0);
    ASSERT(r->pwnd == NULL);
    RedirTakeDirty(r, &Dirty);
    if (r->Drawn)
        REGION_Delete(r->Drawn);
    if (r->RgnBefore)
        REGION_Delete(r->RgnBefore);
    if (r->Blank)
        REGION_Delete(r->Blank);
    RemoveEntryList(&r->Link);
    gRedirBytes -= r->cjBits;
    if (r->psurf)
        GreRedirDeleteSurface(r->psurf);
    r->Magic = 0;
    ExFreePoolWithTag(r, USERTAG_REDIRSURF);
}

/* USER lock held */
static VOID
RedirRelease(PREDIR r)
{
    ASSERT(r->cRefs > 0);
    if (InterlockedDecrement(&r->cRefs) == 0)
        RedirFree(r);
}

VOID FASTCALL UserRedirAddRef(PVOID pv) { InterlockedIncrement(&((PREDIR)pv)->cRefs); }
VOID FASTCALL UserRedirRelease(PVOID pv) { RedirRelease((PREDIR)pv); }

/*
 * A DC object lets go of the record it was bound to (GreRedirBindDC, or the DC is freed), with or without
 * the USER lock: without it, a last reference leaves the record to the frame timer.
 */
VOID
FASTCALL
UserRedirDcRelease(PVOID pv)
{
    PREDIR r = pv;
    KIRQL OldIrql;

    ASSERT(r->Magic == REDIR_MAGIC);
    ASSERT(r->cRefs > 0);
    if (InterlockedDecrement(&r->cRefs) != 0)
        return;
    if (UserIsEnteredExclusive())
    {
        RedirFree(r);
        return;
    }
    KeAcquireSpinLock(&gRedirDeferLock, &OldIrql);
    InsertTailList(&gRedirDeferred, &r->DeferLink);
    KeReleaseSpinLock(&gRedirDeferLock, OldIrql);
    RedirArmTimer(REDIR_RETRY_100NS);
}

/* The frame timer, USER lock held: records whose last reference went without it */
static VOID
RedirFreeDeferred(VOID)
{
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    for (;;)
    {
        KeAcquireSpinLock(&gRedirDeferLock, &OldIrql);
        Entry = IsListEmpty(&gRedirDeferred) ? NULL : RemoveHeadList(&gRedirDeferred);
        KeReleaseSpinLock(&gRedirDeferLock, OldIrql);
        if (!Entry)
            break;
        RedirFree(CONTAINING_RECORD(Entry, REDIR, DeferLink));
    }
}
PSURFACE FASTCALL UserRedirSurface(PVOID pv) { return ((PREDIR)pv)->psurf; }
PWND FASTCALL UserRedirWindow(PVOID pv) { return ((PREDIR)pv)->pwnd; }

/* The window no longer has a surface (hidden, destroyed, no longer eligible): its DCs draw on the screen again */
VOID
FASTCALL
UserRedirDetachWindow(PWND Wnd)
{
    PREDIR r;

    if (!gRedirOn || !Wnd)
        return;
    r = UserGetProp(Wnd, AtomRedir, TRUE);
    if (!r)
        return;
    UserRemoveProp(Wnd, AtomRedir, TRUE);
    /* A DC that cannot be unbound now keeps the record (and the surface) until it is bound again */
    DceRedirUnbindAll(r);
    r->pwnd = NULL;
    RedirRelease(r);
}

/* The window is redirected and has a surface of its window size (no new surface is made) */
BOOL
FASTCALL
UserRedirHasSurface(PWND Wnd)
{
    PREDIR r;

    if (!gRedirOn || !Wnd)
        return FALSE;
    r = UserGetProp(Wnd, AtomRedir, TRUE);
    if (!r || !r->psurf ||
        r->cx != Wnd->rcWindow.right - Wnd->rcWindow.left ||
        r->cy != Wnd->rcWindow.bottom - Wnd->rcWindow.top)
    {
        return FALSE;
    }
    return UserRedirRootFor(Wnd) == Wnd;
}

/*
 * Whether what is below Wnd shows through it: WS_EX_TRANSPARENT, or the window lost that style while it had its
 * surface. For such a window UserRedirCoverRgn is the part that covers; any other window covers as a whole.
 */
BOOL
FASTCALL
UserRedirIsSeeThrough(PWND Wnd)
{
    PREDIR r;

    if (Wnd->ExStyle & WS_EX_TRANSPARENT)
        return !RedirIsUlwWnd(Wnd) && !RedirIsKeyedWnd(Wnd);
    if (!gRedirOn)
        return FALSE;
    r = UserGetProp(Wnd, AtomRedir, TRUE);
    return r && r->bSeeThrough && !r->bKeyed && UserRedirHasSurface(Wnd);
}

/*
 * vis.c: the part of the see-through window Wnd (UserRedirIsSeeThrough) that covers the windows below it (screen
 * coordinates; the caller deletes it): where it was drawn since it has its surface. What is below shows through the
 * rest, also what is drawn there later. NULL: nothing is covered, as for a child window or a window without a surface,
 * which draws on the screen itself and is painted over by the windows below.
 */
PREGION
FASTCALL
UserRedirCoverRgn(PWND Wnd)
{
    if (!UserRedirHasSurface(Wnd))
        return NULL;
    return RedirDrawnRgn(UserGetProp(Wnd, AtomRedir, TRUE));
}

/* What the DC draws into now: its surface, the screen, or (no visible region) nothing */
INT
FASTCALL
UserRedirDcKind(HDC hdc)
{
    PDC pdc;
    INT Kind;

    pdc = DC_LockDc(hdc);
    if (!pdc)
        return REDIR_DC_NONE;
    if (!pdc->prgnVis || REGION_Complexity(pdc->prgnVis) == NULLREGION)
        Kind = REDIR_DC_NONE;
    else if ((pdc->fs & DC_REDIRECTION) && pdc->pvRedir)
        Kind = REDIR_DC_SURFACE;
    else
        Kind = REDIR_DC_SCREEN;
    DC_UnlockDc(pdc);
    return Kind;
}

/*
 * SetWindowPos moved the window and may have changed its size. A window that has a record keeps it: the surface is
 * brought to the new size now, its content staying where it is in the window (GreRedirCreateSurface), which is where
 * a copy of the bits on the screen puts it. No record is made here. FALSE: the window has no record or could not
 * keep it (it draws on the screen now).
 */
BOOL
FASTCALL
UserRedirSizeForMove(PWND Wnd)
{
    if (UserRedirHasSurface(Wnd))
        return TRUE;
    if (!gRedirOn || !Wnd || !UserGetProp(Wnd, AtomRedir, TRUE) || UserRedirRootFor(Wnd) != Wnd)
        return FALSE;
    return UserRedirGet(Wnd) != NULL && UserRedirHasSurface(Wnd);
}

/*
 * A new surface for a window that is already on the screen and is not about to paint all of itself
 * (it became eligible again, or its first DC is not its first paint): what the screen shows of it is
 * copied in, and the rest of the window is invalidated, so no part of the surface is shown before the
 * window drew it.
 */
static VOID
RedirSeed(PREDIR r, PWND Root)
{
    PREGION Vis = NULL, Rest;
    BOOL bWhole = FALSE;

    if (Root->hrgnUpdate == HRGN_WINDOW)
    {
        bWhole = TRUE;
    }
    else if (Root->hrgnUpdate)
    {
        PREGION RgnUpdate = REGION_LockRgn(Root->hrgnUpdate);
        RECTL rcBox;

        if (RgnUpdate)
        {
            if (REGION_GetRgnBox(RgnUpdate, &rcBox) == SIMPLEREGION &&
                rcBox.left <= Root->rcWindow.left && rcBox.top <= Root->rcWindow.top &&
                rcBox.right >= Root->rcWindow.right && rcBox.bottom >= Root->rcWindow.bottom)
            {
                bWhole = TRUE;
            }
            REGION_UnlockRgn(RgnUpdate);
        }
    }
    if (bWhole)
        return;

    /* Level 2: the content comes from UpdateLayeredWindow, the screen shows it blended and the window does not paint */
    if (r->bTrans && !r->bKeyed)
        return;

    /* The screen does not show a window with a colour key as it is drawn: it paints all of itself */
    if (Root->head.rpdesk == gpdeskInputDesktop && !r->bKeyed)
    {
        Vis = VIS_ComputeVisibleRegion(Root, FALSE, FALSE, TRUE);
        if (Vis)
            GreRedirSeedFromScreen(r->psurf, Vis, Root->rcWindow.left, Root->rcWindow.top);
    }
    Rest = IntSysCreateRectpRgnIndirect(&Root->rcWindow);
    if (Rest)
    {
        if (Vis)
            IntGdiCombineRgn(Rest, Rest, Vis, RGN_DIFF);
        /* Level 2: what the screen showed of it is drawn */
        if (r->Blank && REGION_bOffsetRgn(Rest, -Root->rcWindow.left, -Root->rcWindow.top))
        {
            if (IntGdiCombineRgn(r->Blank, r->Blank, Rest, RGN_AND) <= NULLREGION ||
                r->Blank->rdh.nCount > REDIR_DRAWN_RECTS)
            {
                REGION_Delete(r->Blank);
                r->Blank = NULL;
            }
            REGION_bOffsetRgn(Rest, Root->rcWindow.left, Root->rcWindow.top);
        }
        if (REGION_Complexity(Rest) > NULLREGION)
            IntInvalidateWindows(Root, Rest, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
        REGION_Delete(Rest);
    }
    if (Vis)
        REGION_Delete(Vis);
}

/*
 * The record of the redirected top-level window Root, created or resized to the window rectangle.
 * NULL when it cannot have one (size, budget, no memory); it then draws on the screen.
 */
PVOID
FASTCALL
UserRedirGet(PWND Root)
{
    PREDIR r = UserGetProp(Root, AtomRedir, TRUE);
    LONG cx = Root->rcWindow.right - Root->rcWindow.left;
    LONG cy = Root->rcWindow.bottom - Root->rcWindow.top;
    SIZE_T cjNew;
    PSURFACE psurf;

    if (r && r->cx == cx && r->cy == cy)
        return r;

    cjNew = (SIZE_T)max(cx, 0) * max(cy, 0) * 4;
    if (!RedirSizeAllowed(r, cx, cy, r ? r->bTrans : RedirIsTransWnd(Root)))
    {
        TRACE("Redirection: %p (%ld x %ld) not redirected, %Iu of %Iu bytes in use\n", Root, cx, cy, gRedirBytes, gRedirBudget);
        gRedirRefused++;
        if (r)
            UserRedirDetachWindow(Root);
        return NULL;
    }

    psurf = GreRedirCreateSurface(cx, cy, r ? r->psurf : NULL);
    if (!psurf)
    {
        gRedirRefused++;
        if (r)
            UserRedirDetachWindow(Root);
        return NULL;
    }

    if (r)
    {
        PSURFACE psurfOld = r->psurf;
        LONG cxOld, cyOld;
        KIRQL OldIrql;

        gRedirBytes += cjNew - r->cjBits;
        /* A mirror DC (GDI, no USER lock) takes the surface under this lock; a resize repaints all of the window, so the
           places a lower thread drew without the surface are not kept */
        KeAcquireSpinLock(&r->DirtyLock, &OldIrql);
        r->psurf = psurf;
        r->LowCov.c = 0;
        KeReleaseSpinLock(&r->DirtyLock, OldIrql);
        cxOld = r->cx;
        cyOld = r->cy;
        r->cx = cx;
        r->cy = cy;
        r->cjBits = cjNew;
        RedirBlankSized(r, cxOld, cyOld);
        if (r->Drawn)
        {
            /* What is beyond the new size is gone: nothing was drawn there when the window grows again */
            PREGION RgnAll = IntSysCreateRectpRgn(0, 0, cx, cy);

            if (RgnAll)
            {
                IntGdiCombineRgn(r->Drawn, r->Drawn, RgnAll, RGN_AND);
                REGION_Delete(RgnAll);
            }
        }
        /* Every DC on the old surface moves to the new one; one that cannot yet keeps its own reference to the old one */
        DceRedirRebindAll(r, psurf);
        GreRedirDeleteSurface(psurfOld);
        return r;
    }

    r = ExAllocatePoolWithTag(NonPagedPool, sizeof(REDIR), USERTAG_REDIRSURF);
    if (!r)
    {
        GreRedirDeleteSurface(psurf);
        gRedirRefused++;
        return NULL;
    }
    RtlZeroMemory(r, sizeof(REDIR));
    r->Magic = REDIR_MAGIC;
    r->cRefs = 1;
    r->pwnd = Root;
    r->psurf = psurf;
    r->cx = cx;
    r->cy = cy;
    r->cjBits = cjNew;
    r->bTrans = RedirIsTransWnd(Root);
    r->bKeyed = gRedirCompose && UserIsKeyedWindow(Root);
    r->bSeeThrough = AtomRedirSeen && UserGetProp(Root, AtomRedirSeen, TRUE) != NULL;
    KeInitializeSpinLock(&r->DirtyLock);
    r->DirtyRects.c = 0;
    if (!UserSetProp(Root, AtomRedir, r, TRUE))
    {
        GreRedirDeleteSurface(psurf);
        r->Magic = 0;
        ExFreePoolWithTag(r, USERTAG_REDIRSURF);
        gRedirRefused++;
        return NULL;
    }
    InsertTailList(&gRedirList, &r->Link);
    gRedirBytes += cjNew;
    gRedirCreated++;
    RedirBlankSized(r, 0, 0);
    RedirSeed(r, Root);
    /* DCs that threads of a lower level hold of this window (taken before it had a surface) copy what they draw into it */
    if (!DceRedirAttachLow(r, Root))
        RedirMarkLower(Root);
    /* DCs that its windows hold from before it had a surface (an own DC taken while it was hidden) draw into it too */
    DceRedirAttachHeld(r);
    return r;
}


/*
 * Level 2 composition. Where a translucent window is (UpdateLayeredWindow's or one with a colour key, with a surface), what the screen
 * shows is built in a frame buffer: the windows there are walked
 * from the top down to find which of them shows where (an opaque one hides what is below it), then drawn from
 * the bottom up (the desktop, opaque windows copied, translucent ones blended) and the result copied to the
 * screen in one blit. Elsewhere windows present on their own (RedirPresentRect), as at level 1. USER lock,
 * exclusive (the frame buffer is shared).
 */
#define TK_NONE     0   /* opaque */
#define TK_BLEND    1   /* composed with blending */
#define TK_HIDDEN   2   /* layered and not set yet: shows what is below */

static ULONG
RedirTransKind(PWND Wnd, PREDIR *pr)
{
    PREDIR r;

    *pr = NULL;
    if (!gRedirCompose || !(Wnd->ExStyle & WS_EX_LAYERED))
        return TK_NONE;
    if (UserIsLayeredUnset(Wnd))
        return TK_HIDDEN;
    r = UserGetProp(Wnd, AtomRedir, TRUE);
    if (r && r->bTrans && (r->bUlw || r->bKeyed) && r->psurf)
    {
        *pr = r;
        return TK_BLEND;
    }
    /* Not redirected (past the budget): it draws on the screen as at level 1 */
    return TK_NONE;
}

/* The window rectangle, cut by the window region, on the screen */
static PREGION
RedirWindowRgn(PWND Wnd)
{
    PREGION Rgn = IntSysCreateRectpRgnIndirect(&Wnd->rcWindow);

    if (Rgn && Wnd->hrgnClip && !(Wnd->style & WS_MINIMIZE))
    {
        PREGION WndRgn = REGION_LockRgn(Wnd->hrgnClip);
        if (WndRgn)
        {
            REGION_bOffsetRgn(Rgn, -Wnd->rcWindow.left, -Wnd->rcWindow.top);
            IntGdiCombineRgn(Rgn, Rgn, WndRgn, RGN_AND);
            REGION_bOffsetRgn(Rgn, Wnd->rcWindow.left, Wnd->rcWindow.top);
            REGION_UnlockRgn(WndRgn);
        }
    }
    return Rgn;
}

static ULONG
RedirKeyPixel(COLORREF Key)
{
    return ((Key & 0xFF) << 16) | (Key & 0xFF00) | ((Key >> 16) & 0xFF);
}

/* How a translucent window's surface is drawn */
static VOID
RedirLayerFor(PWND Wnd, PREDIR r, PREDIR_LAYER pl)
{
    RtlZeroMemory(pl, sizeof(*pl));
    pl->psurf = r->psurf;
    pl->x = Wnd->rcWindow.left;
    pl->y = Wnd->rcWindow.top;
    pl->Mode = REDIRMODE_COPY;
    pl->Alpha = 255;
    if (r->bUlw && r->bUlwEmpty)
    {
        /* No update has copied anything yet: the surface is zero, which is transparent, in whatever way it is blended */
        pl->Mode = REDIRMODE_PREMUL;
    }
    else if (r->bUlw)
    {
        if (!(r->UlwFlags & ULW_OPAQUE) && (r->UlwFlags & ULW_ALPHA))
        {
            pl->Alpha = r->UlwBlend.SourceConstantAlpha;
            pl->Mode = ((r->UlwBlend.AlphaFormat & AC_SRC_ALPHA) && r->bUlwAlpha) ? REDIRMODE_PREMUL : REDIRMODE_ALPHA;
        }
        if (!(r->UlwFlags & ULW_OPAQUE) && (r->UlwFlags & ULW_COLORKEY))
        {
            pl->Mode |= REDIRMODE_KEY;
            pl->Key = RedirKeyPixel(r->UlwKey);
        }
    }
    else if (Wnd->ExStyle & WS_EX_LAYERED)
    {
        COLORREF Key = 0;
        BYTE Alpha = 255;
        DWORD Flags = 0;

        IntGetLayeredAttributes(Wnd, &Key, &Alpha, &Flags);
        if (Flags & LWA_ALPHA)
        {
            pl->Alpha = Alpha;
            pl->Mode = REDIRMODE_ALPHA;
        }
        if (Flags & LWA_COLORKEY)
        {
            pl->Mode |= REDIRMODE_KEY;
            pl->Key = RedirKeyPixel(Key);
        }
    }
    else
    {
        pl->Mode = REDIRMODE_GLASS;
    }
    if ((pl->Mode & REDIRMODE_MASK) == REDIRMODE_ALPHA && pl->Alpha == 255)
        pl->Mode = (pl->Mode & ~REDIRMODE_MASK) | REDIRMODE_COPY;
}

/* The desktop window's background where no window is (it is not redirected): painted into a bitmap, then copied */
static BOOL
RedirComposeDesktop(PSURFACE psurfFB, LONG xFB, LONG yFB, PREGION Rgn)
{
    RECTL rc;
    HDC hdc;
    HBITMAP hbm, hbmOld = NULL;
    PSURFACE psurf;
    REDIR_LAYER Layer;
    BOOL bRet = FALSE;

    if (REGION_GetRgnBox(Rgn, &rc) == NULLREGION)
        return TRUE;
    hdc = GreCreateCompatibleDC(NULL, FALSE);
    if (!hdc)
        return FALSE;
    hbm = GreCreateBitmap(rc.right - rc.left, rc.bottom - rc.top, 1, 32, NULL);
    if (hbm)
        hbmOld = NtGdiSelectBitmap(hdc, hbm);
    if (hbmOld)
    {
        GreSetViewportOrgEx(hdc, -rc.left, -rc.top, NULL);
        IntPaintDesktop(hdc);
        NtGdiSelectBitmap(hdc, hbmOld);
        psurf = SURFACE_ShareLockSurface(hbm);
        if (psurf)
        {
            RtlZeroMemory(&Layer, sizeof(Layer));
            Layer.psurf = psurf;
            Layer.x = rc.left;
            Layer.y = rc.top;
            Layer.Mode = REDIRMODE_COPY;
            bRet = GreRedirComposeLayer(psurfFB, xFB, yFB, &Layer, Rgn);
            SURFACE_ShareUnlockSurface(psurf);
        }
    }
    IntGdiDeleteDC(hdc, TRUE);
    if (hbm)
        GreDeleteObject(hbm);
    return bRet;
}

/* The compose frame buffer goes (desktop switch, display mode change): no pixel of it outlives what it showed */
VOID
FASTCALL
UserRedirFreeFrameBuffer(VOID)
{
    if (!gRedirFB || !UserIsEnteredExclusive())
        return;
    gRedirBytes -= (SIZE_T)gRedirFB->SurfObj.sizlBitmap.cx * gRedirFB->SurfObj.sizlBitmap.cy * 4;
    GreRedirDeleteSurface(gRedirFB);
    gRedirFB = NULL;
}

#define RCE_COPY    0
#define RCE_BLEND   2
#define RCE_DESKTOP 3

typedef struct _REDIR_COMPOSE_ENTRY
{
    PWND Wnd;
    PREDIR r;
    PREGION Rgn;        /* what of the window shows in the pass (screen) */
    PREGION Backdrop;   /* RCE_BLEND: where its snapshot of the screen is the base of the blend; NULL: nowhere */
    ULONG Kind;
} REDIR_COMPOSE_ENTRY, *PREDIR_COMPOSE_ENTRY;

/*
 * W is where a window without a surface shows below the translucent windows of Entries (the sheet of glass, a window past
 * the budget, one that was not painted yet). The screen there can already hold a blend of them: reading it back would
 * blend them again. The snapshot of the screen that glassblt.c holds for the lowest translucent window over it is the
 * base there, as it is without composition. W keeps what no translucent window covers.
 */
static VOID
RedirBackdropBelow(PREDIR_COMPOSE_ENTRY Entries, ULONG cEntries, PREGION W)
{
    PREGION Part;
    ULONG i;

    for (i = cEntries; i-- > 0 && REGION_Complexity(W) > NULLREGION; )
    {
        if (Entries[i].Kind != RCE_BLEND)
            continue;
        Part = IntSysCreateRectpRgn(0, 0, 0, 0);
        if (!Part)
            return;
        if (IntGdiCombineRgn(Part, W, Entries[i].Rgn, RGN_AND) > NULLREGION)
        {
            if (!Entries[i].Backdrop)
            {
                IntGdiCombineRgn(W, W, Part, RGN_DIFF);
                Entries[i].Backdrop = Part;
                continue;
            }
            if (IntGdiCombineRgn(Entries[i].Backdrop, Entries[i].Backdrop, Part, RGN_OR) != ERROR)
                IntGdiCombineRgn(W, W, Part, RGN_DIFF);
        }
        REGION_Delete(Part);
    }
}

/* Takes what was never drawn of the window of the record out of W (screen coordinates). FALSE: nothing is left of W */
static BOOL
RedirCutBlank(PREDIR r, PREGION W)
{
    PREGION Blank;
    REDIR_DIRTY Low;
    KIRQL OldIrql;

    /* What mirror DCs drew into the surface is not in the rectangles that a present takes */
    KeAcquireSpinLock(&r->DirtyLock, &OldIrql);
    Low = r->LowDrawn;
    KeReleaseSpinLock(&r->DirtyLock, OldIrql);
    RedirBlankDrawn(r, &Low);
    if (!r->Blank)
        return TRUE;

    Blank = IntSysCreateRectpRgn(0, 0, 0, 0);
    if (Blank)
    {
        if (IntGdiCombineRgn(Blank, r->Blank, NULL, RGN_COPY) > NULLREGION &&
            REGION_bOffsetRgn(Blank, r->pwnd->rcWindow.left, r->pwnd->rcWindow.top))
        {
            IntGdiCombineRgn(W, W, Blank, RGN_DIFF);
        }
        REGION_Delete(Blank);
    }
    return REGION_Complexity(W) > NULLREGION;
}

/* Composes Damage (screen) on the desktop of the desktop window Desk where translucent windows are; Damage is kept */
static VOID
RedirCompose(PWND Desk, PREGION Damage)
{
    PWND Child;
    PREDIR r;
    PREGION Trans = NULL, D = NULL, Remaining = NULL, ScreenRgn = NULL, ScreenOut = NULL, W;
    PREDIR_COMPOSE_ENTRY Entries = NULL;
    ULONG cEntries = 0, cMax = 0, i, Kind;
    RECTL rcDamage, rcBox, rcScreen;
    LONG cx, cy;

    if (!gRedirCompose || !Desk || !Damage || Desk->head.rpdesk != gpdeskInputDesktop || !UserIsEnteredExclusive())
        return;
    if (REGION_GetRgnBox(Damage, &rcDamage) == NULLREGION)
        return;

    /* Where the translucent windows are, in the damage */
    for (Child = Desk->spwndChild; Child; Child = Child->spwndNext)
    {
        if (!(Child->style & WS_VISIBLE))
            continue;
        cMax++;
        if (!RECTL_bIntersectRect(&rcBox, &rcDamage, &Child->rcWindow))
            continue;
        if (RedirTransKind(Child, &r) != TK_BLEND)
            continue;
        W = RedirWindowRgn(Child);
        if (!W)
            continue;
        if (!Trans)
        {
            Trans = W;
            continue;
        }
        IntGdiCombineRgn(Trans, Trans, W, RGN_OR);
        REGION_Delete(W);
    }
    if (!Trans)
        return;

    D = IntSysCreateRectpRgn(0, 0, 0, 0);
    rcScreen = Desk->rcWindow;
    ScreenRgn = IntSysCreateRectpRgnIndirect(&rcScreen);
    if (!D || !ScreenRgn || IntGdiCombineRgn(D, Trans, Damage, RGN_AND) <= NULLREGION ||
        IntGdiCombineRgn(D, D, ScreenRgn, RGN_AND) <= NULLREGION)
    {
        goto done;
    }
    REGION_GetRgnBox(D, &rcBox);
    cx = rcBox.right - rcBox.left;
    cy = rcBox.bottom - rcBox.top;

    /* Top down: which window shows where */
    Entries = ExAllocatePoolWithTag(PagedPool, (cMax + 1) * sizeof(REDIR_COMPOSE_ENTRY), USERTAG_REDIRSURF);
    Remaining = IntSysCreateRectpRgn(0, 0, 0, 0);
    if (!Entries || !Remaining || IntGdiCombineRgn(Remaining, D, NULL, RGN_COPY) == ERROR)
        goto done;
    for (Child = Desk->spwndChild; Child && cEntries < cMax; Child = Child->spwndNext)
    {
        RECTL rcRemaining;

        if (!(Child->style & WS_VISIBLE))
            continue;
        if (REGION_GetRgnBox(Remaining, &rcRemaining) == NULLREGION)
            break;
        if (!RECTL_bIntersectRect(&rcRemaining, &rcRemaining, &Child->rcWindow))
            continue;
        Kind = RedirTransKind(Child, &r);
        if (Kind == TK_HIDDEN)
            continue;
        W = RedirWindowRgn(Child);
        if (!W)
            continue;
        if (Kind == TK_NONE && UserRedirIsSeeThrough(Child))
        {
            /* It covers what is below it only where it was drawn */
            PREGION RgnDrawn = UserRedirCoverRgn(Child);

            if (!RgnDrawn)
            {
                REGION_Delete(W);
                continue;
            }
            IntGdiCombineRgn(W, W, RgnDrawn, RGN_AND);
            REGION_Delete(RgnDrawn);
        }
        if (IntGdiCombineRgn(W, W, Remaining, RGN_AND) <= NULLREGION)
        {
            REGION_Delete(W);
            continue;
        }
        /* A window with a colour key shows what is below it where it was never drawn */
        if (Kind == TK_BLEND && r->bKeyed && r->Blank && !RedirCutBlank(r, W))
        {
            REGION_Delete(W);
            continue;
        }
        Entries[cEntries].Wnd = Child;
        Entries[cEntries].Rgn = W;
        Entries[cEntries].Backdrop = NULL;
        if (Kind == TK_BLEND)
        {
            Entries[cEntries].Kind = RCE_BLEND;
            Entries[cEntries].r = r;
        }
        else
        {
            r = UserGetProp(Child, AtomRedir, TRUE);
            if (r && !r->bTrans && UserRedirHasSurface(Child))
            {
                /* Where it was never drawn, what is below it shows */
                if (r->Blank && !RedirCutBlank(r, W))
                {
                    REGION_Delete(W);
                    continue;
                }
                Entries[cEntries].Kind = RCE_COPY;
                Entries[cEntries].r = r;
            }
            else
            {
                /* No surface of its size: it draws on the screen itself. The pass leaves alone what is over no snapshot */
                IntGdiCombineRgn(Remaining, Remaining, W, RGN_DIFF);
                RedirBackdropBelow(Entries, cEntries, W);
                if (!ScreenOut)
                    ScreenOut = W;
                else
                {
                    IntGdiCombineRgn(ScreenOut, ScreenOut, W, RGN_OR);
                    REGION_Delete(W);
                }
                continue;
            }
            IntGdiCombineRgn(Remaining, Remaining, W, RGN_DIFF);
        }
        cEntries++;
    }
    if (ScreenOut)
    {
        if (IntGdiCombineRgn(D, D, ScreenOut, RGN_DIFF) <= NULLREGION)
            goto done;
        for (i = 0; i < cEntries; i++)
            IntGdiCombineRgn(Entries[i].Rgn, Entries[i].Rgn, ScreenOut, RGN_DIFF);
        REGION_GetRgnBox(D, &rcBox);
        cx = rcBox.right - rcBox.left;
        cy = rcBox.bottom - rcBox.top;
    }
    if (REGION_Complexity(Remaining) > NULLREGION)
    {
        Entries[cEntries].Wnd = Desk;
        Entries[cEntries].r = NULL;
        Entries[cEntries].Rgn = Remaining;
        Entries[cEntries].Backdrop = NULL;
        Entries[cEntries].Kind = RCE_DESKTOP;
        Remaining = NULL;
        cEntries++;
    }

    /* The frame buffer: one, kept, as large as the largest pass so far */
    if (!gRedirFB || gRedirFB->SurfObj.sizlBitmap.cx < cx || gRedirFB->SurfObj.sizlBitmap.cy < cy)
    {
        PSURFACE psurfNew = GreRedirCreateSurface(max(cx, gRedirFB ? gRedirFB->SurfObj.sizlBitmap.cx : 0),
                                                  max(cy, gRedirFB ? gRedirFB->SurfObj.sizlBitmap.cy : 0), NULL);
        if (!psurfNew)
            goto done;
        UserRedirFreeFrameBuffer();
        gRedirFB = psurfNew;
        /* Counted like a surface: windows are refused first when it does not fit */
        gRedirBytes += (SIZE_T)psurfNew->SurfObj.sizlBitmap.cx * psurfNew->SurfObj.sizlBitmap.cy * 4;
    }

    /* Nothing of an earlier pass (or desktop) is left where no layer draws (a surface smaller than its window) */
    if (!GreRedirClearRect(gRedirFB, cx, cy))
        goto done;

    /* The snapshots first: no other entry draws below the blends there. Without one (it was not taken, or given up for a
       newer one) that part of the screen is left as it is */
    for (i = 0; i < cEntries; i++)
    {
        if (Entries[i].Backdrop &&
            !GlassBackdropCompose(UserHMGetHandle(Entries[i].Wnd), &Entries[i].Wnd->rcWindow, gRedirFB, rcBox.left, rcBox.top,
                                  Entries[i].Backdrop) &&
            IntGdiCombineRgn(D, D, Entries[i].Backdrop, RGN_DIFF) <= NULLREGION)
        {
            goto done;
        }
    }

    /* Bottom up; a layer that cannot be drawn ends the pass (nothing half drawn goes to the screen) */
    for (i = cEntries; i-- > 0; )
    {
        PREDIR_COMPOSE_ENTRY e = &Entries[i];
        REDIR_LAYER Layer;
        BOOL bOk = TRUE;

        switch (e->Kind)
        {
            case RCE_COPY:
                RtlZeroMemory(&Layer, sizeof(Layer));
                Layer.psurf = e->r->psurf;
                Layer.x = e->Wnd->rcWindow.left;
                Layer.y = e->Wnd->rcWindow.top;
                Layer.Mode = REDIRMODE_COPY;
                bOk = GreRedirComposeLayer(gRedirFB, rcBox.left, rcBox.top, &Layer, e->Rgn);
                break;
            case RCE_BLEND:
                RedirLayerFor(e->Wnd, e->r, &Layer);
                bOk = GreRedirComposeLayer(gRedirFB, rcBox.left, rcBox.top, &Layer, e->Rgn);
                break;
            default: /* RCE_DESKTOP */
                if (!RedirComposeDesktop(gRedirFB, rcBox.left, rcBox.top, e->Rgn))
                {
                    /* The background could not be painted (no memory): that part of the screen is left as it is
                       (never black, never read back); the windows over it wait for the next pass */
                    if (IntGdiCombineRgn(D, D, e->Rgn, RGN_DIFF) <= NULLREGION)
                        goto done;
                }
                break;
        }
        if (!bOk)
            goto done;
    }

    /* To the screen, in one blit */
    GreRedirPresent(gRedirFB, D, rcBox.left, rcBox.top);
    gRedirComposes++;
    TRACE("Compose %lu: (%ld,%ld)-(%ld,%ld), %lu layers, %Iu of %Iu bytes in use\n", gRedirComposes,
          rcBox.left, rcBox.top, rcBox.right, rcBox.bottom, cEntries, gRedirBytes, gRedirBudget);

done:
    if (Entries)
    {
        for (i = 0; i < cEntries; i++)
        {
            REGION_Delete(Entries[i].Rgn);
            if (Entries[i].Backdrop)
                REGION_Delete(Entries[i].Backdrop);
        }
        ExFreePoolWithTag(Entries, USERTAG_REDIRSURF);
    }
    if (Remaining)
        REGION_Delete(Remaining);
    if (ScreenRgn)
        REGION_Delete(ScreenRgn);
    if (ScreenOut)
        REGION_Delete(ScreenOut);
    if (D)
        REGION_Delete(D);
    REGION_Delete(Trans);
}

/* Whether a translucent window of the desktop window Desk overlaps prc: no pass is needed otherwise */
static BOOL
RedirTransNear(PWND Desk, const RECTL *prc)
{
    PWND Child;
    PREDIR r;
    RECTL rc;

    for (Child = Desk->spwndChild; Child; Child = Child->spwndNext)
    {
        if ((Child->style & WS_VISIBLE) && RECTL_bIntersectRect(&rc, prc, &Child->rcWindow) &&
            RedirTransKind(Child, &r) == TK_BLEND)
        {
            return TRUE;
        }
    }
    return FALSE;
}

/* vis.c, level 2: Wnd is painted into the surface of a top-level window (of any size: one that was just resized is brought
   to its new size by the next DC) that a composed window overlaps, and that is not itself composed */
BOOL
FASTCALL
UserRedirIsBelowComposed(PWND Wnd)
{
    PWND Root;
    PREDIR r;

    if (!gRedirCompose)
        return FALSE;
    Root = UserRedirRootFor(Wnd);
    r = Root ? UserGetProp(Root, AtomRedir, TRUE) : NULL;
    return r && !r->bTrans && RedirTransNear(Root->spwndParent, &Root->rcWindow);
}

/* Composes a rectangle of the screen on Wnd's desktop (level 2) */
static VOID
RedirComposeRect(PWND Wnd, const RECTL *prc)
{
    PREGION Rgn;
    PWND Desk = Wnd ? Wnd->spwndParent : NULL;

    if (!gRedirCompose || !Desk || !UserIsDesktopWindow(Desk) || RECTL_bIsEmptyRect(prc) || !RedirTransNear(Desk, prc))
        return;
    Rgn = IntSysCreateRectpRgnIndirect(prc);
    if (Rgn)
    {
        RedirCompose(Desk, Rgn);
        REGION_Delete(Rgn);
    }
}

/* winpos.c, level 2: a top-level window moved, changed size, z-order or region, or was shown or hidden */
VOID
FASTCALL
UserRedirLayoutChanged(PWND Wnd, const RECTL *prcOld)
{
    PREGION Rgn, New;
    RECTL rcBoth;

    if (!gRedirCompose || !Wnd || !Wnd->spwndParent || !UserIsDesktopWindow(Wnd->spwndParent))
        return;
    RECTL_bUnionRect(&rcBoth, prcOld, &Wnd->rcWindow);
    if (!RedirTransNear(Wnd->spwndParent, &rcBoth))
        return;
    Rgn = IntSysCreateRectpRgnIndirect(prcOld);
    New = IntSysCreateRectpRgnIndirect(&Wnd->rcWindow);
    if (Rgn && New && IntGdiCombineRgn(Rgn, Rgn, New, RGN_OR) != ERROR)
        RedirCompose(Wnd->spwndParent, Rgn);
    if (New)
        REGION_Delete(New);
    if (Rgn)
        REGION_Delete(Rgn);
}

/* Level 2: the window is not one of UpdateLayeredWindow any more: the snapshot of the screen that was taken for its content
   goes (that of a glass window stays: it is still blended over it) */
VOID
FASTCALL
UserRedirDropSnapshot(PWND Wnd)
{
    if (gRedirCompose && !UserGetProp(Wnd, gpsi->atomFrostedWindowProp, TRUE))
        GlassBackdropDrop(UserHMGetHandle(Wnd));
}

/* layered.c, level 2: SetLayeredWindowAttributes for a window of UpdateLayeredWindow: its content comes from painting again (the caller invalidates it) */
VOID
FASTCALL
UserRedirLayeredSet(PWND Wnd)
{
    if (!gRedirCompose || !Wnd)
        return;
    UserRedirDropSnapshot(Wnd);
    if (!RedirIsUlwWnd(Wnd))
        return;
    UserRedirDetachWindow(Wnd);
    DceResetActiveDCEs(Wnd);
}

static VOID RedirPresentRect(PREDIR r, const REDIR_DIRTY *pd);

/*
 * layered.c, level 2: SetLayeredWindowAttributes gave the window Wnd a colour key, a new one or none, or changed what goes
 * with it (bWasKeyed: it had one). What it has drawn stays in its surface: only how that is shown changes. A window
 * past the limits of the translucent ones goes on being shown opaque, until this is called again, or it is hidden and
 * shown again, while there is room.
 */
VOID
FASTCALL
UserRedirKeyChanged(PWND Wnd, BOOL bWasKeyed)
{
    BOOL bKeyed = UserIsKeyedWindow(Wnd), bShown;
    PREDIR r;

    if (!gRedirCompose || (!bKeyed && !bWasKeyed) || !Wnd->spwndParent || !UserIsDesktopWindow(Wnd->spwndParent))
        return;
    r = UserGetProp(Wnd, AtomRedir, TRUE);
    /* Past the limits: no snapshot either, there are few places for them */
    if (bKeyed && r && !r->bUlw && !r->bKeyed && !RedirTransAllowed(r, r->cx, r->cy))
        return;
    bShown = (Wnd->style & WS_VISIBLE) && Wnd->head.rpdesk == gpdeskInputDesktop;
    if (bKeyed && bShown && (!bWasKeyed || (r && !r->bKeyed)))
    {
        /* Nothing holds what a window without a surface shows below it: the screen as it is now is the base there */
        GlassBackdropPrepare(UserHMGetHandle(Wnd), &Wnd->rcWindow);
    }
    else if (!bKeyed)
    {
        UserRedirDropSnapshot(Wnd);
    }
    if (!r || r->bUlw)
        return;
    if (bKeyed != r->bKeyed)
    {
        r->bKeyed = r->bTrans = (BOOLEAN)bKeyed;
        DceResetActiveDCEs(Wnd);
    }
    if (bShown)
        RedirPresentRect(r, NULL);
}

/*
 * layered.c, level 2: UpdateLayeredWindow, after the window was moved and sized (prcOld: its rectangle
 * before). The content of hdcSrc (or prcDirty of it) replaces the surface's; it is blended with what is below
 * at every compose pass. FALSE: not done here (a child window, or no surface), the caller draws as before.
 */
BOOL
FASTCALL
UserRedirUpdateLayered(
    PWND Wnd,
    const RECTL *prcOld,
    HDC hdcSrc,
    const POINT *pptSrc,
    const RECT *prcDirty,
    const BLENDFUNCTION *pBlend,
    COLORREF crKey,
    DWORD dwFlags,
    PBOOL pbRet)
{
    PREDIR r;
    RECTL rc;
    BOOL bAlpha = FALSE, bCopied = FALSE;

    *pbRet = FALSE;
    if (!gRedirCompose || !Wnd || !Wnd->spwndParent || !UserIsDesktopWindow(Wnd->spwndParent) ||
        UserIsMessageWindow(Wnd) || (Wnd->state & WNDS_DESTROYED) || (Wnd->state2 & WNDS2_INDESTROY))
    {
        return FALSE;
    }
    if (!hdcSrc && !RedirIsUlwWnd(Wnd))
    {
        /* No content given yet: nothing is shown, as for a layered window not set */
        *pbRet = TRUE;
        return TRUE;
    }
    r = UserRedirGet(Wnd);
    if (!r)
        return FALSE;
    if (hdcSrc)
    {
        BOOL bWhole;

        RECTL_vSetRect(&rc, 0, 0, r->cx, r->cy);
        bWhole = !prcDirty;
        if (prcDirty && !RECTL_bIntersectRect(&rc, &rc, (const RECTL *)prcDirty))
            RECTL_vSetEmptyRect(&rc);
        if (prcDirty && rc.left == 0 && rc.top == 0 && rc.right == r->cx && rc.bottom == r->cy)
            bWhole = TRUE;
        if (!RECTL_bIsEmptyRect(&rc))
        {
            if (!GreRedirLoadFromDC(r->psurf, hdcSrc, pptSrc ? pptSrc->x : 0, pptSrc ? pptSrc->y : 0, &rc, &bAlpha, &bCopied))
            {
                /* Not a memory DC with a bitmap, or its bits could not be read (verify the error code on the oracle) */
                if (!r->bUlw)
                    UserRedirDetachWindow(Wnd);
                EngSetLastError(ERROR_INVALID_PARAMETER);
                return TRUE;
            }
            /* The alpha of the whole content: taken from a full update, or the first one; a partial update of
               another format does not change how the rest is blended. A source range wholly outside the source
               bitmap copied nothing: the content (and how it is blended) stays as it was */
            if (bCopied && (bWhole || !r->bUlw || r->bUlwEmpty))
            {
                r->bUlwAlpha = (BOOLEAN)bAlpha;
                r->bUlwEmpty = FALSE;
            }
        }
    }
    if (!r->bUlw)
    {
        /* Nothing was copied: the surface is zero, with alpha of its own that is transparent */
        if (!bCopied)
            r->bUlwAlpha = r->bUlwEmpty = TRUE;
        /* From now on GDI drawing into it shows nothing: its DCs get an empty visible region (windc.c) */
        r->bUlw = TRUE;
        /* One that is held from before the window had any content was left on the screen until now */
        DceRedirAttachHeld(r);
        DceResetActiveDCEs(Wnd);
    }
    /* A call without a source that names no way to blend (it only moves the window) leaves how the content is blended; one
       that does gives a new alpha or key, and whether the content has alpha of its own stays as it was */
    if (hdcSrc || (dwFlags & (ULW_ALPHA | ULW_COLORKEY | ULW_OPAQUE)))
    {
        BYTE AlphaFormat = r->UlwBlend.AlphaFormat;

        r->UlwFlags = dwFlags;
        r->UlwBlend = *pBlend;
        if (!hdcSrc)
            r->UlwBlend.AlphaFormat = AlphaFormat;
        r->UlwKey = crKey;
    }
    *pbRet = TRUE;

    if (Wnd->style & WS_VISIBLE)
    {
        PREGION Rgn = IntSysCreateRectpRgnIndirect(prcOld);
        PREGION New = IntSysCreateRectpRgnIndirect(&Wnd->rcWindow);

        if (Rgn && New && IntGdiCombineRgn(Rgn, Rgn, New, RGN_OR) != ERROR)
            RedirCompose(Wnd->spwndParent, Rgn);
        if (New)
            REGION_Delete(New);
        if (Rgn)
            REGION_Delete(Rgn);
    }
    return TRUE;
}

/*
 * Level 2: the window Root of the record r drew Drawn (screen coordinates) into its surface. The sheets of glass above it
 * are not composed: each was blended on the screen over a snapshot of what was below it. Where Root is the next window
 * below the glass, the snapshot takes what Root shows now, and the glass window paints where that changed, which blends
 * it again. Where another window lies between the two, the snapshot stays: it shows that window. With gRedirCompose
 * FALSE the snapshot stays everywhere.
 */
static VOID
RedirRefreshGlassAbove(PREDIR r, PWND Root, PREGION Drawn)
{
    PWND Glass, Between;
    PREDIR rTrans;
    PREGION Part, W;
    RECTL rcDrawn, rc;

    if (!gRedirCompose || !UserIsEnteredExclusive() || REGION_GetRgnBox(Drawn, &rcDrawn) == NULLREGION)
        return;

    for (Glass = Root->spwndPrev; Glass; Glass = Glass->spwndPrev)
    {
        if (!(Glass->style & WS_VISIBLE) || !RECTL_bIntersectRect(&rc, &rcDrawn, &Glass->rcWindow) ||
            !RedirIsGlassSheet(Glass) || RedirTransKind(Glass, &rTrans) != TK_NONE)
        {
            continue;
        }
        /* Asked before any region is made: only a few sheets have a snapshot. What the glass window covers here is not
           on the screen, so its process gets it under the same rule as a DC of Root. */
        if (!GlassBackdropHas(UserHMGetHandle(Glass), &Glass->rcWindow) || !UserRedirMayReachFrom(Glass->head.pti, Root))
            continue;
        Part = RedirWindowRgn(Glass);
        if (!Part)
            continue;
        W = RedirWindowRgn(Root);
        if (!W || IntGdiCombineRgn(W, W, Drawn, RGN_AND) <= NULLREGION ||
            IntGdiCombineRgn(Part, Part, W, RGN_AND) <= NULLREGION)
        {
            goto next;
        }
        for (Between = Root->spwndPrev; Between != Glass; Between = Between->spwndPrev)
        {
            PREGION RgnBetween;
            INT Left;

            if (!(Between->style & WS_VISIBLE) || !RECTL_bIntersectRect(&rc, &rcDrawn, &Between->rcWindow) ||
                RedirTransKind(Between, &rTrans) == TK_HIDDEN)
            {
                continue;
            }
            RgnBetween = RedirWindowRgn(Between);
            if (!RgnBetween)
                goto next;
            Left = IntGdiCombineRgn(Part, Part, RgnBetween, RGN_DIFF);
            REGION_Delete(RgnBetween);
            if (Left <= NULLREGION)
                goto next;
        }
        if (GlassBackdropRefresh(UserHMGetHandle(Glass), &Glass->rcWindow, r->psurf, Root->rcWindow.left, Root->rcWindow.top,
                                 Part, &rc))
        {
            PREGION Changed = IntSysCreateRectpRgnIndirect(&rc);

            if (Changed)
            {
                /* The glass window is not erased: the pixels it has stay until it has painted (its children are) */
                IntInvalidateWindows(Glass, Changed, RDW_INVALIDATE | RDW_ALLCHILDREN);
                REGION_Delete(Changed);
            }
        }
next:
        if (W)
            REGION_Delete(W);
        REGION_Delete(Part);
    }
}

/* Copies pd (surface coordinates; NULL: all) of the window's surface onto the screen through its visible region */
static VOID
RedirPresentRect(PREDIR r, const REDIR_DIRTY *pd)
{
    PWND Root = r->pwnd;
    PREGION Rgn, Clip;
    RECTL rc;
    ULONG i;

    if (!Root || Root->head.rpdesk != gpdeskInputDesktop)
        return;
    if (UserRedirRootFor(Root) != Root)
    {
        /* Hidden, layered or glass now: it draws on the screen again */
        UserRedirDetachWindow(Root);
        return;
    }
    if (pd)
    {
        rc = pd->rcBound;
        RECTL_vOffsetRect(&rc, Root->rcWindow.left, Root->rcWindow.top);
    }
    else
    {
        rc = Root->rcWindow;
    }
    /* Level 2: a translucent window is composed with what is below it */
    if (r->bTrans)
    {
        if (Root->style & WS_VISIBLE)
            RedirComposeRect(Root, &rc);
        gRedirPresents++;
        return;
    }
    /* All of it (the window moved or came to the top): what it still has to paint is not shown from the surface, except
       of a see-through window, which covers there with what it drew before */
    if (!pd && Root->hrgnUpdate == HRGN_WINDOW && !RedirIsSeeThrough(r))
        return;
    Rgn = VIS_ComputeVisibleRegion(Root, FALSE, FALSE, TRUE);
    if (!Rgn)
        return;
    if (!pd && RedirIsSeeThrough(r))
    {
        /* Where it was not drawn, the screen goes on showing what is below it */
        PREGION RgnDrawn = RedirDrawnRgn(r);

        if (!RgnDrawn)
        {
            REGION_Delete(Rgn);
            return;
        }
        IntGdiCombineRgn(Rgn, Rgn, RgnDrawn, RGN_AND);
        REGION_Delete(RgnDrawn);
    }
    else if (!pd && Root->hrgnUpdate)
    {
        /* As where it is uncovered (UserRedirExpose), and as the screen copy of a move leaves out the update region
           without redirection: that part shows what the window paints, not what the surface held before */
        PREGION RgnUpdate = REGION_LockRgn(Root->hrgnUpdate);

        if (RgnUpdate)
        {
            IntGdiCombineRgn(Rgn, Rgn, RgnUpdate, RGN_DIFF);
            REGION_UnlockRgn(RgnUpdate);
        }
    }
    if (!pd)
    {
        /* Where a thread of a lower level drew without the surface getting it: the window paints it */
        PREGION RgnCov = RedirLowCovSplit(r, Root, Rgn);

        if (RgnCov)
        {
            IntInvalidateWindows(Root, RgnCov, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
            REGION_Delete(RgnCov);
        }
    }
    if (pd)
    {
        /* Only what was drawn: the rectangles (their bounding box if the region cannot be made) */
        Clip = IntSysCreateRectpRgnIndirect(&pd->arc[0]);
        for (i = 1; Clip && i < pd->c; i++)
        {
            if (!REGION_UnionRectWithRgn(Clip, &pd->arc[i]))
            {
                REGION_Delete(Clip);
                Clip = NULL;
            }
        }
        if (Clip && !REGION_bOffsetRgn(Clip, Root->rcWindow.left, Root->rcWindow.top))
        {
            /* The window is too far out for the offset: what was drawn is not known in screen coordinates */
            REGION_Delete(Clip);
            Clip = NULL;
            rc = Root->rcWindow;
        }
        if (Clip)
            RedirRefreshGlassAbove(r, Root, Clip);
        else
            Clip = IntSysCreateRectpRgnIndirect(&rc);
        if (Clip)
        {
            IntGdiCombineRgn(Rgn, Rgn, Clip, RGN_AND);
            REGION_Delete(Clip);
        }
    }
    GreRedirPresent(r->psurf, Rgn, Root->rcWindow.left, Root->rcWindow.top);
    REGION_Delete(Rgn);
    gRedirPresents++;
    /* Level 2: translucent windows over what it drew show it through them */
    RedirComposeRect(Root, &rc);
}

/*
 * WS_EX_TRANSPARENT was given to the window or taken from it. All that a window without the style holds counts as drawn.
 * When the style goes, nothing changes: where the window was not drawn it goes on showing what is below it, also after
 * it was hidden and shown again.
 */
VOID
FASTCALL
UserRedirSeeThroughChanged(PWND Wnd)
{
    PREDIR r;
    REDIR_DIRTY Low;
    KIRQL OldIrql;

    if (!gRedirOn || !Wnd)
        return;
    r = UserGetProp(Wnd, AtomRedir, TRUE);
    if (!r)
        return;
    if (!(Wnd->ExStyle & WS_EX_TRANSPARENT))
    {
        r->bSeeThrough = TRUE;
        /* Also with the surface that it gets when it is shown again after it was hidden */
        if (AtomRedirSeen && !UserGetProp(Wnd, AtomRedirSeen, TRUE))
            UserSetProp(Wnd, AtomRedirSeen, (HANDLE)1, TRUE);
        return;
    }
    /* Given back: what was drawn is known already */
    if (r->bSeeThrough)
        return;
    if (r->Drawn)
        REGION_Delete(r->Drawn);
    r->Drawn = IntSysCreateRectpRgn(0, 0, r->cx, r->cy);
    KeAcquireSpinLock(&r->DirtyLock, &OldIrql);
    Low = r->LowDrawn;
    r->LowDrawn.c = 0;
    KeReleaseSpinLock(&r->DirtyLock, OldIrql);
    RedirBlankDrawn(r, &Low);
}

/* The window region of Wnd is about to change: the record keeps the old one until UserRedirWindowRgnChanged */
VOID
FASTCALL
UserRedirWindowRgnChanging(PWND Wnd)
{
    PREDIR r = gRedirOn ? UserGetProp(Wnd, AtomRedir, TRUE) : NULL;
    PREGION WndRgn;

    if (!r)
        return;
    if (r->RgnBefore)
    {
        REGION_Delete(r->RgnBefore);
        r->RgnBefore = NULL;
    }
    /* Without a region all of the window was in it: no part of it is new */
    if (!Wnd->hrgnClip)
        return;
    WndRgn = REGION_LockRgn(Wnd->hrgnClip);
    if (!WndRgn)
        return;
    r->RgnBefore = IntSysCreateRectpRgn(0, 0, 0, 0);
    if (r->RgnBefore && IntGdiCombineRgn(r->RgnBefore, WndRgn, NULL, RGN_COPY) == ERROR)
    {
        REGION_Delete(r->RgnBefore);
        r->RgnBefore = NULL;
    }
    REGION_UnlockRgn(WndRgn);
}

/*
 * The window region of Wnd changed. What a see-through window drew before is shown where the new region lets it, also
 * where the window is to paint now: it may draw nothing there, and what is below it is not drawn there either.
 *
 * Any other window paints what the new region adds. SetWindowPos invalidates of it what shows on the screen; what is
 * covered or off the screen is invalidated here, or the surface would show there, later, what was never drawn.
 */
VOID
FASTCALL
UserRedirWindowRgnChanged(PWND Wnd)
{
    PREDIR r = gRedirOn ? UserGetProp(Wnd, AtomRedir, TRUE) : NULL;
    PREGION Before, Added, Vis;

    if (!r)
        return;
    Before = r->RgnBefore;
    r->RgnBefore = NULL;
    if (UserRedirHasSurface(Wnd))
    {
        if (UserRedirIsSeeThrough(Wnd))
        {
            UserRedirWindowMoved(Wnd);
        }
        else if (Before && !(Wnd->style & WS_MINIMIZE) && !UserRedirNoPaint(Wnd) && UserRedirMayReach(Wnd) &&
                 (Added = RedirWindowRgn(Wnd)) != NULL)
        {
            Vis = VIS_ComputeVisibleRegion(Wnd, FALSE, FALSE, TRUE);
            if (REGION_bOffsetRgn(Before, Wnd->rcWindow.left, Wnd->rcWindow.top) &&
                IntGdiCombineRgn(Added, Added, Before, RGN_DIFF) > NULLREGION &&
                (!Vis || IntGdiCombineRgn(Added, Added, Vis, RGN_DIFF) > NULLREGION))
            {
                IntInvalidateWindows(Wnd, Added, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
            }
            if (Vis)
                REGION_Delete(Vis);
            REGION_Delete(Added);
        }
    }
    if (Before)
        REGION_Delete(Before);
}

/*
 * What was drawn goes to the screen. Every primitive that draws into a surface marks what it wrote, so a paint that
 * drew nothing (a window that only validates, or paints later from a timer) presents nothing, as a ReleaseDC.
 */
static VOID
RedirPresentDirty(PREDIR r)
{
    REDIR_DIRTY Dirty;

    if (RedirTakeDirty(r, &Dirty))
        RedirPresentRect(r, &Dirty);
}

/*
 * A thread of a lower integrity level than the window's process takes a DC of the top-level window Root (windc.c).
 * Such a thread never reaches the surface (UserRedirMayReach): its DC is a screen DC, it draws and reads on the screen
 * through the window's visible region, as without surfaces. What it draws is not in the surface by itself, which would
 * go on holding what the window showed while the screen shows more, and every later uncovering of the window (a popup
 * that closes, a window moved away) would bring the old picture back, over what the process drew. Chromium and
 * Electron do exactly this: their sandboxed GPU process presents the page into the browser's window.
 *
 * The window keeps its surface: the DC is bound to the window's record as a mirror (windc.c, GreRedirBindLowDC), and
 * every drawing primitive of it copies what it wrote on the screen into the surface (UserRedirMirrorBegin/Uncertain,
 * GreRedirMirrorDrawn). Only when that cannot be done (the DC is held locked by another process), UserRedirLowerDraw is
 * the fallback: what the medium-integrity thread drew into the surface and is not on the screen yet is shown, the
 * surface goes, and the window is painted as without surfaces (what is uncovered gets WM_PAINT), for good.
 */
static VOID
RedirMarkLower(PWND Root)
{
    if (AtomRedirLow && Root && !UserGetProp(Root, AtomRedirLow, TRUE))
        UserSetProp(Root, AtomRedirLow, (HANDLE)1, TRUE);
}

VOID
FASTCALL
UserRedirLowerDraw(PWND Root)
{
    PREDIR r;

    if (!gRedirOn || !Root)
        return;
    r = UserGetProp(Root, AtomRedir, TRUE);
    if (r)
    {
        RedirPresentDirty(r);
        UserRedirDetachWindow(Root);
    }
    RedirMarkLower(Root);
}

/*
 * GDI (no USER lock, the DC and the device lock held): the surface of the record a mirror DC is bound to, with a reference
 * of its own for the caller (UserRedirMirrorEnd). FALSE: the window has no surface now.
 */
BOOL
FASTCALL
UserRedirMirrorBegin(PVOID pv, PSURFACE *ppsurf)
{
    PREDIR r = pv;
    PSURFACE psurf;
    KIRQL OldIrql;

    *ppsurf = NULL;
    if (!r || r->Magic != REDIR_MAGIC)
    {
        ASSERT(FALSE);
        return FALSE;
    }
    KeAcquireSpinLock(&r->DirtyLock, &OldIrql);
    psurf = r->pwnd ? r->psurf : NULL;
    if (psurf)
        GDIOBJ_vReferenceObjectByPointer(&psurf->BaseObject);
    KeReleaseSpinLock(&r->DirtyLock, OldIrql);
    *ppsurf = psurf;
    return psurf != NULL;
}

/* GDI: what a mirror DC drew in prc (surface coordinates) is in the surface now. The style of the window is not looked at
   without the USER lock: RedirDrawnRgn uses the rectangles or forgets them. */
VOID
FASTCALL
UserRedirMirrorCopied(PVOID pv, const RECTL *prc)
{
    PREDIR r = pv;
    KIRQL OldIrql;

    if (!r || r->Magic != REDIR_MAGIC)
        return;
    KeAcquireSpinLock(&r->DirtyLock, &OldIrql);
    RedirDirtyAdd(&r->LowDrawn, prc);
    KeReleaseSpinLock(&r->DirtyLock, OldIrql);
}

VOID
FASTCALL
UserRedirMirrorEnd(PSURFACE psurf)
{
    GDIOBJ_vDereferenceObject(&psurf->BaseObject);
}

/*
 * GDI: a mirror DC drew in prcl (surface coordinates) where the surface was not given what it drew: where its visible
 * region does not hold the drawn rectangle (covered, clipped by children), or beyond what one primitive copies. What
 * is shown of the window there from its surface may be older than the screen was: not shown from it when it is
 * uncovered (RedirLowCovSplit), the window gets WM_PAINT for it.
 */
VOID
FASTCALL
UserRedirMirrorUncertain(PVOID pv, const RECTL *prcl)
{
    PREDIR r = pv;
    RECTL rc;
    KIRQL OldIrql;

    if (!r || r->Magic != REDIR_MAGIC)
    {
        ASSERT(FALSE);
        return;
    }
    rc = *prcl;
    RECTL_vMakeWellOrdered(&rc);
    rc.left = max(rc.left, 0);
    rc.top = max(rc.top, 0);
    rc.right = min(rc.right, r->cx);
    rc.bottom = min(rc.bottom, r->cy);
    if (rc.left >= rc.right || rc.top >= rc.bottom)
        return;
    KeAcquireSpinLock(&r->DirtyLock, &OldIrql);
    RedirDirtyAdd(&r->LowCov, &rc);
    KeReleaseSpinLock(&r->DirtyLock, OldIrql);
}

/*
 * Part (screen coordinates, USER lock) is about to be shown from the window's surface. What of it a mirror DC drew without
 * the surface getting it (LowCov) is taken out of Part and returned (screen coordinates; NULL when there is none), for
 * the caller to leave to WM_PAINT. The marks lose what lies in Part: the window paints all of it.
 */
static PREGION
RedirLowCovSplit(PREDIR r, PWND Root, PREGION Part)
{
    REDIR_DIRTY Cov, New;
    PREGION RgnAll, RgnCov, RgnRem, Tmp;
    KIRQL OldIrql;
    ULONG i;

    if (r->LowCov.c == 0)
        return NULL;
    KeAcquireSpinLock(&r->DirtyLock, &OldIrql);
    Cov = r->LowCov;
    KeReleaseSpinLock(&r->DirtyLock, OldIrql);

    /* All the marks, in screen coordinates */
    RgnAll = IntSysCreateRectpRgn(0, 0, 0, 0);
    if (!RgnAll)
        return NULL;
    for (i = 0; i < Cov.c; i++)
    {
        RECTL rc = Cov.arc[i];

        RECTL_vOffsetRect(&rc, Root->rcWindow.left, Root->rcWindow.top);
        Tmp = IntSysCreateRectpRgnIndirect(&rc);
        if (!Tmp)
            continue;
        IntGdiCombineRgn(RgnAll, RgnAll, Tmp, RGN_OR);
        REGION_Delete(Tmp);
    }
    RgnCov = IntSysCreateRectpRgn(0, 0, 0, 0);
    RgnRem = IntSysCreateRectpRgn(0, 0, 0, 0);
    if (!RgnCov || !RgnRem ||
        IntGdiCombineRgn(RgnCov, RgnAll, Part, RGN_AND) <= NULLREGION)
    {
        /* None of it is shown now */
        if (RgnCov)
            REGION_Delete(RgnCov);
        if (RgnRem)
            REGION_Delete(RgnRem);
        REGION_Delete(RgnAll);
        return NULL;
    }
    /* What of the marks stays: what is not in Part (the window paints what Part shows of it) */
    if (IntGdiCombineRgn(RgnRem, RgnAll, Part, RGN_DIFF) != ERROR)
    {
        RtlZeroMemory(&New, sizeof(New));
        for (i = 0; i < RgnRem->rdh.nCount; i++)
        {
            RECTL rc = RgnRem->Buffer[i];

            RECTL_vOffsetRect(&rc, -Root->rcWindow.left, -Root->rcWindow.top);
            RedirDirtyAdd(&New, &rc);
        }
        /* Only if the list is as it was read (a draw that came meanwhile keeps its mark) */
        KeAcquireSpinLock(&r->DirtyLock, &OldIrql);
        if (r->LowCov.c == Cov.c && RtlEqualMemory(r->LowCov.arc, Cov.arc, Cov.c * sizeof(RECTL)))
            r->LowCov = New;
        KeReleaseSpinLock(&r->DirtyLock, OldIrql);
    }
    IntGdiCombineRgn(Part, Part, RgnCov, RGN_DIFF);
    REGION_Delete(RgnRem);
    REGION_Delete(RgnAll);
    return RgnCov;
}

/* The top-level window Wnd is one that a process of a lower integrity level has drawn into (UserRedirLowerDraw): it has no surface and never will */
BOOL
FASTCALL
UserRedirLowerDrawn(PWND Wnd)
{
    return gRedirOn && Wnd && AtomRedirLow && UserGetProp(Wnd, AtomRedirLow, TRUE) != NULL;
}

/*
 * A DC bound to the record is released (ReleaseDC or EndPaint): what it drew goes to the screen.
 *
 * bScroll: the DC scrolled (ScrollWindowEx's DC, or a window DC passed to ScrollDC, windc.c DCE_REDIR_SCROLLED). A
 * scroll moves the whole scrolled rectangle, so each one copied to the screen costs as much as the scroll on the
 * screen itself, on top of the scroll in the surface.
 *
 * Scrolls that follow each other within a frame (a list or text scrolled in a loop) are the exception: the first
 * scroll after a pause is shown at once, and while the next ones come within a frame of the one before, the window is
 * shown once per frame, by the release that finds the frame over, so the screen never shows the scrolled part
 * without the exposed one (what is painted into the window after a scroll waits in the same way). The frame timer
 * shows what is left when the releases stop presenting (two frames without one), not before, so the raw input thread
 * does not copy the window on another processor while the scrolling thread draws into it. What is shown is the same,
 * a few frames later at the end of a burst, and a loop of scrolls copies once per frame instead of once per scroll.
 *
 * The burst state is the top-level window's (the record's), not the scrolled child's: scrolls of two children of one
 * window in turn are one burst, and a child's paint during the burst of another waits for the frame too.
 */
VOID
FASTCALL
UserRedirReleased(PVOID pv, BOOL bScroll)
{
    PREDIR r = pv;
    LONGLONG Now;

    if (!r->pwnd)
        return;
    if (bScroll)
    {
        BOOL bBurst;

        Now = KeQueryPerformanceCounter(NULL).QuadPart;
        bBurst = Now - r->LastScroll < gRedirFrameQpc;
        r->LastScroll = Now;
        if (bBurst)
        {
            r->HoldUntil = Now + gRedirFrameQpc;
            if (Now - r->LastPresent < gRedirFrameQpc)
            {
                r->LastDefer = Now;
                RedirArmTail();
                return;
            }
        }
        r->LastPresent = Now;
    }
    else if (r->HoldUntil)
    {
        Now = KeQueryPerformanceCounter(NULL).QuadPart;
        if (Now < r->HoldUntil)
        {
            if (Now - r->LastPresent < gRedirFrameQpc)
            {
                r->LastDefer = Now;
                RedirArmTail();
                return;
            }
            r->LastPresent = Now;
        }
        else
        {
            r->HoldUntil = 0;
        }
    }
    RedirPresentDirty(r);
}

/* The window moved: all of its content goes to its new place */
VOID
FASTCALL
UserRedirWindowMoved(PWND Wnd)
{
    PREDIR r;
    REDIR_DIRTY Dirty;

    if (!gRedirOn || !Wnd)
        return;
    r = UserGetProp(Wnd, AtomRedir, TRUE);
    if (r)
    {
        RedirTakeDirty(r, &Dirty);
        RedirPresentRect(r, NULL);
    }
}

/* What was drawn into the window and is not on the screen yet goes there now */
VOID
FASTCALL
UserRedirShowDrawn(PWND Wnd)
{
    PREDIR r;

    if (!gRedirOn || !Wnd)
        return;
    r = UserGetProp(Wnd, AtomRedir, TRUE);
    if (r)
        RedirPresentDirty(r);
}

/* All of the window was drawn into at once, as by its background brush */
BOOL
FASTCALL
UserRedirIsFilled(PWND Wnd)
{
    PREDIR r = gRedirOn ? UserGetProp(Wnd, AtomRedir, TRUE) : NULL;

    return r && r->Filled;
}

/*
 * Level 2: takes out of Rgn (coordinates of the window Wnd) what lies under composed windows over it, at its place and at
 * the one dx, dy before it: the screen shows a blend there, not the window's pixels.
 */
static VOID
RedirCutComposed(PWND Wnd, PREGION Rgn, LONG dx, LONG dy)
{
    PWND Sibling;
    PREGION W;

    if (!gRedirCompose)
        return;
    for (Sibling = Wnd->spwndParent->spwndChild; Sibling; Sibling = Sibling->spwndNext)
    {
        if (Sibling == Wnd || !(Sibling->style & WS_VISIBLE) || !UserRedirIsComposed(Sibling))
            continue;
        W = RedirWindowRgn(Sibling);
        if (!W)
        {
            REGION_SetRectRgn(Rgn, 0, 0, 0, 0);
            return;
        }
        REGION_bOffsetRgn(W, -Wnd->rcWindow.left, -Wnd->rcWindow.top);
        IntGdiCombineRgn(Rgn, Rgn, W, RGN_DIFF);
        REGION_bOffsetRgn(W, dx, dy);
        IntGdiCombineRgn(Rgn, Rgn, W, RGN_DIFF);
        REGION_Delete(W);
    }
}

/*
 * The top-level window Wnd moved by dx, dy and keeps its size. RgnPending (window coordinates) is what was visible of it
 * before and is visible now, and is in its update region: UserRedirWindowMoved does not show it from the surface. The
 * window takes the pixels the screen shows there along, as Windows does, until it paints. To be called while the
 * screen still shows the window at its old place.
 */
VOID
FASTCALL
UserRedirMovePending(PWND Wnd, PREGION RgnPending, LONG dx, LONG dy)
{
    PREDIR r = gRedirOn ? UserGetProp(Wnd, AtomRedir, TRUE) : NULL;
    PWND Desktop = Wnd->spwndParent;
    PREGION RgnClip;
    RECTL rcBox;
    HRGN hrgn;
    HDC hdc;

    if (!r || r->bTrans || Wnd->head.rpdesk != gpdeskInputDesktop)
        return;
    RedirCutComposed(Wnd, RgnPending, dx, dy);
    if (REGION_GetRgnBox(RgnPending, &rcBox) == NULLREGION)
        return;

    hrgn = NtGdiCreateRectRgn(0, 0, 0, 0);
    if (!hrgn)
        return;
    RgnClip = REGION_LockRgn(hrgn);
    if (RgnClip)
    {
        IntGdiCombineRgn(RgnClip, RgnPending, NULL, RGN_COPY);
        REGION_bOffsetRgn(RgnClip, Wnd->rcWindow.left, Wnd->rcWindow.top);
        REGION_UnlockRgn(RgnClip);

        hdc = UserGetDCEx(Desktop, hrgn, DCX_CACHE | DCX_INTERSECTRGN | DCX_KEEPCLIPRGN);
        if (hdc)
        {
            RECTL_vOffsetRect(&rcBox, Wnd->rcWindow.left - Desktop->rcClient.left, Wnd->rcWindow.top - Desktop->rcClient.top);
            NtGdiBitBlt(hdc, rcBox.left, rcBox.top, rcBox.right - rcBox.left, rcBox.bottom - rcBox.top,
                        hdc, rcBox.left - dx, rcBox.top - dy, SRCCOPY, CLR_INVALID, 0);
            UserReleaseDC(Desktop, hdc, FALSE);
        }
    }
    GreDeleteObject(hrgn);
}

/*
 * GDI: a DC bound to the record draws, or finished drawing, into prcl (device = surface coordinates).
 * Any thread, the DC is locked, no USER lock. Marked at the start and at the end of a primitive, so a
 * present that runs in between never loses the end of it. Presented within a frame if nothing else does.
 */
VOID
FASTCALL
UserRedirMarkDirty(PVOID pv, const RECTL *prcl)
{
    PREDIR r = pv;
    RECTL rc;
    KIRQL OldIrql;

    if (!r || r->Magic != REDIR_MAGIC)
    {
        ASSERT(FALSE);
        return;
    }
    if (prcl)
    {
        rc = *prcl;
        RECTL_vMakeWellOrdered(&rc);
        rc.left = max(rc.left, 0);
        rc.top = max(rc.top, 0);
        rc.right = min(rc.right, r->cx);
        rc.bottom = min(rc.bottom, r->cy);
        if (rc.left >= rc.right || rc.top >= rc.bottom)
            return;
    }
    else
    {
        RECTL_vSetRect(&rc, 0, 0, r->cx, r->cy);
    }
    if (rc.left == 0 && rc.top == 0 && rc.right == r->cx && rc.bottom == r->cy)
        r->Filled = TRUE;

    KeAcquireSpinLock(&r->DirtyLock, &OldIrql);
    RedirDirtyAdd(&r->DirtyRects, &rc);
    KeReleaseSpinLock(&r->DirtyLock, OldIrql);

    if (InterlockedExchange(&r->Dirty, 1) != 0)
        return;
    InterlockedIncrement(&gRedirDirtyCount);
    RedirArmTimer(REDIR_FRAME_100NS);
}

/* windc.c: a DCE starts or stops waiting for a binding (USER lock) */
VOID
FASTCALL
UserRedirRetryCount(LONG Delta)
{
    InterlockedExchangeAdd(&gRedirRetries, Delta);
    if (Delta > 0)
        RedirArmTimer(REDIR_RETRY_100NS);
}

/* The raw input thread, when gRedirTimer fired: present what DCs still in use drew */
VOID
FASTCALL
UserRedirPresentPending(VOID)
{
    PLIST_ENTRY Entry;
    /* Busy DCs tried per pass: each try can wait about 1 ms with the USER lock held (rvr0c 3) */
    LONG lBudget = REDIR_RETRY_BUDGET;

    InterlockedExchange(&gRedirTimerArmed, 0);
    /* Released DCs present at once: usually nothing is left, and the USER lock is not taken for nothing */
    if (gRedirDirtyCount == 0 && gRedirRetries == 0 && IsListEmpty(&gRedirDeferred))
        return;
    /*
     * Whoever holds the USER lock is usually a window painting or drawing, whose ReleaseDC/EndPaint presents what it
     * drew anyway: the timer comes back a frame later instead of queueing behind it (and making it wait in turn), and
     * waits for the lock only after REDIR_BUSY_FRAMES such frames, so a DC held across frames is still shown.
     */
    if (gRedirBusyFrames < REDIR_BUSY_FRAMES)
    {
        if (!UserTryEnterExclusive())
        {
            gRedirBusyFrames++;
            RedirArmTimer(REDIR_FRAME_100NS);
            return;
        }
    }
    else
    {
        UserEnterExclusive();
    }
    gRedirBusyFrames = 0;
    RedirFreeDeferred();
    for (Entry = gRedirList.Flink; Entry != &gRedirList; )
    {
        PREDIR r = CONTAINING_RECORD(Entry, REDIR, Link);

        Entry = Entry->Flink;
        if (r->Dirty && r->pwnd && r->HoldUntil && KeQueryPerformanceCounter(NULL).QuadPart - r->LastPresent < 2 * gRedirFrameQpc)
        {
            /*
             * In a burst of scrolls, whose releases present the window once per frame: the tail timer shows its end.
             * What is dirty here may not come from a release (a DC still in use drew after the last present of the
             * burst): without a deferred release since that present it counts as one, or the tail timer passes it
             * over and, as Dirty is already set, nothing arms the frame timer for it again. A deferred release
             * that is there already is left as it is (its present takes all that is dirty), so the tail is not
             * delayed.
             */
            if (r->LastDefer <= r->LastPresent)
                r->LastDefer = KeQueryPerformanceCounter(NULL).QuadPart;
            RedirArmTail();
        }
        else if (r->Dirty && r->pwnd)
        {
            /* A burst of scrolls that is over (two frames without a present of it) ends here, not at the next release */
            if (r->HoldUntil && KeQueryPerformanceCounter(NULL).QuadPart >= r->HoldUntil)
                r->HoldUntil = 0;
            /* RedirPresentDirty may detach r; the next entry was taken first, and r stays alive while a DC holds it */
            InterlockedIncrement(&r->cRefs);
            RedirPresentDirty(r);
            RedirRelease(r);
        }
        else if (r->Dirty)
        {
            /* Detached, still held by a DC not unbound yet: nothing to show */
            REDIR_DIRTY Dirty;
            RedirTakeDirty(r, &Dirty);
        }
    }
    /* Bindings that could not be changed, and DCs of freed DCEs, are tried again */
    if (gRedirRetries)
        DceRedirRetryAll(&lBudget);
    if (gRedirRetries)
        RedirArmTimer(REDIR_RETRY_100NS);
    UserLeave();
}

/*
 * The raw input thread, when gRedirTailTimer fired: a window whose scroll releases left their copy to later and have
 * stopped for half a frame is shown now (the last frame of the burst). One that is still scrolled is left to the
 * releases (copying it here would run the copy on this processor while the scrolling thread draws into it), and the
 * timer comes back at the next tick.
 */
VOID
FASTCALL
UserRedirPresentTail(VOID)
{
    PLIST_ENTRY Entry;
    BOOL bAgain = FALSE;

    InterlockedExchange(&gRedirTailArmed, 0);
    if (gRedirDirtyCount == 0)
        return;
    if (gRedirTailBusy < REDIR_TAIL_BUSY)
    {
        if (!UserTryEnterExclusive())
        {
            gRedirTailBusy++;
            RedirArmTail();
            return;
        }
    }
    else
    {
        UserEnterExclusive();
    }
    gRedirTailBusy = 0;
    for (Entry = gRedirList.Flink; Entry != &gRedirList; )
    {
        PREDIR r = CONTAINING_RECORD(Entry, REDIR, Link);

        Entry = Entry->Flink;
        if (!r->Dirty || !r->pwnd || !r->HoldUntil || !r->LastDefer || r->LastPresent >= r->LastDefer)
            continue;
        if (KeQueryPerformanceCounter(NULL).QuadPart - r->LastDefer < gRedirQuietQpc)
        {
            bAgain = TRUE;
            continue;
        }
        /* RedirPresentDirty may detach r; the next entry was taken first, and r stays alive while a DC holds it */
        InterlockedIncrement(&r->cRefs);
        r->LastPresent = KeQueryPerformanceCounter(NULL).QuadPart;
        /* The last frame of the burst: the burst ends (a scroll within a frame of the last one starts it again) */
        r->HoldUntil = 0;
        RedirPresentDirty(r);
        RedirRelease(r);
    }
    if (bAgain)
        RedirArmTail();
    UserLeave();
}

/*
 * Part of the screen of the desktop window DesktopWnd was uncovered (RgnScreen, screen coordinates).
 * Every redirected top-level window shows its part from its surface, without WM_PAINT, as on Windows
 * with DWM; what it still has to paint (its update region) is left out. Those parts leave RgnScreen:
 * what is left is painted as always (the desktop, windows that are not redirected).
 */
VOID
FASTCALL
UserRedirExpose(PWND DesktopWnd, PREGION RgnScreen)
{
    PWND Child;
    PREGION Blends = NULL;

    if (!gRedirOn || !DesktopWnd || !RgnScreen || DesktopWnd->head.rpdesk != gpdeskInputDesktop)
        return;

    for (Child = DesktopWnd->spwndChild; Child; Child = Child->spwndNext)
    {
        PREDIR r;
        PREGION Vis, Part;
        RECTL rcBox;

        if (REGION_GetRgnBox(RgnScreen, &rcBox) == NULLREGION)
            break;
        if (!(Child->style & WS_VISIBLE) || !RECTL_bIntersectRect(&rcBox, &rcBox, &Child->rcWindow))
            continue;
        /* Level 2: where a translucent window is, the compositor draws it and what is below it, in one pass for all of them */
        if (gRedirCompose && RedirTransKind(Child, &r) == TK_BLEND)
        {
            Vis = VIS_ComputeVisibleRegion(Child, FALSE, FALSE, TRUE);
            if (!Vis)
                continue;
            Part = IntSysCreateRectpRgn(0, 0, 0, 0);
            if (Part && IntGdiCombineRgn(Part, Vis, RgnScreen, RGN_AND) > NULLREGION)
            {
                IntGdiCombineRgn(RgnScreen, RgnScreen, Part, RGN_DIFF);
                if (!Blends)
                {
                    Blends = Part;
                    Part = NULL;
                }
                else if (IntGdiCombineRgn(Blends, Blends, Part, RGN_OR) == ERROR)
                {
                    RedirCompose(DesktopWnd, Part);
                }
            }
            if (Part)
                REGION_Delete(Part);
            REGION_Delete(Vis);
            continue;
        }
        if (!UserRedirHasSurface(Child))
            continue;
        r = UserGetProp(Child, AtomRedir, TRUE);
        if (Child->hrgnUpdate == HRGN_WINDOW && !RedirIsSeeThrough(r))
            continue;

        Vis = VIS_ComputeVisibleRegion(Child, FALSE, FALSE, TRUE);
        if (!Vis)
            continue;
        if (RedirIsSeeThrough(r))
        {
            /* Where it was not drawn, the windows below it are shown */
            PREGION RgnDrawn = RedirDrawnRgn(r);

            if (!RgnDrawn)
            {
                REGION_Delete(Vis);
                continue;
            }
            IntGdiCombineRgn(Vis, Vis, RgnDrawn, RGN_AND);
            REGION_Delete(RgnDrawn);
        }
        Part = IntSysCreateRectpRgn(0, 0, 0, 0);
        if (Part && IntGdiCombineRgn(Part, Vis, RgnScreen, RGN_AND) > NULLREGION)
        {
            /* A see-through window covers with what it drew before, also where it is to paint (RedirPresentRect) */
            if (Child->hrgnUpdate && !RedirIsSeeThrough(r))
            {
                PREGION RgnUpdate = REGION_LockRgn(Child->hrgnUpdate);
                if (RgnUpdate)
                {
                    IntGdiCombineRgn(Part, Part, RgnUpdate, RGN_DIFF);
                    REGION_UnlockRgn(RgnUpdate);
                }
            }
            /* Where a thread of a lower level drew without the surface getting it: not shown from it, left in RgnScreen for WM_PAINT */
            {
                PREGION RgnCov = RedirLowCovSplit(r, Child, Part);

                if (RgnCov)
                    REGION_Delete(RgnCov);
            }
            if (REGION_Complexity(Part) > NULLREGION)
            {
                GreRedirPresent(r->psurf, Part, Child->rcWindow.left, Child->rcWindow.top);
                IntGdiCombineRgn(RgnScreen, RgnScreen, Part, RGN_DIFF);
                gRedirPresents++;
            }
        }
        if (Part)
            REGION_Delete(Part);
        REGION_Delete(Vis);
    }
    if (Blends)
    {
        RedirCompose(DesktopWnd, Blends);
        REGION_Delete(Blends);
    }
}

/* PrintWindow: copies cx x cy of the window's surface at xSrc, ySrc (window coordinates) to hdc at 0, 0 */
BOOL
FASTCALL
UserRedirCopyToDC(PWND Wnd, HDC hdc, LONG xSrc, LONG ySrc, LONG cx, LONG cy)
{
    PREDIR r = UserGetProp(Wnd, AtomRedir, TRUE);

    if (!r || !r->psurf)
        return FALSE;
    return GreRedirCopyToDC(r->psurf, hdc, xSrc, ySrc, cx, cy);
}
