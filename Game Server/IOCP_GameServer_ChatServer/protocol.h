#pragma once
#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>
#include "RingBuffer.h"
#include "SerializationBuffer.h"
#include "LockFreeQueue.h"

// [LF-QUEUE] 송신 대기 패킷이 이만큼 쌓이면 상대가 못 받고 있는 것으로 보고 끊는다.
constexpr long ce_SendQueueMax = 1024;
constexpr int ce_MaxWsaBuf = 300;

// [TIMEOUT] 이 시간 동안 아무것도 받지 못하면 서버가 끊는다 (ms)
constexpr unsigned long ce_RecvTimeoutMs = 30000;

// [TIMEOUT] 타임아웃 검사 주기 (ms)
constexpr unsigned long ce_TimeoutCheckMs = 1000;

constexpr int64_t ce_ReleaseFlagOn = (int64_t)1 << 32;

constexpr uint16_t ce_LenSize = 2;
constexpr uint16_t ce_MaxPayload = 1000;

enum class TYPE
{
    SEND,
    RECV
};

struct SendOverlapped
{
    WSAOVERLAPPED overlapped;
    uint32_t overlappedType;
};

struct RecvOverlapped
{
    WSAOVERLAPPED overlapped;
    uint32_t overlappedType;
};

struct Session
{
    uint64_t sessionID;
    SOCKET socket;
    wchar_t ip[INET_ADDRSTRLEN];
    uint16_t port;
    RingBuffer recvQ { 4 * 1024 };

    LockFreeQueue<SerializationBuffer*> sendQ;

    // WSASend에 걸려있는 패킷
    SerializationBuffer* sendingPackets[ce_MaxWsaBuf];
    long sendingCount;

    SendOverlapped* sendOL;
    RecvOverlapped* recvOL;
    long sendflag;
    long sendRequestFlag;

    union
    {
        struct
        {
            long count;
            long releaseFlag;
        };
        int64_t ioRelease;
    };

    // [TIMEOUT] 마지막으로 데이터를 받은 시각 (timeGetTime). recv 완료 때마다 갱신
    unsigned long lastRecvTime;

    // [DISCONNECT-FLAG] 1 이면 서버가 끊기로 한 세션
    //  → 새 WSARecv / WSASend 를 걸지 않고, 걸려 있는 I/O 는 취소해서 count 가 0 으로 내려가게 한다.
    long disconnectFlag;
};