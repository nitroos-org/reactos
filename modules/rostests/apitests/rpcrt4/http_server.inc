/* A small HTTP server on 127.0.0.1:80 (ncacn_http without SSL always connects to port 80 here), and a call through
 * it. It answers every request with what Answer writes for it, and keeps the connection, unless Raw answers it.
 * The connections are served at the same time. */
typedef struct _HTTP_SERVER
{
    SOCKET Listen;
    HANDLE Thread;
    volatile LONG Stop;
    volatile LONG Requests;
    /* called for every request; Authorization: the value of that header, "" without one */
    void (*Answer)(struct _HTTP_SERVER *Server, const char *Authorization, char *Response, size_t Size);
    /* when set, called first with the whole head of the request. TRUE: it sent the answer or wants none */
    BOOL (*Raw)(struct _HTTP_SERVER *Server, SOCKET Socket, const char *Request);
    volatile LONG Connections;
    char First[2048], Last[2048]; /* the Authorization values of the first and the last request */
    void *Context;
} HTTP_SERVER;

static const char ForbiddenAnswer[] = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n";

static void HttpServeConnection(HTTP_SERVER *Server, SOCKET Socket)
{
    static const char Name[] = "\r\nAuthorization: ";
    char Request[8192], Value[2048], Response[8192], *Start, *End;
    DWORD Timeout = 100;
    int Used = 0, Got;

    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    while (!Server->Stop)
    {
        Got = recv(Socket, Request + Used, sizeof(Request) - 1 - Used, 0);
        if (Got == SOCKET_ERROR && WSAGetLastError() == WSAETIMEDOUT)
            continue;
        if (Got <= 0)
            return;
        Used += Got;
        Request[Used] = 0;
        if (!strstr(Request, "\r\n\r\n"))
        {
            if (Used == sizeof(Request) - 1)
                return;
            continue;
        }

        if (Server->Raw && Server->Raw(Server, Socket, Request))
        {
            Used = 0;
            continue;
        }

        Value[0] = 0;
        Start = strstr(Request, Name);
        if (Start)
        {
            Start += sizeof(Name) - 1;
            End = strstr(Start, "\r\n");
            if (End - Start < sizeof(Value))
            {
                memcpy(Value, Start, End - Start);
                Value[End - Start] = 0;
            }
        }
        if (InterlockedIncrement(&Server->Requests) == 1)
            strcpy(Server->First, Value);
        strcpy(Server->Last, Value);
        Server->Answer(Server, Value, Response, sizeof(Response));
        send(Socket, Response, strlen(Response), 0);
        Used = 0;
    }
}

typedef struct _HTTP_CONNECTION
{
    HTTP_SERVER *Server;
    SOCKET Socket;
} HTTP_CONNECTION;

static DWORD WINAPI HttpConnectionThread(PVOID Parameter)
{
    HTTP_CONNECTION Connection = *(HTTP_CONNECTION *)Parameter;

    HeapFree(GetProcessHeap(), 0, Parameter);
    HttpServeConnection(Connection.Server, Connection.Socket);
    closesocket(Connection.Socket);
    InterlockedDecrement(&Connection.Server->Connections);
    return 0;
}

static DWORD WINAPI HttpServerThread(PVOID Parameter)
{
    HTTP_SERVER *Server = Parameter;
    struct timeval Tv = { 0, 100000 };
    fd_set Set;
    HTTP_CONNECTION *Connection;
    SOCKET Socket;
    HANDLE Thread;

    while (!Server->Stop)
    {
        FD_ZERO(&Set);
        FD_SET(Server->Listen, &Set);
        if (select(0, &Set, NULL, NULL, &Tv) != 1)
            continue;
        Socket = accept(Server->Listen, NULL, NULL);
        if (Socket == INVALID_SOCKET)
            continue;
        Connection = HeapAlloc(GetProcessHeap(), 0, sizeof(*Connection));
        Thread = NULL;
        InterlockedIncrement(&Server->Connections);
        if (Connection)
        {
            Connection->Server = Server;
            Connection->Socket = Socket;
            Thread = CreateThread(NULL, 0, HttpConnectionThread, Connection, 0, NULL);
        }
        if (Thread)
        {
            CloseHandle(Thread);
            continue;
        }
        HeapFree(GetProcessHeap(), 0, Connection);
        closesocket(Socket);
        InterlockedDecrement(&Server->Connections);
    }
    while (Server->Connections)
        Sleep(10);
    return 0;
}

