# SPDX-License-Identifier: GPL-2.0-only
# Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>

add_library(refscore STATIC
    core/refs_attr.c core/refs_btree.c core/refs_ckpt.c core/refs_compress.c
    core/refs_cont.c core/refs_crc.c core/refs_dev.c core/refs_ea.c core/refs_efs.c
    core/refs_map.c core/refs_name.c core/refs_ns.c core/refs_obj.c core/refs_page.c
    core/refs_record.c core/refs_ref.c core/refs_refcount.c core/refs_reparse.c
    core/refs_stream.c core/refs_supb.c core/refs_upcase.c core/refs_vbr.c
    core/refs_volinfo.c core/refs_volume.c
    lz4.c shim.c)
target_compile_options(refscore PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/port.h)
add_dependencies(refscore psdk)

add_library(refszstd STATIC
    ../btrfs/zstd/entropy_common.c ../btrfs/zstd/error_private.c
    fse.c ../btrfs/zstd/huf_decompress.c
    ../btrfs/zstd/zstd_common.c ../btrfs/zstd/zstd_ddict.c
    ../btrfs/zstd/zstd_decompress.c ../btrfs/zstd/zstd_decompress_block.c)
add_dependencies(refszstd psdk)

function(add_refs_driver target)
    add_library(${target} MODULE backend.c device.c volume.c create.c security.c
        directory.c read.c info.c ../btrfs/xxhash.c)
    set_module_type(${target} kernelmodedriver)
    # ntoskrnl exports memcmp on x86_64 only (as for ext2fs)
    target_link_libraries(${target} refscore refszstd chkstk memcmp wdmsec ${PSEH_LIB})
    add_importlibs(${target} ntoskrnl hal)
endfunction()
add_refs_driver(refs)
if(ENABLE_ROSTESTS)
    add_refs_driver(refstest)
    target_compile_definitions(refstest PRIVATE REFS_FIXTURE)
endif()

# Not part of the installed system: Optional Features ("ReFS (read-only, beta)", catalog entry refs.ini) installs the driver,
# refsutil and this README from the staged payload, registers the ReFS service and removes all of it again.
add_cd_file(TARGET refs DESTINATION reactos/Featmgr/Payload/refs FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/README.md DESTINATION reactos/Featmgr/Payload/refs FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/refs.ini DESTINATION reactos/Featmgr/Catalog FOR all)
