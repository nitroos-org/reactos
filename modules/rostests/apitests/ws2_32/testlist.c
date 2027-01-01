
#define STANDALONE
#include <apitest.h>

extern void func_abortiveclose(void);
extern void func_accept(void);
extern void func_acceptname(void);
extern void func_acceptthreads(void);
extern void func_loopbackalias(void);
extern void func_loopbackecho(void);
extern void func_acceptclose(void);
extern void func_acceptlag(void);
extern void func_backlog(void);
extern void func_basehandle(void);
extern void func_backlog_listen(void);
extern void func_backlog_open(void);
extern void func_backlog_replace(void);
extern void func_backlogrefuse(void);
extern void func_backlogroom(void);
extern void func_bind(void);
extern void func_bindconflict(void);
extern void func_BindHandleFailure(void);
extern void func_broadcast(void);
extern void func_close(void);
extern void func_closeaftersend(void);
extern void func_closeaftersendchild(void);
extern void func_closehold(void);
extern void func_closeholdchild(void);
extern void func_closeholdleak(void);
extern void func_closeblocked(void);
extern void func_closerace(void);
extern void func_connectex(void);
extern void func_connectexhandles(void);
extern void func_connectexthreadexit(void);
extern void func_updatecontexthandles(void);
extern void func_connecterror(void);
extern void func_connectstate(void);
extern void func_cleanuppendingapc(void);
extern void func_GetAddrInfoEx(void);
extern void func_gaiconcurrent(void);
extern void func_getaddrinfo(void);
extern void func_getaddrinfo6(void);
extern void func_getaddrinfocanon(void);
extern void func_GetHostNameW(void);
extern void func_addresschange(void);
extern void func_addrchange6(void);
extern void func_connectbyname(void);
extern void func_connectbylist(void);
extern void func_connectexcontext(void);
extern void func_acceptv6id(void);
extern void func_asyncselect(void);
extern void func_emptycatalog(void);
extern void func_eventselectconnect(void);
extern void func_gethostname(void);
extern void func_getnameinfo(void);
extern void func_getnameinfoserv(void);
extern void func_getpeername(void);
extern void func_getservbyname(void);
extern void func_getservbyport(void);
extern void func_getsockname(void);
extern void func_handleinherit(void);
extern void func_sendcancel(void);
extern void func_recvcancel(void);
extern void func_sendwhole(void);
extern void func_sendorder(void);
extern void func_sendroutine(void);
extern void func_transmitdelivered(void);
extern void func_failedwindowsend(void);
extern void func_sendthreadexit(void);
extern void func_recvthreadexit(void);
extern void func_selectresetfull(void);
extern void func_sendprocessexit(void);
extern void func_sendprocessexitchild(void);
extern void func_routinectx(void);
extern void func_notconn(void);
extern void func_tcpnodelay(void);
extern void func_tcpchurn(void);
extern void func_tcpnodelaysend(void);
extern void func_sockinherit(void);
extern void func_lowqueries(void);
extern void func_inheritedsocket(void);
extern void func_inheritedsocketchild(void);
extern void func_duplicateclose(void);
extern void func_duplicateclosechild(void);
extern void func_iocpskip(void);
extern void func_ioctlsocket(void);
extern void func_killpendingio(void);
extern void func_shortname(void);
extern void func_listen(void);
extern void func_udpconnreset(void);
extern void func_manysockets(void);
extern void func_mcast4send(void);
extern void func_mcastfilter(void);
extern void func_memleak(void);
extern void func_nbconnect(void);
extern void func_nonblocking(void);
extern void func_peerclose(void);
extern void func_nostartup(void);
extern void func_OwnHostname(void);
extern void func_ReverseLookup(void);
extern void func_ReverseLookup6(void);
extern void func_open_osfhandle(void);
extern void func_rcvbuf(void);
extern void func_pausedreaders(void);
extern void func_rcvmemory(void);
extern void func_rcvwindow(void);
extern void func_rawsock(void);
extern void func_readafterpeergone(void);
extern void func_recv(void);
extern void func_resetafterend(void);
extern void func_send(void);
extern void func_sendtoconnected(void);
extern void func_selecttimeval(void);
extern void func_selectclose(void);
extern void func_eventhandle(void);
extern void func_selectsets(void);
extern void func_selectlimits(void);
extern void func_selectmany(void);
extern void func_selectsendfull(void);
extern void func_shutdownrecv(void);
extern void func_sotimeout(void);
extern void func_socketscale(void);
extern void func_stringtoaddress(void);
extern void func_addrlistsort(void);
extern void func_udpbindretry(void);
extern void func_udpcancel(void);
extern void func_udpconnectname(void);
extern void func_udpevents(void);
extern void func_udpburst(void);
extern void func_udprecv(void);
extern void func_udpzerolen(void);
extern void func_urgent(void);
extern void func_v6only(void);
extern void func_wspsocketfail(void);
extern void func_ipv6literal(void);
extern void func_ipv6sock(void);
extern void func_ipv6tcp(void);
extern void func_ipv6udp(void);
extern void func_v4afterv6(void);
extern void func_udpoptions(void);
extern void func_unicastif(void);
extern void func_connectcycle(void);
extern void func_ephport(void);
extern void func_ephportremote(void);
extern void func_timewait(void);
extern void func_timewaitmirror(void);
extern void func_transmitfile(void);
extern void func_WSAAsync(void);
extern void func_WSAEnumNameSpaceProviders(void);
extern void func_WSAIoctl(void);
extern void func_WSAPoll(void);
extern void func_WSALookupService(void);
extern void func_WSARecv(void);
extern void func_WSARecvFrom(void);
extern void func_WSAStartup(void);
extern void func_WSARecvMsg(void);
extern void func_WSASendMsg(void);
extern void func_WSCGetProviderInfo(void);

