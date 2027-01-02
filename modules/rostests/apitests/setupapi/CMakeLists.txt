
include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl
    ${CMAKE_CURRENT_BINARY_DIR})
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/pnp.idl)

list(APPEND SOURCE
    BatteryDevice.c
    UsbDiskRequests.c
    UsbHubControl.c
    CM_Is_Dock_Station_Present.c
    CM_Get_DevNode_Property.c
    CM_MapCrToErr.c
    CM_PowerScheme.c
    CM_Get_Class_Property.c
    CM_Get_Device_Interface_Property.c
    CM_Get_DevNode_Property_Keys.c
    CM_Register_Notification.c
    CM_Get_Device_Interface_List.c
    CM_Get_Device_ID_List.c
    CM_Device_ID_Length.c
    HidDeviceOpen.c
    RegisterDeviceNotification.c
    devclass.c
    HdaFunctionDevice.c
    PnpPropertyBuffer.c
    RootBusDisable.c
    RootDeviceDisable.c
    RootDeviceInstallRestart.c
    RootDeviceRemove.c
    ScsiDiskRequests.c
    SetupDiInstallClassExA.c
    SetupDiClassInstallParams.c
    SetupDiGetActualModelsSection.c
    SetupDiGetDeviceInterfaceDetail.c
    SetupDiGetDeviceProperty.c
    SetupDiGetDeviceRegistryProperty.c
    SetupInstallServicesFromInfSectionEx.c
    SetupOpenInfFileClass.c
    ${CMAKE_CURRENT_BINARY_DIR}/pnp_c.c
    testlist.c)

include_directories(${REACTOS_SOURCE_DIR}/modules/rostests/drivers/fakemp)
add_executable(setupapi_apitest ${SOURCE})
set_module_type(setupapi_apitest win32cui)
target_link_libraries(setupapi_apitest ${PSEH_LIB})
add_importlibs(setupapi_apitest advapi32 comctl32 netapi32 rpcrt4 setupapi shlwapi user32 msvcrt kernel32 ntdll)
add_dependencies(setupapi_apitest fakemps fakebus)
add_importlibs(setupapi_apitest hid)
add_rostests_file(TARGET setupapi_apitest)
add_importlibs(setupapi_apitest ntdll)
