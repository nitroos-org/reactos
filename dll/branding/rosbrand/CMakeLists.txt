
add_library(rosbrand MODULE
    rosbrand.rc)

set_entrypoint(rosbrand 0)
nitro_pdb_none(rosbrand.dll resource-only)
add_cd_file(TARGET rosbrand DESTINATION reactos/system32 FOR all)
