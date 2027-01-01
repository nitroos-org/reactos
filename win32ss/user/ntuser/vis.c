/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * PURPOSE:          Visibility computations
 * FILE:             win32ss/user/ntuser/vis.c
 * PROGRAMMER:       Ge van Geldorp (ge@gse.nl)
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserWinpos);

/*
 * With Root (a redirected top-level window, redir.c), the region is the one inside Root's surface:
 * the walk stops at Root, so neither the screen nor the other top-level windows clip it. Screen
 * coordinates still; the caller moves it to the surface.
 * With Below VIS_BELOW_ALL, the windows that are composed with what is below them (redir.c) do not clip it. With
 * VIS_BELOW_SCREEN those with WS_EX_TRANSPARENT do not: the region is for drawing on the screen. They never clip a window
 * without a surface (VIS_BELOW_NONE too).
 */
#define VIS_BELOW_NONE   0
#define VIS_BELOW_SCREEN 1
#define VIS_BELOW_ALL    2

static PREGION
VIS_ComputeRegion(
   PWND Wnd,
   BOOLEAN ClientArea,
   BOOLEAN ClipChildren,
   BOOLEAN ClipSiblings,
   PWND Root,
   ULONG Below)
{
   PREGION VisRgn, ClipRgn;
   PWND PreviousWindow, CurrentWindow, CurrentSibling;

   if (!Wnd || !(Wnd->style & WS_VISIBLE))
   {
      return NULL;
   }

   /* A layered window that was given no attributes and no content is not drawn (layered.c) */
   if (UserIsLayeredUnset(Wnd))
   {
      return NULL;
   }

   VisRgn = NULL;

   if (ClientArea)
   {
      VisRgn = IntSysCreateRectpRgnIndirect(&Wnd->rcClient);
   }
   else
   {
      VisRgn = IntSysCreateRectpRgnIndirect(&Wnd->rcWindow);
   }

   if (!VisRgn)
   {
      return NULL;
   }

   /*
    * Walk through all parent windows and for each clip the visble region
    * to the parent's client area and exclude all siblings that are over
    * our window.
    */

   PreviousWindow = Wnd;
   CurrentWindow = Wnd->spwndParent;
   while (CurrentWindow)
   {
      if (Root && PreviousWindow == Root)
         break;

      if (!VerifyWnd(CurrentWindow))
      {
         ERR("ATM the Current Window or Parent is dead! %p\n",CurrentWindow);
         if (VisRgn)
             REGION_Delete(VisRgn);
         return NULL;
      }

      if (!(CurrentWindow->style & WS_VISIBLE) || UserIsLayeredUnset(CurrentWindow))
      {
         if (VisRgn)
             REGION_Delete(VisRgn);
         return NULL;
      }

      ClipRgn = IntSysCreateRectpRgnIndirect(&CurrentWindow->rcClient);
      if (!ClipRgn)
      {
         REGION_Delete(VisRgn);
         return NULL;
      }
      IntGdiCombineRgn(VisRgn, VisRgn, ClipRgn, RGN_AND);
      REGION_Delete(ClipRgn);

      if ((PreviousWindow->style & WS_CLIPSIBLINGS) ||
          (PreviousWindow == Wnd && ClipSiblings))
      {
         CurrentSibling = CurrentWindow->spwndChild;
         while ( CurrentSibling != NULL &&
                 CurrentSibling != PreviousWindow )
         {
            BOOL bSeeThrough = UserRedirIsSeeThrough(CurrentSibling);

            if ((CurrentSibling->style & WS_VISIBLE) &&
                !UserIsLayeredUnset(CurrentSibling) &&
                !(Below == VIS_BELOW_ALL && UserRedirIsComposed(CurrentSibling)) &&
                !(UserRedirScreenDrawsBelow(CurrentSibling) &&
                  (Below == VIS_BELOW_SCREEN || UserRedirDrawsOnScreen(Wnd))) &&
                (!bSeeThrough || (ClipRgn = UserRedirCoverRgn(CurrentSibling)) != NULL))
            {
               /* A see-through window lets what is below it draw there, except where one with a surface of its own was drawn */
               if (!bSeeThrough)
                  ClipRgn = IntSysCreateRectpRgnIndirect(&CurrentSibling->rcWindow);
               if (!ClipRgn)
               {
                  REGION_Delete(VisRgn);
                  return NULL;
               }
               /* Combine it with the window region if available */
               if (CurrentSibling->hrgnClip && !(CurrentSibling->style & WS_MINIMIZE))
               {
                  PREGION SiblingClipRgn = REGION_LockRgn(CurrentSibling->hrgnClip);
                  if (SiblingClipRgn)
                  {
                      REGION_bOffsetRgn(ClipRgn, -CurrentSibling->rcWindow.left, -CurrentSibling->rcWindow.top);
                      IntGdiCombineRgn(ClipRgn, ClipRgn, SiblingClipRgn, RGN_AND);
                      REGION_bOffsetRgn(ClipRgn, CurrentSibling->rcWindow.left, CurrentSibling->rcWindow.top);
                      REGION_UnlockRgn(SiblingClipRgn);
                  }
               }
               IntGdiCombineRgn(VisRgn, VisRgn, ClipRgn, RGN_DIFF);
               REGION_Delete(ClipRgn);
            }
            CurrentSibling = CurrentSibling->spwndNext;
         }
      }

      PreviousWindow = CurrentWindow;
      CurrentWindow = CurrentWindow->spwndParent;
   }

   if (ClipChildren)
   {
      CurrentWindow = Wnd->spwndChild;
      while (CurrentWindow)
      {
         if ((CurrentWindow->style & WS_VISIBLE) &&
             !(CurrentWindow->ExStyle & WS_EX_TRANSPARENT) &&
             !UserIsLayeredUnset(CurrentWindow))
         {
            ClipRgn = IntSysCreateRectpRgnIndirect(&CurrentWindow->rcWindow);
            if (!ClipRgn)
            {
               REGION_Delete(VisRgn);
               return NULL;
            }
            /* Combine it with the window region if available */
            if (CurrentWindow->hrgnClip && !(CurrentWindow->style & WS_MINIMIZE))
            {
               PREGION CurrentRgnClip = REGION_LockRgn(CurrentWindow->hrgnClip);
               if (CurrentRgnClip)
               {
                   REGION_bOffsetRgn(ClipRgn, -CurrentWindow->rcWindow.left, -CurrentWindow->rcWindow.top);
                   IntGdiCombineRgn(ClipRgn, ClipRgn, CurrentRgnClip, RGN_AND);
                   REGION_bOffsetRgn(ClipRgn, CurrentWindow->rcWindow.left, CurrentWindow->rcWindow.top);
                   REGION_UnlockRgn(CurrentRgnClip);
               }
            }
            IntGdiCombineRgn(VisRgn, VisRgn, ClipRgn, RGN_DIFF);
            REGION_Delete(ClipRgn);
         }
         CurrentWindow = CurrentWindow->spwndNext;
      }
   }

   if (Wnd->hrgnClip && !(Wnd->style & WS_MINIMIZE))
   {
      PREGION WndRgnClip = REGION_LockRgn(Wnd->hrgnClip);
      if (WndRgnClip)
      {
          REGION_bOffsetRgn(VisRgn, -Wnd->rcWindow.left, -Wnd->rcWindow.top);
          IntGdiCombineRgn(VisRgn, VisRgn, WndRgnClip, RGN_AND);
          REGION_bOffsetRgn(VisRgn, Wnd->rcWindow.left, Wnd->rcWindow.top);
          REGION_UnlockRgn(WndRgnClip);
      }
   }

   return VisRgn;
}

