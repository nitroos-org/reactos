
#define STANDALONE
#include <wine/test.h>

extern void func_DefaultHandlerQuery(void);
extern void func_DragDropProcesses(void);
extern void func_initializespy(void);
extern void func_InPlaceResizeBorder(void);
extern void func_MenuDescriptorDispatch(void);
extern void func_OleConvertStorage(void);
extern void func_PerUserClass(void);
extern void func_PerUserTypeLib(void);
extern void func_ScmCreatedEvent(void);
extern void func_StorageBounds(void);
extern void func_StoragePropertyBounds(void);
extern void func_StorageShortFile(void);
extern void func_StorageStatMode(void);
extern void func_SystemWow64Directory(void);

const struct test winetest_testlist[] =
{
    { "DefaultHandlerQuery", func_DefaultHandlerQuery },
    { "DragDropProcesses", func_DragDropProcesses },
    { "initializespy", func_initializespy },
    { "InPlaceResizeBorder", func_InPlaceResizeBorder },
    { "MenuDescriptorDispatch", func_MenuDescriptorDispatch },
    { "OleConvertStorage", func_OleConvertStorage },
    { "PerUserClass", func_PerUserClass },
    { "PerUserTypeLib", func_PerUserTypeLib },
    { "ScmCreatedEvent", func_ScmCreatedEvent },
    { "StorageBounds", func_StorageBounds },
    { "StoragePropertyBounds", func_StoragePropertyBounds },
    { "StorageShortFile", func_StorageShortFile },
    { "StorageStatMode", func_StorageStatMode },
    { "SystemWow64Directory", func_SystemWow64Directory },

    { 0, 0 }
};
