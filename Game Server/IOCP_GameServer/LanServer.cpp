#include "LanServer.h"
#include <process.h>
#include <conio.h>
#include <cstdio>
#include "CrashDump.h"
#include "Profile.h"

CrashDump g_crashDump;
OVERLAPPED g_sendPostOL;

extern uint64_t acceptCount;

bool LanServer::Start(uint16_t port, unsigned long workerThread, bool isNagle, unsigned long NumberOfConcurrentThreads, uint32_t maxSessionCount)
{
    if (maxSessionCount == 0 || maxSessionCount > MAX_SESSION)
    {
        return false;
    }

    maxSession = maxSessionCount;
    sessions = new Session[maxSession];

    for (uint32_t i = 0; i < maxSession; ++i)
    {
        Session& session = sessions[i];

        session.sendOL = new SendOverlapped;
        session.sendOL->overlappedType = (uint32_t)TYPE::SEND;
        session.recvOL = new RecvOverlapped;
        session.recvOL->overlappedType = (uint32_t)TYPE::RECV;

        for (auto j = 0; j < ce_SendArraySize; ++j)
        {
            session.sendArray[j] = nullptr;
        }

        for (auto j = 0; j < ce_MaxWsaBuf; ++j)
        {
            session.sendingPackets[j] = nullptr;
        }

        session.sessionID = 0;
        session.socket = INVALID_SOCKET;
        session.sendRear = 0;
        session.sendFront = 0;
        session.sendArrayCount = 0;
        session.sendingCount = 0;
        session.sendflag = 0;

        session.ioRelease = ce_ReleaseFlagOn;
    }

    for (auto i = (int)maxSession - 1; i >= 0; --i)
    {
        sessionIndex.push(static_cast<uint16_t>(i));
    }

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        return false;
    }

    hcp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, NumberOfConcurrentThreads - 2);
    if (hcp == NULL)
    {
        return false;
    }

    for (uint32_t i = 0; i < workerThread; ++i)
    {
        hThreads[i] = (HANDLE)_beginthreadex(NULL, 0, IOCPThreadProc, this, 0, NULL);
        if (hThreads[i] == NULL)
        {
            return false;
        }
    }

    listen_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_sock == INVALID_SOCKET)
    {
        printf("socket : %d\n", WSAGetLastError());
        return false;
    }

    linger optval;
    optval.l_onoff = 1;
    optval.l_linger = 0;
    setsockopt(listen_sock, SOL_SOCKET, SO_LINGER, (const char*)&optval, sizeof(optval));

    int newSize = 0;
    setsockopt(listen_sock, SOL_SOCKET, SO_SNDBUF, (const char*)&newSize, sizeof(newSize));
    setsockopt(listen_sock, SOL_SOCKET, SO_RCVBUF, (const char*)&newSize, sizeof(newSize));

    if (!isNagle)
    {
        int flag = 1;
        setsockopt(listen_sock, IPPROTO_TCP, TCP_NODELAY, (const char*)&flag, sizeof(flag));
    }

    SOCKADDR_IN serveraddr;
    memset(&serveraddr, 0, sizeof(serveraddr));
    serveraddr.sin_family = AF_INET;
    serveraddr.sin_addr.s_addr = htonl(INADDR_ANY);
    serveraddr.sin_port = htons(port);

    int bindRet = bind(listen_sock, (SOCKADDR*)&serveraddr, sizeof(serveraddr));
    if (bindRet == SOCKET_ERROR)
    {
        printf("bind : %d\n", WSAGetLastError());
        return false;
    }

    int listenRet = listen(listen_sock, SOMAXCONN_HINT(60000));
    if (listenRet == SOCKET_ERROR)
    {
        printf("listen : %d\n", WSAGetLastError());
        return false;
    }

    HANDLE hThread;
    hThread = (HANDLE)_beginthreadex(NULL, 0, acceptThreadProc, this, 0, NULL);
    if (hThread == NULL)
    {
        return false;
    }
    CloseHandle(hThread);

    return true;
}

void LanServer::Stop()
{
    WaitForMultipleObjects(CLIENT, hThreads, TRUE, INFINITE);

    for (auto i = 0; i < CLIENT; ++i)
    {
        CloseHandle(hThreads[i]);
    }

    if (sessions != nullptr)
    {
        for (uint32_t i = 0; i < maxSession; ++i)
        {
            Session& session = sessions[i];
            if (session.releaseFlag == 0)
            {
                closesocket(session.socket);
                clearSendPackets(&session);
            }

            delete session.sendOL;
            delete session.recvOL;
        }

        delete[] sessions;
        sessions = nullptr;
    }

    CloseHandle(hcp);
    WSACleanup();
}

