/*
 * PROJECT:     ReactOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A flag for RpcServerUseProtseqEpEx between combase and rpcrt4
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/*
 * RPC_POLICY EndpointFlags: the endpoint belongs to COM and its security descriptor was made from the access
 * permission of the process. It can admit callers that the default descriptor of an endpoint does not (a sandboxed
 * process). The interfaces of the process that are not COM's (registered without RPC_IF_OLE) are then dispatched on
 * this endpoint only for the callers that the default descriptor admits, and for the process itself. Only a
 * restriction: a program that sets the flag on its own endpoint gets the narrower behaviour, nothing more open.
 */
#define ROS_RPC_C_COM_ENDPOINT 0x80000000
