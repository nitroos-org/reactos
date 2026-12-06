
add_library(netmsg MODULE netmsg.rc)
set_module_type(netmsg module UNICODE ENTRYPOINT 0)
add_dependencies(netmsg netmsgmsg)
add_message_rc_deps(netmsg.rc netmsgmsg)
nitro_pdb_none(netmsg.dll resource-only)
add_cd_file(TARGET netmsg DESTINATION reactos/system32 FOR all)