void LanServer::Update()
{
    while (true)
    {
        if (_kbhit())
        {
            int ch = _getch();

            if (ch == 's' || ch == 'S')
            {
                SYSTEMTIME st;
                GetLocalTime(&st);

                wchar_t fileName[64];
                swprintf_s(fileName, L"Profile_%04d%02d%02d_%02d%02d%02d.txt",
                    st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

                ProfileDataOutText(fileName);
                wprintf(L"[Profile] save : %ls\n", fileName);   // 로케일 설정이 없어서 ASCII로 출력
            }
            else if (ch == 'r' || ch == 'R')
            {
                ProfileReset();
                wprintf(L"[Profile] reset\n");
            }
            else if (ch == 'q' || ch == 'Q')
            {
                closesocket(listen_sock);
                for (auto i = 0; i < CLIENT; ++i)
                {
                    PostQueuedCompletionStatus(hcp, 0, 0, NULL);
                }
                break;
            }
        }

        Sleep(20);
    }
}

bool LanServer::disconnect(uint64_t sessionID)
{
    Session* session = acquireSession(sessionID);
    if (session == nullptr)
    {
        return false;
    }

    CancelIoEx((HANDLE)session->socket, NULL);

    decrementCount(session);
    return true;
}

bool LanServer::sendPacket(uint64_t sessionID, SerializationBuffer* packet)
{
    PRO_SCOPE(L"sendPacket");

    Session* session = acquireSession(sessionID);
    if (session == nullptr)
    {
        freePacket(packet);
        return false;
    }

    if (session->sendArrayCount >= ce_SendArraySize)
    {
        //g_crashDump.Crash();
        freePacket(packet);
        CancelIoEx((HANDLE)session->socket, NULL);
        decrementCount(session);
        return false;
    }

    if (session->sendArray[session->sendRear] != nullptr)
    {
        g_crashDump.Crash();
    }

    session->sendArray[session->sendRear] = packet;
    session->sendRear = (session->sendRear + 1) & ce_SendArrayMask;
    InterlockedIncrement(&session->sendArrayCount);

    InterlockedIncrement(&session->count);
    PostQueuedCompletionStatus(hcp, 0, (uint64_t)session, &g_sendPostOL);

    // count 가 0이면 releaseSession 수행
    decrementCount(session);

    return true;
}

SerializationBuffer* LanServer::allocPacket()
{
    // new 비용 측정
    PRO_SCOPE(L"allocPacket");

    SerializationBuffer* packet = packetPool.Alloc();
    packet->clear();
    return packet;
}

void LanServer::freePacket(SerializationBuffer* packet)
{
    // delete 비용 측정
    PRO_SCOPE(L"freePacket");

    packetPool.Free(packet);
}

uint32_t __stdcall LanServer::IOCPThreadProc(LPVOID arg)
{
    auto thread = static_cast<LanServer*>(arg);
    thread->IOCPThread();

    return 0;
}

uint32_t __stdcall LanServer::acceptThreadProc(LPVOID param)
{
    auto thread = static_cast<LanServer*>(param);
    thread->acceptThread();

    return 0;
}

void LanServer::IOCPThread()
{
    Session* session;

    while (true)
    {
        unsigned long transferred;
        LPOVERLAPPED overlapped;
        auto GQCSret = GetQueuedCompletionStatus(hcp, &transferred, (uint64_t*)&session, &overlapped, INFINITE);
        //printf("GQCS ret:%d transferred:%lu ol:%p\n", GQCSret, transferred, overlapped);

        if (GQCSret == TRUE && overlapped == NULL)
        {
            // 스레드 종료
            printf("WorkerThread Exit\n");
            break;
        }

        if (overlapped == &g_sendPostOL)
        {
            sendPost(session);
        }
        else if (GQCSret == FALSE || transferred == 0)
        {
            // 클라가 RST 보냄 -> 소켓 정리
            // 클라 정상 종료
            disconnect(session->sessionID);
            //printf("Client Exit\n");
        }
        else if (&(session->recvOL->overlapped) == overlapped)
        {
            session->recvQ.MoveRear(transferred);
            //printf("[recv] transferred:%lu recvQ use:%d\n", transferred, session->recvQ.GetUseSize());

            SerializationBuffer packet;
            packet.clear();
            auto dequeueRet = session->recvQ.Dequeue(packet.getBufferPtr(), session->recvQ.GetUseSize());
            packet.moveReadPos(dequeueRet);
            //printf("[recv] dequeueRet:%d packet size:%d\n", dequeueRet, packet.getDataSize());

            PRO_BEGIN(L"OnRecv");
            OnRecv(session->sessionID, &packet);
            PRO_END(L"OnRecv");

            recvPost(session);
        }
        else if (&(session->sendOL->overlapped) == overlapped)
        {
            PRO_SCOPE(L"SendComplete");

            // WSABUF에 걸려있는 버퍼가 없는데, send 완료 통지가 오는게 말이 안됨
            if (session->sendingCount == 0)
            {
                g_crashDump.Crash();
            }

            for (long i = 0; i < session->sendingCount; ++i)
            {
                freePacket(session->sendingPackets[i]);
                session->sendingPackets[i] = nullptr;
            }
            session->sendingCount = 0;

            InterlockedExchange(&(session->sendflag), 0);
            sendPost(session);
        }

        decrementCount(session);

        //printf("Accept : %d \t Disconnect : %d \t Release : %d\n", sessionCount, disconnectCount, releaseCount);
    }
}

void LanServer::acceptThread()
{
    SOCKET client_sock;

    while (true)
    {
        SOCKADDR_IN clientaddr;
        int addrlen = sizeof(clientaddr);

        client_sock = accept(listen_sock, (SOCKADDR*)&clientaddr, &addrlen);
        if (client_sock == INVALID_SOCKET)
        {
            printf("accept : %d\n", WSAGetLastError());
            break;
        }

        acceptCount++;
        wchar_t ip[INET_ADDRSTRLEN];
        InetNtop(AF_INET, &clientaddr.sin_addr, ip, INET_ADDRSTRLEN);
        uint16_t port = ntohs(clientaddr.sin_port);

        if (!OnConnectionRequest(ip, port))
        {
            closesocket(client_sock);
            continue;
        }

        AcquireSRWLockExclusive(&indexLock);
        if (sessionIndex.empty())
        {
            ReleaseSRWLockExclusive(&indexLock);
            closesocket(client_sock);
            continue;
        }
        uint16_t index = sessionIndex.top();
        sessionIndex.pop();
        ReleaseSRWLockExclusive(&indexLock);

        Session* session = &sessions[index];

        // [IO-RELEASE] 반납된 칸인지 확인 (인덱스 중복 검출)
        if (session->releaseFlag != 1)
        {
            g_crashDump.Crash();
        }

        InterlockedIncrement(&session->count);

        session->sessionID = (++idCounter << 16) | index;
        session->socket = client_sock;
        memcpy(session->ip, ip, sizeof(ip));
        session->port = port;
        session->recvQ.ClearBuffer();
        session->sendRear = 0;
        session->sendFront = 0;
        session->sendArrayCount = 0;
        session->sendingCount = 0;
        session->sendflag = 0;

        memset(&(session->sendOL->overlapped), 0, sizeof(session->sendOL->overlapped));
        memset(&(session->recvOL->overlapped), 0, sizeof(session->recvOL->overlapped));

        CreateIoCompletionPort((HANDLE)session->socket, hcp, (uint64_t)session, 0);

        InterlockedIncrement(&sessionCount);

        InterlockedExchange(&session->releaseFlag, 0);

        OnAccept(session->sessionID, session->ip, session->port);

        recvPost(session);

        decrementCount(session);
    }
}

bool LanServer::sendPost(Session* session)
{
    PRO_SCOPE(L"sendPost");

    while (true)
    {
        if (InterlockedExchange(&(session->sendflag), 1) == 1)
            return false;   // 이미 누가 보내는 중

        if (session->sendArrayCount == 0)
        {
            InterlockedExchange(&(session->sendflag), 0);

            // 다른 스레드가 Enqueue하고
            // sendPost에서 튕겼을 수 있으니 한 번 더 확인
            if (session->sendArrayCount > 0)
                continue;

            return false;
        }
        break;
    }

    long cnt = min((int)session->sendArrayCount, ce_MaxWsaBuf);

    WSABUF wsabufs[ce_MaxWsaBuf];
    for (long i = 0; i < cnt; ++i)
    {
        SerializationBuffer* packet = session->sendArray[session->sendFront];
        if (packet == nullptr)
        {
            g_crashDump.Crash();
        }

        session->sendArray[session->sendFront] = nullptr;
        session->sendFront = (session->sendFront + 1) & ce_SendArrayMask;

        session->sendingPackets[i] = packet;
        wsabufs[i].buf = packet->getBufferPtr();
        wsabufs[i].len = packet->getDataSize();
    }
    session->sendingCount = cnt;
    InterlockedExchangeAdd(&session->sendArrayCount, -cnt);

    memset(&(session->sendOL->overlapped), 0, sizeof(session->sendOL->overlapped));
    InterlockedIncrement(&(session->count));
    
    PRO_BEGIN(L"WSASend");
    auto sendRet = WSASend(session->socket, wsabufs, cnt, NULL, 0, &(session->sendOL->overlapped), NULL);
    PRO_END(L"WSASend");

    if (sendRet == SOCKET_ERROR)
    {
        if (WSAGetLastError() != WSA_IO_PENDING)
        {
            disconnect(session->sessionID);
            decrementCount(session);
            return false;
        }
    }
    //printf("count : %d\n", session->count);
    //printf("sendRet : %d\n", sendRet);

    return true;
}

bool LanServer::recvPost(Session* session)
{
    memset(&(session->recvOL->overlapped), 0, sizeof(session->recvOL->overlapped));
    WSABUF recvWsaBuf;
    recvWsaBuf.buf = session->recvQ.GetRearBufferPtr();
    recvWsaBuf.len = session->recvQ.DirectEnqueueSize();

    if (recvWsaBuf.len == 0)
    {
        g_crashDump.Crash();
    }

    InterlockedIncrement(&(session->count));

    unsigned long flags = 0;

    PRO_BEGIN(L"WSARecv");
    auto recvRet = WSARecv(session->socket, &recvWsaBuf, 1, NULL, &flags, &(session->recvOL->overlapped), NULL);
    PRO_END(L"WSARecv");

    if (recvRet == SOCKET_ERROR)
    {
        if (WSAGetLastError() != WSA_IO_PENDING)
        {
            disconnect(session->sessionID);
            decrementCount(session);
            return false;
        }
    }
    //printf("count : %d\n", session->count);
    //printf("recvRet : %d\n", recvRet);

    return true;
}

bool LanServer::releaseSession(Session* session)
{
    if (InterlockedCompareExchange64(&session->ioRelease, ce_ReleaseFlagOn, 0) != 0)
    {
        return false;
    }

    PRO_SCOPE(L"releaseSession");

    uint64_t sessionID = session->sessionID;
    uint16_t index = static_cast<uint16_t>(sessionID & INDEX_MASK);

    clearSendPackets(session);

    closesocket(session->socket);
    session->socket = INVALID_SOCKET;

    OnRelease(session->sessionID);

    InterlockedDecrement(&sessionCount);

    AcquireSRWLockExclusive(&indexLock);
    sessionIndex.push(index);
    ReleaseSRWLockExclusive(&indexLock);
    return true;
}

bool LanServer::decrementCount(Session* session)
{
    if (InterlockedDecrement(&session->count) == 0)
    {
        releaseSession(session);
    }

    return true;
}

// ----------------------------------------------------------------------
// [IO-RELEASE] 세션 붙잡기
//  ① 먼저 count 를 올리고 ② 그 다음에 확인한다. (확인 → 잡기 순서면 그 사이에 release 가 끼어듦)
//  - releaseFlag == 1 : release CAS 가 이미 성공한 세션
//  - ID 불일치        : 반납 후 다른 접속에 재사용된 세션
//  실패 시 decrementCount 로 내려도 안전하다.
//  count 가 0 이 되어 releaseSession 을 불러도, ioRelease 가 {0, 0} 이 아니면 CAS 가 실패하므로
//  중복 release 가 저절로 걸러진다.
// ----------------------------------------------------------------------
Session* LanServer::acquireSession(uint64_t sessionID)
{
    uint64_t index = sessionID & INDEX_MASK;
    if (index >= maxSession)
    {
        return nullptr;
    }

    Session* session = &sessions[index];

    InterlockedIncrement(&session->count);

    if (session->releaseFlag == 1 || session->sessionID != sessionID)
    {
        decrementCount(session);
        return nullptr;
    }

    return session;
}

// ----------------------------------------------------------------------
// [SESSION-ARRAY] 세션에 남은 패킷을 전부 풀에 반납하고 슬롯을 비운다.
//  슬롯을 nullptr 로 비워 두는 게 중요하다.
//  → accept 에서 초기화 루프를 없앨 수 있고, sendPacket 의 슬롯 검사도 유지된다.
// ----------------------------------------------------------------------
bool LanServer::clearSendPackets(Session* session)
{
    for (auto i = 0; i < session->sendingCount; ++i)
    {
        freePacket(session->sendingPackets[i]);
        session->sendingPackets[i] = nullptr;
    }
    session->sendingCount = 0;

    while (session->sendArrayCount > 0)
    {
        freePacket(session->sendArray[session->sendFront]);
        session->sendArray[session->sendFront] = nullptr;
        session->sendFront = (session->sendFront + 1) & ce_SendArrayMask;
        --session->sendArrayCount;
    }

    return true;
}