static BOOL HttpServerStart(HTTP_SERVER *Server)
{
    struct sockaddr_in Address;
    WSADATA Data;

    if (WSAStartup(MAKEWORD(2, 2), &Data))
        return FALSE;
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Address.sin_port = htons(80);
    Server->Stop = 0;
    Server->Listen = socket(AF_INET, SOCK_STREAM, 0);
    if (Server->Listen != INVALID_SOCKET &&
        !bind(Server->Listen, (struct sockaddr *)&Address, sizeof(Address)) && !listen(Server->Listen, 5))
    {
        Server->Thread = CreateThread(NULL, 0, HttpServerThread, Server, 0, NULL);
        if (Server->Thread)
            return TRUE;
    }
    if (Server->Listen != INVALID_SOCKET)
        closesocket(Server->Listen);
    WSACleanup();
    return FALSE;
}

static void HttpServerStop(HTTP_SERVER *Server)
{
    Server->Stop = 1;
    WaitForSingleObject(Server->Thread, INFINITE);
    CloseHandle(Server->Thread);
    closesocket(Server->Listen);
    WSACleanup();
}

/* a call without data to an interface that nobody has */
static RPC_STATUS EmptyCall(RPC_BINDING_HANDLE Binding)
{
    static RPC_CLIENT_INTERFACE Interface =
    {
        sizeof(Interface), { { 0x5ec0ad20, 0x4321, 0x1234, { 0, 0, 0, 0, 0, 0, 0, 0x32 } }, { 1, 0 } },
        { { 0x8A885D04, 0x1CEB, 0x11C9, { 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60 } }, { 2, 0 } }
    };
    RPC_MESSAGE Message;
    RPC_STATUS Status;

    ZeroMemory(&Message, sizeof(Message));
    Message.Handle = Binding;
    Message.RpcInterfaceInformation = &Interface;
    Message.DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
    Message.BufferLength = 4;
    Status = I_RpcGetBuffer(&Message);
    if (Status != RPC_S_OK)
        return Status;
    ZeroMemory(Message.Buffer, 4);
    Status = I_RpcSendReceive(&Message);
    if (Status == RPC_S_OK)
        I_RpcFreeBuffer(&Message);
    return Status;
}

/* one call through ncacn_http with these credentials for the HTTP server; the scheme 0: without credentials */
static RPC_STATUS HttpCall(ULONG Scheme, const WCHAR *User, const WCHAR *Password)
{
    SEC_WINNT_AUTH_IDENTITY_W Identity;
    RPC_HTTP_TRANSPORT_CREDENTIALS_W Http;
    RPC_SECURITY_QOS_V2_W Qos;
    RPC_BINDING_HANDLE Binding;
    RPC_STATUS Status;

    Status = RpcBindingFromStringBindingW((RPC_WSTR)L"ncacn_http:127.0.0.1[1025]", &Binding);
    ok(Status == RPC_S_OK, "binding: %ld\n", Status);
    if (Status != RPC_S_OK)
        return RPC_S_OK;
    if (!Scheme)
    {
        Status = EmptyCall(Binding);
        RpcBindingFree(&Binding);
        return Status;
    }

    ZeroMemory(&Identity, sizeof(Identity));
    Identity.User = (unsigned short *)User;
    Identity.UserLength = wcslen(User);
    Identity.Password = (unsigned short *)Password;
    Identity.PasswordLength = wcslen(Password);
    Identity.Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;
    ZeroMemory(&Http, sizeof(Http));
    Http.TransportCredentials = &Identity;
    Http.AuthenticationTarget = RPC_C_HTTP_AUTHN_TARGET_SERVER;
    Http.NumberOfAuthnSchemes = 1;
    Http.AuthnSchemes = &Scheme;
    ZeroMemory(&Qos, sizeof(Qos));
    Qos.Version = 2;
    Qos.ImpersonationType = RPC_C_IMP_LEVEL_IMPERSONATE;
    Qos.AdditionalSecurityInfoType = RPC_C_AUTHN_INFO_TYPE_HTTP;
    Qos.u.HttpCredentials = &Http;
    Status = RpcBindingSetAuthInfoExW(Binding, NULL, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_WINNT, NULL,
                                      RPC_C_AUTHZ_NONE, (RPC_SECURITY_QOS *)&Qos);
    ok(Status == RPC_S_OK, "scheme %lu: RpcBindingSetAuthInfoExW %ld\n", Scheme, Status);
    if (Status == RPC_S_OK)
        Status = EmptyCall(Binding);
    RpcBindingFree(&Binding);
    return Status;
}