PREGION FASTCALL
VIS_ComputeVisibleRegion(
   PWND Wnd,
   BOOLEAN ClientArea,
   BOOLEAN ClipChildren,
   BOOLEAN ClipSiblings)
{
   return VIS_ComputeRegion(Wnd, ClientArea, ClipChildren, ClipSiblings, NULL, VIS_BELOW_NONE);
}

/* The region of a DC that draws on the screen, also one of a window that has a surface (windc.c: a lower integrity level) */
PREGION FASTCALL
VIS_ComputeScreenDrawRegion(
   PWND Wnd,
   BOOLEAN ClientArea,
   BOOLEAN ClipChildren,
   BOOLEAN ClipSiblings)
{
   return VIS_ComputeRegion(Wnd, ClientArea, ClipChildren, ClipSiblings, NULL, VIS_BELOW_SCREEN);
}

/* The region inside the surface of the redirected top-level window Root (VIS_ComputeRegion); Root NULL: the visible region */
PREGION FASTCALL
VIS_ComputeVisibleRegionEx(
   PWND Wnd,
   BOOLEAN ClientArea,
   BOOLEAN ClipChildren,
   BOOLEAN ClipSiblings,
   PWND Root)
{
   return VIS_ComputeRegion(Wnd, ClientArea, ClipChildren, ClipSiblings, Root, VIS_BELOW_NONE);
}