const struct test winetest_testlist[] =
{
    { "abortiveclose", func_abortiveclose },
    { "accept", func_accept },
    { "acceptname", func_acceptname },
    { "acceptthreads", func_acceptthreads },
    { "loopbackalias", func_loopbackalias },
    { "loopbackecho", func_loopbackecho },
    { "acceptclose", func_acceptclose },
    { "acceptlag", func_acceptlag },
    { "backlog", func_backlog },
    { "basehandle", func_basehandle },
    { "backlog_listen", func_backlog_listen },
    { "backlog_open", func_backlog_open },
    { "backlog_replace", func_backlog_replace },
    { "backlogrefuse", func_backlogrefuse },
    { "backlogroom", func_backlogroom },
    { "bind", func_bind },
    { "bindconflict", func_bindconflict },
    { "BindHandleFailure", func_BindHandleFailure },
    { "broadcast", func_broadcast },
    { "close", func_close },
    { "closeaftersend", func_closeaftersend },
    { "closeaftersendchild", func_closeaftersendchild },
    { "closehold", func_closehold },
    { "closeholdchild", func_closeholdchild },
    { "closeholdleak", func_closeholdleak },
    { "closeblocked", func_closeblocked },
    { "closerace", func_closerace },
    { "connectex", func_connectex },
    { "connectexhandles", func_connectexhandles },
    { "connectexthreadexit", func_connectexthreadexit },
    { "updatecontexthandles", func_updatecontexthandles },
    { "connecterror", func_connecterror },
    { "connectstate", func_connectstate },
    { "cleanuppendingapc", func_cleanuppendingapc },
    { "GetAddrInfoEx", func_GetAddrInfoEx },
    { "gaiconcurrent", func_gaiconcurrent },
    { "getaddrinfo", func_getaddrinfo },
    { "getaddrinfo6", func_getaddrinfo6 },
    { "getaddrinfocanon", func_getaddrinfocanon },
    { "GetHostNameW", func_GetHostNameW },
    { "gethostname", func_gethostname },
    { "getnameinfo", func_getnameinfo },
    { "getnameinfoserv", func_getnameinfoserv },
    { "getpeername", func_getpeername },
    { "getservbyname", func_getservbyname },
    { "getservbyport", func_getservbyport },
    { "getsockname", func_getsockname },
    { "handleinherit", func_handleinherit },
    { "sendcancel", func_sendcancel },
    { "recvcancel", func_recvcancel },
    { "sendwhole", func_sendwhole },
    { "sendorder", func_sendorder },
    { "sendroutine", func_sendroutine },
    { "transmitdelivered", func_transmitdelivered },
    { "failedwindowsend", func_failedwindowsend },
    { "sendthreadexit", func_sendthreadexit },
    { "recvthreadexit", func_recvthreadexit },
    { "selectresetfull", func_selectresetfull },
    { "sendprocessexit", func_sendprocessexit },
    { "sendprocessexitchild", func_sendprocessexitchild },
    { "routinectx", func_routinectx },
    { "notconn", func_notconn },
    { "addresschange", func_addresschange },
    { "addrchange6", func_addrchange6 },
    { "connectbyname", func_connectbyname },
    { "connectbylist", func_connectbylist },
    { "connectexcontext", func_connectexcontext },
    { "acceptv6id", func_acceptv6id },
    { "asyncselect", func_asyncselect },
    { "emptycatalog", func_emptycatalog },
    { "eventselectconnect", func_eventselectconnect },
    { "tcpnodelay", func_tcpnodelay },
    { "tcpchurn", func_tcpchurn },
    { "tcpnodelaysend", func_tcpnodelaysend },
    { "sockinherit", func_sockinherit },
    { "lowqueries", func_lowqueries },
    { "inheritedsocket", func_inheritedsocket },
    { "inheritedsocketchild", func_inheritedsocketchild },
    { "duplicateclose", func_duplicateclose },
    { "duplicateclosechild", func_duplicateclosechild },
    { "iocpskip", func_iocpskip },
    { "ioctlsocket", func_ioctlsocket },
    { "killpendingio", func_killpendingio },
    { "shortname", func_shortname },
    { "listen", func_listen },
    { "udpconnreset", func_udpconnreset },
    { "manysockets", func_manysockets },
    { "mcast4send", func_mcast4send },
    { "mcastfilter", func_mcastfilter },
    { "memleak", func_memleak },
    { "nbconnect", func_nbconnect },
    { "nonblocking", func_nonblocking },
    { "peerclose", func_peerclose },
    { "nostartup", func_nostartup },
    { "open_osfhandle", func_open_osfhandle },
    { "OwnHostname", func_OwnHostname },
    { "ReverseLookup", func_ReverseLookup },
    { "ReverseLookup6", func_ReverseLookup6 },
    { "rcvbuf", func_rcvbuf },
    { "pausedreaders", func_pausedreaders },
    { "rcvmemory", func_rcvmemory },
    { "rcvwindow", func_rcvwindow },
    { "rawsock", func_rawsock },
    { "readafterpeergone", func_readafterpeergone },
    { "recv", func_recv },
    { "resetafterend", func_resetafterend },
    { "send", func_send },
    { "sendtoconnected", func_sendtoconnected },
    { "selecttimeval", func_selecttimeval },
    { "selectclose", func_selectclose },
    { "eventhandle", func_eventhandle },
    { "selectsets", func_selectsets },
    { "selectlimits", func_selectlimits },
    { "selectmany", func_selectmany },
    { "selectsendfull", func_selectsendfull },
    { "shutdownrecv", func_shutdownrecv },
    { "sotimeout", func_sotimeout },
    { "socketscale", func_socketscale },
    { "stringtoaddress", func_stringtoaddress },
    { "addrlistsort", func_addrlistsort },
    { "udpbindretry", func_udpbindretry },
    { "udpcancel", func_udpcancel },
    { "udpconnectname", func_udpconnectname },
    { "udpevents", func_udpevents },
    { "udpburst", func_udpburst },
    { "udprecv", func_udprecv },
    { "udpzerolen", func_udpzerolen },
    { "urgent", func_urgent },
    { "v6only", func_v6only },
    { "wspsocketfail", func_wspsocketfail },
    { "ipv6literal", func_ipv6literal },
    { "ipv6sock", func_ipv6sock },
    { "ipv6tcp", func_ipv6tcp },
    { "ipv6udp", func_ipv6udp },
    { "v4afterv6", func_v4afterv6 },
    { "udpoptions", func_udpoptions },
    { "unicastif", func_unicastif },
    { "connectcycle", func_connectcycle },
    { "ephport", func_ephport },
    { "ephportremote", func_ephportremote },
    { "timewait", func_timewait },
    { "timewaitmirror", func_timewaitmirror },
    { "transmitfile", func_transmitfile },
    { "WSAAsync", func_WSAAsync },
    { "WSAEnumNameSpaceProviders", func_WSAEnumNameSpaceProviders },
    { "WSAIoctl", func_WSAIoctl },
    { "WSAPoll", func_WSAPoll },
    { "WSALookupService", func_WSALookupService },
    { "WSARecv", func_WSARecv },
    { "WSARecvFrom", func_WSARecvFrom },
    { "WSAStartup", func_WSAStartup },
    { "WSARecvMsg", func_WSARecvMsg },
    { "WSASendMsg", func_WSASendMsg },
    { "WSCGetProviderInfo", func_WSCGetProviderInfo },
    { 0, 0 }
};

