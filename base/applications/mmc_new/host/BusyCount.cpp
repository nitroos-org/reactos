/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A count of the calls that are on the stack from the host into a snap-in or its control
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "hostpch.h"
#include "BusyCount.h"

struct IDLE_ITEM
{
    void (*pfn)(void *);
    void *pArg;
    HWND hWnd;
    UINT Msg;
    WPARAM wParam;
    LPARAM lParam;
};

static LONG g_Busy = 0;
static BOOL g_bRunning = FALSE;
static IDLE_ITEM *g_pItems = NULL;
static SIZE_T g_ItemCount = 0;
static SIZE_T g_ItemCapacity = 0;

static BOOL
AddItem(const IDLE_ITEM &Item)
{
    if (g_ItemCount == g_ItemCapacity)
    {
        SIZE_T NewCapacity = g_ItemCapacity ? g_ItemCapacity * 2 : 16;
        IDLE_ITEM *pNew = (IDLE_ITEM *)realloc(g_pItems, NewCapacity * sizeof(IDLE_ITEM));
        if (pNew == NULL)
            return FALSE;
        g_pItems = pNew;
        g_ItemCapacity = NewCapacity;
    }
    g_pItems[g_ItemCount++] = Item;
    return TRUE;
}

static void
RunIdle()
{
    /* what runs here can call into snap-ins again (and so enter and leave): the outer loop takes what it adds */
    if (g_bRunning)
        return;
    g_bRunning = TRUE;
    while (g_Busy == 0 && g_ItemCount != 0)
    {
        IDLE_ITEM Item = g_pItems[0];
        for (SIZE_T i = 1; i < g_ItemCount; i++)
            g_pItems[i - 1] = g_pItems[i];
        g_ItemCount--;

        if (Item.pfn)
            Item.pfn(Item.pArg);
        else if (Item.hWnd && IsWindow(Item.hWnd))
            PostMessageW(Item.hWnd, Item.Msg, Item.wParam, Item.lParam);
    }
    g_bRunning = FALSE;
}

void
CHostBusy::Enter()
{
    g_Busy++;
}

void
CHostBusy::Leave()
{
    if (g_Busy > 0)
        g_Busy--;
    if (g_Busy == 0 && g_ItemCount != 0)
        RunIdle();
}

LONG
CHostBusy::Count()
{
    return g_Busy;
}

void
CHostBusy::WhenIdle(void (*pfn)(void *), void *pArg)
{
    IDLE_ITEM Item;
    memset(&Item, 0, sizeof(Item));
    Item.pfn = pfn;
    Item.pArg = pArg;

    if (g_Busy == 0)
    {
        pfn(pArg);
        return;
    }

    /* Not even room to remember it: it is not run. What it frees stays (a leak), and that is the lesser harm than
       freeing it under the call that still uses it. */
    AddItem(Item);
}

void
CHostBusy::PostWhenIdle(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (g_Busy == 0)
    {
        PostMessageW(hWnd, Msg, wParam, lParam);
        return;
    }

    IDLE_ITEM Item;
    memset(&Item, 0, sizeof(Item));
    Item.hWnd = hWnd;
    Item.Msg = Msg;
    Item.wParam = wParam;
    Item.lParam = lParam;

    /* no room to remember it: it is dropped (the user asks again), not sent under the call that is still running */
    AddItem(Item);
}

void
CHostBusy::PostWhenIdleOnce(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (g_Busy != 0)
    {
        for (SIZE_T i = 0; i < g_ItemCount; i++)
        {
            const IDLE_ITEM &Item = g_pItems[i];
            if (Item.pfn == NULL && Item.hWnd == hWnd && Item.Msg == Msg && Item.wParam == wParam && Item.lParam == lParam)
                return;
        }
    }
    PostWhenIdle(hWnd, Msg, wParam, lParam);
}
