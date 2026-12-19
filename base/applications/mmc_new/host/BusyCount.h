/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A count of the calls that are on the stack from the host into a snap-in or its control
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/*
 * A snap-in call can run a modal loop (a dialog, a popup menu, a wait), and the loop dispatches the host's own
 * messages. Whatever such a message frees (a window's result pane, the snap-in instances, the scope tree) must not be
 * freed under the call that is still running. The host therefore counts the calls it makes out of its own code; while
 * the count is not zero, closing, File New/Open and the freeing of a pane wait, and are done when it returns to 0.
 *
 * One thread (the single apartment of the console) uses this; the count is not shared between threads.
 */
class CHostBusy
{
public:
    static void Enter();
    static void Leave();
    static LONG Count();
    static BOOL IsBusy() { return Count() != 0; }

    /* Runs pfn(pArg) when no call is on the stack: now if there is none. */
    static void WhenIdle(void (*pfn)(void *), void *pArg);
    /* Posts the message when no call is on the stack: now if there is none. */
    static void PostWhenIdle(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
    /* The same, but not when the same message for the same window is waiting already (a second ask to close). */
    static void PostWhenIdleOnce(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
};

/* Put one on the stack of every function that calls into a snap-in or into its control */
class CBusyScope
{
public:
    CBusyScope() { CHostBusy::Enter(); }
    ~CBusyScope() { CHostBusy::Leave(); }
private:
    CBusyScope(const CBusyScope &);
    CBusyScope &operator=(const CBusyScope &);
};
