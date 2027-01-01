
add_executable(dwrite_apitest dwrite_glyph_leak.c dwrite_cmap_race.c dwrite_face_race.c dwrite_fallback_symbols.c dwrite_glyph_extent.c dwrite_standins.c testlist.c)
target_link_libraries(dwrite_apitest wine uuid dxguid)
set_module_type(dwrite_apitest win32cui)
add_importlibs(dwrite_apitest dwrite psapi user32 gdi32 msvcrt kernel32)
add_rostests_file(TARGET dwrite_apitest)

# Its own program: dwrite_apitest imports dwrite.dll, which could then not be unloaded
add_executable(dwrite_unload_apitest dwrite_unload.c testlist_unload.c)
target_link_libraries(dwrite_unload_apitest wine uuid dxguid)
set_module_type(dwrite_unload_apitest win32cui)
add_importlibs(dwrite_unload_apitest user32 msvcrt kernel32)
add_rostests_file(TARGET dwrite_unload_apitest)
