#include <rosdhcp.h>
#include <ws2tcpip.h>

SOCKET ServerSocket;

void SocketInit() {
    ServerSocket = socket( AF_INET, SOCK_DGRAM, 0 );
}

/* The one DHCP socket serves every adapter; IP_UNICAST_IF is set per send, so two sends of different adapters
   (the dispatch thread and the adapter discovery thread) must not interleave their option and their datagram */
static volatile LONG SendBusy;

ssize_t send_packet( struct interface_info *ip,
                     struct dhcp_packet *p,
                     size_t size,
                     struct in_addr addr,
                     struct sockaddr_in *broadcast,
                     struct hardware *hardware ) {
    int result;
    PDHCP_ADAPTER Adapter = CONTAINING_RECORD(ip, DHCP_ADAPTER, DhclientInfo);
    DWORD IfIndex = Adapter->IfMib.dwIndex;
    DWORD NetIndex = htonl(IfIndex);
    DWORD Zero = 0;
    int Error = 0;

    if (size > INT_MAX)
        return WSAEMSGSIZE;

    while (InterlockedCompareExchange(&SendBusy, 1, 0) != 0)
        Sleep(0);

    /* Leave by the adapter of this state machine (as Windows does: its DISCOVER, REQUEST and renewals of an
       adapter go out on that adapter's link), not by the one the route table or the interface list happens to
       prefer. The index is in network byte order, as on Windows */
    if (IfIndex != 0 &&
        setsockopt( ip->wfdesc, IPPROTO_IP, IP_UNICAST_IF, (const char *)&NetIndex, sizeof(NetIndex) ) != 0) {
        /* A refused index must not silence the adapter: send as before, by the route table's choice */
        note ("send_packet: IP_UNICAST_IF %lu: %x", IfIndex, WSAGetLastError());
        setsockopt( ip->wfdesc, IPPROTO_IP, IP_UNICAST_IF, (const char *)&Zero, sizeof(Zero) );
    }

    result =
        sendto( ip->wfdesc, (char *)p, (int)size, 0,
                (struct sockaddr *)broadcast, sizeof(*broadcast) );
    if (result < 0)
        Error = WSAGetLastError();

    InterlockedExchange(&SendBusy, 0);

    if (result < 0) {
        note ("send_packet: %x", Error);
        if (Error == WSAENETUNREACH)
            note ("send_packet: please consult README file%s",
                  " regarding broadcast address.");
    }

    return result;
}

ssize_t receive_packet(struct interface_info *ip,
                       unsigned char *packet_data,
                       size_t packet_len,
                       struct sockaddr_in *dest,
                       struct hardware *hardware ) {
    int recv_addr_size = sizeof(*dest);
    int result;

    if (packet_len > INT_MAX)
        return WSAEMSGSIZE;

    result =
        recvfrom (ip -> rfdesc, (char *)packet_data, (int)packet_len, 0,
                  (struct sockaddr *)dest, &recv_addr_size );
    return result;
}
