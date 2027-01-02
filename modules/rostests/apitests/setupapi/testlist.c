
#define STANDALONE
#include <apitest.h>

extern void func_BatteryDevice(void);
extern void func_UsbDiskRequests(void);
extern void func_CM_Is_Dock_Station_Present(void);
extern void func_UsbHubControl(void);
extern void func_CM_Get_DevNode_Property(void);
extern void func_CM_Register_Notification(void);
extern void func_devclass(void);
extern void func_HdaFunctionDevice(void);
extern void func_RootBusDisable(void);
extern void func_RootDeviceDisable(void);
extern void func_RootDeviceInstallRestart(void);
extern void func_RootDeviceRemove(void);
extern void func_ScsiDiskRequests(void);
extern void func_SetupDiClassInstallParams(void);
extern void func_SetupDiGetActualModelsSection(void);
extern void func_SetupDiGetDeviceInterfaceDetail(void);
extern void func_SetupDiGetDeviceProperty(void);
extern void func_SetupDiGetDeviceRegistryProperty(void);
extern void func_SetupDiInstallClassExA(void);
extern void func_SetupInstallServicesFromInfSectionEx(void);
extern void func_SetupOpenInfFileClass(void);
extern void func_CM_MapCrToErr(void);
extern void func_CM_PowerScheme(void);
extern void func_CM_Get_DevNode_Property_Keys(void);
extern void func_CM_Get_Device_Interface_Property(void);
extern void func_CM_Get_Class_Property(void);
extern void func_CM_Get_Device_Interface_List(void);
extern void func_HidDeviceOpen(void);
extern void func_RegisterDeviceNotification(void);
extern void func_CM_Get_Device_ID_List(void);
extern void func_CM_Device_ID_Length(void);
extern void func_PnpPropertyBuffer(void);

const struct test winetest_testlist[] =
{
    { "BatteryDevice", func_BatteryDevice },
    { "UsbDiskRequests", func_UsbDiskRequests },
    { "CM_Is_Dock_Station_Present", func_CM_Is_Dock_Station_Present },
    { "UsbHubControl", func_UsbHubControl },
    { "CM_Get_DevNode_Property", func_CM_Get_DevNode_Property },
    { "CM_Register_Notification", func_CM_Register_Notification },
    { "devclass", func_devclass },
    { "HdaFunctionDevice", func_HdaFunctionDevice },
    { "RootBusDisable", func_RootBusDisable },
    { "RootDeviceDisable", func_RootDeviceDisable },
    { "RootDeviceInstallRestart", func_RootDeviceInstallRestart },
    { "RootDeviceRemove", func_RootDeviceRemove },
    { "ScsiDiskRequests", func_ScsiDiskRequests },
    { "SetupDiClassInstallParams", func_SetupDiClassInstallParams },
    { "SetupDiGetActualModelsSection", func_SetupDiGetActualModelsSection },
    { "SetupDiGetDeviceInterfaceDetail", func_SetupDiGetDeviceInterfaceDetail },
    { "SetupDiGetDeviceProperty", func_SetupDiGetDeviceProperty },
    { "SetupDiGetDeviceRegistryProperty", func_SetupDiGetDeviceRegistryProperty },
    { "SetupDiInstallClassExA", func_SetupDiInstallClassExA },
    { "SetupInstallServicesFromInfSectionEx", func_SetupInstallServicesFromInfSectionEx },
    { "SetupOpenInfFileClass", func_SetupOpenInfFileClass },
    { "CM_MapCrToErr", func_CM_MapCrToErr },
    { "CM_PowerScheme", func_CM_PowerScheme },
    { "CM_Get_DevNode_Property_Keys", func_CM_Get_DevNode_Property_Keys },
    { "CM_Get_Device_Interface_Property", func_CM_Get_Device_Interface_Property },
    { "CM_Get_Class_Property", func_CM_Get_Class_Property },
    { "CM_Get_Device_Interface_List", func_CM_Get_Device_Interface_List },
    { "HidDeviceOpen", func_HidDeviceOpen },
    { "RegisterDeviceNotification", func_RegisterDeviceNotification },
    { "CM_Get_Device_ID_List", func_CM_Get_Device_ID_List },
    { "CM_Device_ID_Length", func_CM_Device_ID_Length },
    { "PnpPropertyBuffer", func_PnpPropertyBuffer },
    { 0, 0 }
};
