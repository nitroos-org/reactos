
add_executable(ole32_apitest DefaultHandlerQuery.c DragDropProcesses.c initializespy.cpp InPlaceResizeBorder.c MenuDescriptorDispatch.c OleConvertStorage.c PerUserClass.c PerUserTypeLib.c ScmCreatedEvent.c StorageBounds.c StoragePropertyBounds.c StorageShortFile.c StorageStatMode.c SystemWow64Directory.c testlist.c)
target_link_libraries(ole32_apitest wine uuid cpprt)
set_module_type(ole32_apitest win32cui)
add_importlibs(ole32_apitest user32 gdi32 shell32 ole32 oleaut32 netapi32 shlwapi advapi32 msvcrt kernel32)
add_rostests_file(TARGET ole32_apitest)
