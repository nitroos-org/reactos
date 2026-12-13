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
