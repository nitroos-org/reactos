#pragma once

/* Redirected window surfaces (redir.c, windc.c, gdi/ntgdi/redirgdi.c) */
extern BOOLEAN gRedirOn;        /* top-level windows draw into surfaces of their own (amd64) */
extern BOOLEAN gRedirCompose;   /* the windows of UpdateLayeredWindow and those with a colour key are composed with what is below them (level 2) */
extern PKTIMER gRedirTimer;
extern PKTIMER gRedirTailTimer;

VOID NTAPI UserRedirInit(VOID);
PWND FASTCALL UserRedirRootFor(PWND Wnd);
BOOL FASTCALL UserRedirSameDesktop(PWND Root);
BOOL FASTCALL UserRedirMayReach(PWND Root);
BOOL FASTCALL UserRedirMayReachFrom(struct _THREADINFO *pti, PWND Root);
PVOID FASTCALL UserRedirFind(PWND Root);
PVOID FASTCALL UserRedirGet(PWND Root);
VOID FASTCALL UserRedirDetachWindow(PWND Wnd);
VOID FASTCALL UserRedirLowerDraw(PWND Root);
BOOL FASTCALL UserRedirLowerDrawn(PWND Wnd);
VOID FASTCALL UserRedirAddRef(PVOID pvRedir);
VOID FASTCALL UserRedirRelease(PVOID pvRedir);
struct _SURFACE *FASTCALL UserRedirSurface(PVOID pvRedir);
PWND FASTCALL UserRedirWindow(PVOID pvRedir);
VOID FASTCALL UserRedirReleased(PVOID pvRedir, BOOL bScroll);
VOID FASTCALL UserRedirRetryCount(LONG Delta);
VOID FASTCALL UserRedirDcRelease(PVOID pvRedir);
VOID FASTCALL UserRedirWindowMoved(PWND Wnd);
VOID FASTCALL UserRedirShowDrawn(PWND Wnd);
BOOL FASTCALL UserRedirIsFilled(PWND Wnd);
VOID FASTCALL UserRedirMovePending(PWND Wnd, PREGION RgnPending, LONG dx, LONG dy);
VOID FASTCALL UserRedirPresentPending(VOID);
VOID FASTCALL UserRedirPresentTail(VOID);
BOOL FASTCALL UserRedirHasSurface(PWND Wnd);
BOOL FASTCALL UserRedirIsSeeThrough(PWND Wnd);
PREGION FASTCALL UserRedirCoverRgn(PWND Wnd);
VOID FASTCALL UserRedirSeeThroughChanged(PWND Wnd);
VOID FASTCALL UserRedirWindowRgnChanging(PWND Wnd);
VOID FASTCALL UserRedirWindowRgnChanged(PWND Wnd);
BOOL FASTCALL UserRedirSizeForMove(PWND Wnd);
/* What a window DC draws into (UserRedirDcKind) */
#define REDIR_DC_NONE    0 /* nothing: it has no visible region */
#define REDIR_DC_SCREEN  1 /* the screen (it may copy what it draws into a surface) */
#define REDIR_DC_SURFACE 2 /* the surface of a redirected window */
INT FASTCALL UserRedirDcKind(HDC hdc);
VOID FASTCALL UserRedirExpose(PWND DesktopWnd, PREGION RgnScreen);
BOOL FASTCALL UserRedirCopyToDC(PWND Wnd, HDC hdc, LONG xSrc, LONG ySrc, LONG cx, LONG cy);
/* Level 2 (gRedirCompose) */
BOOL FASTCALL UserRedirIsComposed(PWND Wnd);
BOOL FASTCALL UserRedirScreenDrawsBelow(PWND Wnd);
BOOL FASTCALL UserRedirDrawsOnScreen(PWND Wnd);
BOOL FASTCALL UserRedirIsBelowComposed(PWND Wnd);
BOOL FASTCALL UserRedirIsUlw(PVOID pvRedir);
BOOL FASTCALL UserRedirNoPaint(PWND Wnd);
BOOL FASTCALL UserRedirKeepOnHide(PWND Wnd);
VOID FASTCALL UserRedirLayoutChanged(PWND Wnd, const RECTL *prcOld);
VOID FASTCALL UserRedirDropSnapshot(PWND Wnd);
VOID FASTCALL UserRedirLayeredSet(PWND Wnd);
VOID FASTCALL UserRedirKeyChanged(PWND Wnd, BOOL bWasKeyed);
BOOL FASTCALL UserRedirNeedsSnapshot(PWND Wnd);
BOOL FASTCALL UserRedirLayeredFits(PWND Wnd, LONG cx, LONG cy);
VOID FASTCALL UserRedirLayeredNoSurface(PWND Wnd);
VOID FASTCALL UserRedirFreeFrameBuffer(VOID);
BOOL FASTCALL UserRedirUpdateLayered(PWND Wnd, const RECTL *prcOld, HDC hdcSrc, const POINT *pptSrc, const RECT *prcDirty,
                                     const BLENDFUNCTION *pBlend, COLORREF crKey, DWORD dwFlags, PBOOL pbRet);

/* windc.c */
VOID FASTCALL DceRedirUnbindAll(PVOID pvRedir);
BOOL FASTCALL DceRedirAttachLow(PVOID pvRedir, PWND Root);
VOID FASTCALL DceRedirAttachHeld(PVOID pvRedir);
VOID FASTCALL DceRedirRebindAll(PVOID pvRedir, struct _SURFACE *psurf);
VOID FASTCALL DceRedirRetryAll(_Inout_ PLONG plBudget);
