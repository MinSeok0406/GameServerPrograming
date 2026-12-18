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

constexpr int64_t ce_ReleaseFlagOn = (int64_t)1 << 32;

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

    union
    {
        struct
        {
            long count;
            long releaseFlag;
        };
        int64_t ioRelease;
    };
};