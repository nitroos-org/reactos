#pragma once

/* xprocmsg.c: what Windows does when a message goes from this process to a thread of another one */
#define XPROC_POST     0
#define XPROC_SEND     1  /* SendMessage and SendMessageTimeout */
#define XPROC_NOTIFY   2
#define XPROC_CALLBACK 3
#define XPROC_THREAD   4

/* returned instead of an error code: the message is swallowed, no error, the result is in *pRet */
#define XPROC_SILENT   0xFFFFFFFF

DWORD FASTCALL
IntXprocMsgRefusal(PTHREADINFO ptiTarget, UINT Msg, WPARAM wParam, LPARAM lParam, UINT Kind, PBOOL pRet);

/* A message whose lParam is a code address of the caller's process (EM_SETWORDBREAKPROC): no other process can
   call it. 1: refused across processes on every path (send, post, notify, callback, thread post, every
   broadcast); 0: passed on as Windows does (measured: the address is delivered). This is the only place that
   decides it. */
#define XPROC_REFUSE_CODE_ADDRESS 1

/* TRUE when Msg carries such an address to ptiTarget's process, or (ptiTarget NULL) to a broadcast */
BOOL FASTCALL
IntXprocCodeAddressRefused(PTHREADINFO ptiTarget, UINT Msg, LPARAM lParam);
