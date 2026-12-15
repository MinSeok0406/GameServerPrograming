#pragma once
#include <stack>
#include "protocol.h"
#include "SerializationBuffer.h"
#include "ObjectFreeList.h"

#define CLIENT 6

constexpr uint64_t MAX_SESSION = 64 * 1024;
constexpr uint64_t INDEX_MASK = MAX_SESSION - 1;

constexpr uint32_t ce_PacketPoolInit = 10000;

class LanServer
{
public:
    LanServer() : listen_sock(NULL), hcp(NULL), packetPool(ce_PacketPoolInit, false)
    {
        // 세션 배열 초기화
        InitializeSRWLock(&indexLock);

        for (auto i = 0; i < CLIENT; ++i)
        {
            hThreads[i] = NULL;
        }
    }

    virtual ~LanServer()
    {
    }

    LanServer(const LanServer&) = delete;
    LanServer& operator=(const LanServer&) = delete;
    
    bool Start(uint16_t port, unsigned long workerThread, bool isNagle, unsigned long NumberOfConcurrentThreads, uint32_t maxSessionCount);
    void Stop();
    void Update();

    bool disconnect(uint64_t sessionID);
    bool sendPacket(uint64_t sessionID, SerializationBuffer* packet);

    // 직렬화 버퍼 패킷 할당 및 해제
    SerializationBuffer* allocPacket();
    void freePacket(SerializationBuffer* packet);

    // 컨텐츠에서 재정의하는 함수
    virtual bool OnConnectionRequest(const wchar_t* ip, uint16_t port) = 0;
    virtual void OnAccept(uint64_t sessionID, const wchar_t* ip, uint16_t port) = 0;
    virtual void OnRelease(uint64_t sessionID) = 0;
    virtual void OnRecv(uint64_t sessionID, SerializationBuffer* packet) = 0;

private:
    static uint32_t WINAPI IOCPThreadProc(LPVOID arg);
    static uint32_t WINAPI acceptThreadProc(LPVOID param);
    void IOCPThread();
    void acceptThread();

    bool sendPost(Session* session);
    bool recvPost(Session* session);

    bool releaseSession(Session* session);
    bool decrementCount(Session* session);

    // [IO-RELEASE] sessionID 로 세션을 찾아 count 로 붙잡는다.
    //  성공하면 세션 포인터, 이미 release 됐거나 다른 세션이면 nullptr
    //  성공했으면 사용 후 반드시 decrementCount 로 놓아야 한다.
    Session* acquireSession(uint64_t sessionID);

    // [SESSION-ARRAY] 세션에 남은 패킷을 전부 반납 (releaseSession, Stop 에서 사용)
    bool clearSendPackets(Session* session);

    SOCKET listen_sock;
    SRWLOCK indexLock;

    Session* sessions = nullptr;
    uint32_t maxSession = 0;

    std::stack<uint16_t> sessionIndex;

    uint64_t idCounter = 0;
    long sessionCount = 0;

    HANDLE hcp;
    HANDLE hThreads[CLIENT];

    ObjectFreeList<SerializationBuffer> packetPool;
};