/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A small snap-in for the host tests: it records every call and does what the test asks of it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/* A snap-in that is registered as a stand-alone snap-in, one that is a COM class only, and one that lacks StandAlone */
extern const CLSID CLSID_HostTestSnapin;
extern const CLSID CLSID_HostTestUnregistered;
extern const CLSID CLSID_HostTestNoStandAlone;

/* What the snap-ins do and what they saw. Reset before each test. */
struct HOST_TEST_STATE
{
    char Log[8192];                 /* "CD.Initialize;CD.Notify:EXPAND;..." */
    int FactoryCalls;               /* CreateInstance calls, all classes */
    int Instances;                  /* snap-in objects created since the reset */

    /* console interfaces the snap-ins received (slot = creation order) */
    IConsole2 *Console[4];
    IConsoleNameSpace2 *NameSpace[4];
    IImageList *ImageList[4];
    HSCOPEITEM Children[8];         /* what the snap-in inserted on MMCN_EXPAND */

    /* knobs */
    BOOL KeepConsole;               /* keep the console pointers after Destroy */
    BOOL ReExpandInside;            /* call IConsoleNameSpace2::Expand from inside MMCN_EXPAND */
    int PersistMode;                /* 0 stream init, 2 storage only, 3 none */
    BOOL SaveHuge;                  /* Save writes more than the host takes */
    BOOL Dirty;
    char Data[64];                  /* the persisted data of the snap-in */
    char LoadedData[64];            /* what Load gave it */

    /* the result pane side (components, one per view) */
    int ResultMode;                 /* 0 stub component, 1 list view, 2 ActiveX view */
    BOOL UseComponent2;             /* the component answers IComponent2 (GetResultViewType2) */
    BOOL BadViewType;               /* IComponent: GetResultViewType answers a string in braces that is no class id */
    BOOL LowerViewType;             /* ActiveX mode: the class id comes in lower case */
    BOOL NoColumns;                 /* list mode: the snap-in sets no column */
    int Components;                 /* IComponent objects created */
    IConsole2 *ViewConsole;         /* what the component got in Initialize */
    IHeaderCtrl2 *Header;
    IResultData2 *Result;
    IConsoleVerb *Verb;
    IImageList *ResultImages;       /* from QueryResultImageList */
    HRESULTITEM ItemIds[8];         /* inserted on MMCN_SHOW */
    IUnknown *Ocx;                  /* the control IUnknown MMCN_INITOCX delivered */
    HRESULT ImageHr[2];             /* what the icon and the strip calls in MMCN_ADD_IMAGES returned */
    LPARAM LastViewChangeArg;
    LONG_PTR LastViewChangeHint;
    void (*QueryHook)(REFIID);      /* called from inside QueryInterface of the component data */
    void (*SelectHook)(void *);     /* called from inside MMCN_SELECT of a component */
    void *HookArg;
};

extern HOST_TEST_STATE g_Test;

void ResetHostTest(void);
void Log(const char *Text);
BOOL LogContains(const char *Text);
int LogCount(const char *Text);
/* Position of Text in the log, or -1 */
int LogPos(const char *Text);

/* Class factory registration (CoRegisterClassObject), so nothing needs a DLL or a CLSID key */
BOOL RegisterHostTestClasses(DWORD *pCookies);
void RevokeHostTestClasses(DWORD *pCookies);

/* An IComponent that only records Destroy and its destruction */
IComponent *CreateHostTestComponent(void);