/*
 * Adds to the visible region of the window what lies under windows that are composed with it: the window draws it into
 * its surface, and its pixels show in their blend (redir.c). Only for a window that draws into a surface. Clipped by
 * siblings as VisRgn is for a window with or without WS_CLIPSIBLINGS. VisRgn can be NULL. TRUE: such a window is over it,
 * and the screen does not show the window's own pixels in all of VisRgn.
 */
BOOL FASTCALL
VIS_AddBelowComposed(
   PWND Wnd,
   BOOLEAN ClientArea,
   PREGION VisRgn)
{
   PREGION ShownRgn;

   if (!VisRgn || !UserRedirIsBelowComposed(Wnd))
      return FALSE;
   ShownRgn = VIS_ComputeRegion(Wnd, ClientArea, FALSE, (Wnd->style & WS_CLIPSIBLINGS) != 0, NULL, VIS_BELOW_ALL);
   if (ShownRgn)
   {
      IntGdiCombineRgn(VisRgn, VisRgn, ShownRgn, RGN_OR);
      REGION_Delete(ShownRgn);
   }
   return TRUE;
}

VOID FASTCALL
co_VIS_WindowLayoutChanged(
   PWND Wnd,
   PREGION NewlyExposed)
{
   PWND Parent;
   USER_REFERENCE_ENTRY Ref;

   ASSERT_REFS_CO(Wnd);

   Parent = Wnd->spwndParent;
   if(Parent)
   {
       PREGION TempRgn = IntSysCreateRectpRgn(0, 0, 0, 0);

       if (!TempRgn)
           return;

       IntGdiCombineRgn(TempRgn, NewlyExposed, NULL, RGN_COPY);
       REGION_bOffsetRgn(TempRgn,
                         Wnd->rcWindow.left - Parent->rcClient.left,
                         Wnd->rcWindow.top - Parent->rcClient.top);

       /* Redirected top-level windows show what was below from their surfaces: no WM_PAINT for them (redir.c) */
       if (gRedirOn && UserIsDesktopWindow(Parent))
       {
           REGION_bOffsetRgn(TempRgn, Parent->rcClient.left, Parent->rcClient.top);
           UserRedirExpose(Parent, TempRgn);
           REGION_bOffsetRgn(TempRgn, -Parent->rcClient.left, -Parent->rcClient.top);
       }

       UserRefObjectCo(Parent, &Ref);
       co_UserRedrawWindow(Parent, NULL, TempRgn,
                           RDW_FRAME | RDW_ERASE | RDW_INVALIDATE |
                           RDW_ALLCHILDREN);
       UserDerefObjectCo(Parent);

       REGION_Delete(TempRgn);
   }
}

/* EOF */
