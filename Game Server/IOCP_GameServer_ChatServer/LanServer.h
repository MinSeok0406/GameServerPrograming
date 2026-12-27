#pragma once
#include "protocol.h"
#include "SerializationBuffer.h"
#include "ObjectFreeList.h"
#include "LockFreeStack.h"

#define CLIENT 6

constexpr uint64_t MAX_SESSION = 64 * 1024;
constexpr uint64_t INDEX_MASK = MAX_SESSION - 1;

constexpr uint32_t ce_PacketPoolInit = 10000;

// [STOP] 모든 세션이 release 될 때까지 기다리는 최대 시간 (ms)
constexpr unsigned long ce_StopWaitMs = 10000;

/*// ------------------------------------------------------------------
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
};*/

class LanServer
{
public:
    LanServer() : listen_sock(NULL), hcp(NULL), packetPool(ce_PacketPoolInit, false), hAcceptThread(NULL)
    {
        for (auto i = 0; i < CLIENT; ++i)
        {
            hThreads[i] = NULL;
        }

/*        for (auto i = 0; i < ce_AcceptPostCount; ++i)
        {
            acceptOLs[i].sock = INVALID_SOCKET;
        }*/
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

    // [TIMEOUT] 모니터 출력용: 지금까지 타임아웃으로 끊은 세션 수
    long getTimeoutCount() const { return timeoutCount; }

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
    //bool postAccept(AcceptOverlapped* ao);
    //bool OnAcceptComplete(int GQCSret, LPOVERLAPPED overlapped);
    //bool setupSession(SOCKET client_sock, const SOCKADDR_IN& clientaddr);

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

    // [DISCONNECT-FLAG] 이미 붙잡은 세션을 끊는다 (플래그 + 걸려 있는 I/O 취소)
    bool disconnectSession(Session* session);

    // [TIMEOUT] 모든 세션을 돌며 마지막 수신 시각이 오래된 세션을 끊는다 (Update 스레드에서 호출)
    bool checkTimeout();

    // [SESSION-ARRAY] 세션에 남은 패킷을 전부 반납 (releaseSession, Stop 에서 사용)
    bool clearSendPackets(Session* session);

    SOCKET listen_sock;

    bool     nagle = true;
    Session* sessions = nullptr;
    uint32_t maxSession = 0;

    //  accept 스레드(pop) 와 워커들(release 에서 push) 이 락 없이 동시에 접근
    LockFreeStack<uint16_t> sessionIndex;

    uint64_t idCounter = 0;

    long timeoutCount = 0;

    HANDLE hcp;
    HANDLE hAcceptThread;
    HANDLE hThreads[CLIENT];

    TlsObjectFreeList<SerializationBuffer> packetPool;

    // ------------------------------------------------------------------
    // [ACCEPTEX] 멤버
    // ------------------------------------------------------------------
/*    
    LPFN_ACCEPTEX               fnAcceptEx = nullptr;
    LPFN_GETACCEPTEXSOCKADDRS   fnGetAddrs = nullptr;
    AcceptOverlapped            acceptOLs[ce_AcceptPostCount];

    long isShutdown = 0;
    long pendingAcceptCount = 0; // 걸려 있는 AcceptEx 수 (종료 시 0 이 될 때까지 대기)*/
};