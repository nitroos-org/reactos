#define STANDALONE
#include <apitest.h>

extern void func_AppContainerClient(void);
extern void func_autolisten(void);
extern void func_BindAgreement(void);
extern void func_BindingCopy(void);
extern void func_BindServerBounds(void);
extern void func_CallAttributes(void);
extern void func_ClientFragmentSize(void);
extern void func_conn_reuse(void);
extern void func_AnsiBindingNoEndpoint(void);
extern void func_CorrelationCheck(void);
extern void func_CredentialsNoMemory(void);
extern void func_EpmNoObject(void);
extern void func_EpmRegistrant(void);
extern void func_EpmRegistrantEnds(void);
extern void func_ExplicitCredentials(void);
extern void func_FirstConnectBusy(void);
extern void func_FragmentHeaders(void);
extern void func_FullPointerIds(void);
extern void func_generic_handle(void);
extern void func_GetBufferFailure(void);
extern void func_IdentifyLevelClient(void);
extern void func_ImpersonateClientGone(void);
extern void func_HttpCredentialsBinding(void);
extern void func_ImpersonateClientLevel(void);
extern void func_ImpersonateClientPipe(void);
extern void func_InqAuthInfoRows(void);
extern void func_interface_access(void);
extern void func_negotiate_auth(void);
extern void func_ntlm_auth(void);
extern void func_PacketProtection(void);
extern void func_PartialBinding(void);
extern void func_PduAuthLenBounds(void);
extern void func_primitive_handle(void);
extern void func_FirstPipeInstance(void);
extern void func_RefusedPipeClient(void);
extern void func_ReplyCounts(void);
extern void func_RestrictedServerPipe(void);
extern void func_SendReceiveFailure(void);
extern void func_SetAuthInfoRows(void);
extern void func_RpcHttpShortRead(void);
extern void func_BindAckBounds(void);
extern void func_TcpBindWire(void);
extern void func_TcpNoAuth(void);
extern void func_TowerEndpointLength(void);

const struct test winetest_testlist[] =
{
    { "AppContainerClient", func_AppContainerClient },
    { "autolisten", func_autolisten },
    { "BindAgreement", func_BindAgreement },
    { "BindingCopy", func_BindingCopy },
    { "BindServerBounds", func_BindServerBounds },
    { "CallAttributes", func_CallAttributes },
    { "ClientFragmentSize", func_ClientFragmentSize },
    { "conn_reuse", func_conn_reuse },
    { "AnsiBindingNoEndpoint", func_AnsiBindingNoEndpoint },
    { "CorrelationCheck", func_CorrelationCheck },
    { "CredentialsNoMemory", func_CredentialsNoMemory },
    { "EpmNoObject", func_EpmNoObject },
    { "EpmRegistrant", func_EpmRegistrant },
    { "EpmRegistrantEnds", func_EpmRegistrantEnds },
    { "ExplicitCredentials", func_ExplicitCredentials },
    { "FirstConnectBusy", func_FirstConnectBusy },
    { "FragmentHeaders", func_FragmentHeaders },
    { "FullPointerIds", func_FullPointerIds },
    { "generic_handle", func_generic_handle },
    { "GetBufferFailure", func_GetBufferFailure },
    { "IdentifyLevelClient", func_IdentifyLevelClient },
    { "ImpersonateClientGone", func_ImpersonateClientGone },
    { "HttpCredentialsBinding", func_HttpCredentialsBinding },
    { "ImpersonateClientLevel", func_ImpersonateClientLevel },
    { "ImpersonateClientPipe", func_ImpersonateClientPipe },
    { "InqAuthInfoRows", func_InqAuthInfoRows },
    { "interface_access", func_interface_access },
    { "negotiate_auth", func_negotiate_auth },
    { "ntlm_auth", func_ntlm_auth },
    { "PacketProtection", func_PacketProtection },
    { "PartialBinding", func_PartialBinding },
    { "PduAuthLenBounds", func_PduAuthLenBounds },
    { "primitive_handle", func_primitive_handle },
    { "FirstPipeInstance", func_FirstPipeInstance },
    { "RefusedPipeClient", func_RefusedPipeClient },
    { "ReplyCounts", func_ReplyCounts },
    { "RestrictedServerPipe", func_RestrictedServerPipe },
    { "SendReceiveFailure", func_SendReceiveFailure },
    { "SetAuthInfoRows", func_SetAuthInfoRows },
    { "RpcHttpShortRead", func_RpcHttpShortRead },
    { "BindAckBounds", func_BindAckBounds },
    { "TcpBindWire", func_TcpBindWire },
    { "TcpNoAuth", func_TcpNoAuth },
    { "TowerEndpointLength", func_TowerEndpointLength },
    { 0, 0 }
};
