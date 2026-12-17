#pragma once
#include <stack>
#include "protocol.h"
#include <MSWSock.h>
#include "SerializationBuffer.h"
#include "ObjectFreeList.h"

#define CLIENT 6

constexpr uint64_t MAX_SESSION = 64 * 1024;
constexpr uint64_t INDEX_MASK = MAX_SESSION - 1;

constexpr uint32_t ce_PacketPoolInit = 10000;

// ------------------------------------------------------------------
// [ACCEPTEX] 상수
// ------------------------------------------------------------------
// 미리 걸어 둘 AcceptEx 개수
constexpr int ce_AcceptPostCount = 200;

// listen 소켓을 IOCP 에 연결할 때 쓰는 완료 키
constexpr uint64_t ce_AcceptKey = (uint64_t)-1;
constexpr unsigned long ce_AddrLen = sizeof(SOCKADDR_IN) + 16;

// [ACCEPTEX] AcceptEx 요청 하나 = OVERLAPPED + 미리 만든 소켓 + 주소 버퍼
struct AcceptOverlapped
{
    WSAOVERLAPPED   overlapped;
    SOCKET          sock;
    char            addrBuf[ce_AddrLen * 2];
};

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

        for (auto i = 0; i < ce_AcceptPostCount; ++i)
        {
            acceptOLs[i].sock = INVALID_SOCKET;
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

    // [ACCEPTEX] AcceptEx 요청 걸기 / 완료 처리 / 세션 세팅
    bool postAccept(AcceptOverlapped* ao);
    bool OnAcceptComplete(int GQCSret, LPOVERLAPPED overlapped);
    bool setupSession(SOCKET client_sock, const SOCKADDR_IN& clientaddr);

    // [ACCEPTEX] listen 소켓과 수락된 소켓에 같은 옵션을 건다
    bool setSocketOption(SOCKET sock);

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

    HANDLE hcp;
    HANDLE hThreads[CLIENT];

    ObjectFreeList<SerializationBuffer> packetPool;

    // ------------------------------------------------------------------
    // [ACCEPTEX] 멤버
    // ------------------------------------------------------------------
    bool                        nagle = true;
    LPFN_ACCEPTEX               fnAcceptEx = nullptr;
    LPFN_GETACCEPTEXSOCKADDRS   fnGetAddrs = nullptr;
    AcceptOverlapped            acceptOLs[ce_AcceptPostCount];

    long isShutdown = 0;
    long pendingAcceptCount = 0; // 걸려 있는 AcceptEx 수 (종료 시 0 이 될 때까지 대기)
};