
add_executable(d2d1_apitest d2d1_present.c d2d1_cannotdraw.c d2d1_combine.c d2d1_wictarget.c d2d1_effects.c d2d1_effect_render.c d2d1_fillbatch.c d2d1_shapebatch.c d2d1_svg.c d2d1_svgdraw.c d2d1_textcache.c d2d1_opaquefill.c d2d1_textatlas.c d2d1_textpaths.c d2d1_bitmaptarget.c d2d1_colourfill.c d2d1_surfacedc.c d2d1_flush.c testlist.c)
target_link_libraries(d2d1_apitest wine uuid dxguid dx10guid)
set_module_type(d2d1_apitest win32cui)
add_importlibs(d2d1_apitest d2d1 d3d11 dxgi dwrite ole32 gdi32 user32 msvcrt kernel32)
add_rostests_file(TARGET d2d1_apitest)
