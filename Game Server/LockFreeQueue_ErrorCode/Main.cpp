//------------------------------------------------------------
// LockFreeQueue 버그 재현 프로그램
//
// 스레드를 "정확히 그 줄"에서 멈췄다가 풀어주는 일시정지 지점(LFQ_TEST_POINT)을 이용해서
// 레이스를 확률이 아니라 매번 같은 순서로 일으킨다.
//
//  재현 1: ①의 ABA → 본인이 넣은 데이터의 순서가 뒤집힘     (12/15 코드의 enqueue)
//          FIXED는 Hazard Pointer로, A가 보고 있는 N1이 재할당되지 않는다
//  재현 2: _size == 0 검사 → dequeue 무한 루프              (12/15 코드의 dequeue)
//  재현 3: ② 실패 시 처음부터 다시 → 같은 노드 두 번 링크 → 사이클 (12/10 코드의 enqueue)
//
// 각 재현은 OLD(버그 있는 코드)와 FIXED(LockFreeQueue.h)를 같은 순서로 돌려서 비교한다.
//------------------------------------------------------------

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <Windows.h>
#include <process.h>
#include <cstdio>
#include <cstdint>
#include <functional>
#include "CrashDump.h"
using namespace std;

CrashDump g_crashDump;

//------------------------------------------------------------
// 일시정지 지점
//  armPause(역할, 지점) 해두면, 그 역할의 스레드가 그 지점에 "처음" 도착했을 때 멈춘다.
//  main은 waitArrive()로 도착을 기다렸다가, 원하는 일을 하고 resumePause()로 풀어준다.
//------------------------------------------------------------
enum Role
{
    ROLE_MAIN = 0,
    ROLE_A = 1,
    ROLE_B = 2,
    ROLE_C = 3
};

thread_local int t_role = ROLE_MAIN;

struct PausePoint
{
    long armed;
    int role;
    int point;
    HANDLE arrived;
    HANDLE resume;
};

PausePoint g_pause[4];

void testPoint(int id)
{
    for (PausePoint& p : g_pause)
    {
        if (p.armed && p.role == t_role && p.point == id)
        {
            if (InterlockedExchange(&p.armed, 0) == 1)
            {
                SetEvent(p.arrived);
                WaitForSingleObject(p.resume, INFINITE);
            }
        }
    }
}

// 역할마다 전용 슬롯을 쓴다.
// (빈 슬롯을 아무거나 재사용하면, A가 아직 resume을 기다리는 슬롯을 B가 가져가서
//  A를 깨우려던 신호가 B를 깨우는 일이 생긴다 — 실제로 처음 버전에서 겪은 버그)
int armPause(int role, int point)
{
    PausePoint& p = g_pause[role];
    if (p.arrived == NULL)
    {
        p.arrived = CreateEvent(NULL, FALSE, FALSE, NULL);
        p.resume = CreateEvent(NULL, FALSE, FALSE, NULL);
    }
    p.role = role;
    p.point = point;
    InterlockedExchange(&p.armed, 1);
    return role;
}

void waitArrive(int slot) { WaitForSingleObject(g_pause[slot].arrived, INFINITE); }
void resumePause(int slot) { SetEvent(g_pause[slot].resume); }

#define LFQ_TEST_POINT(id) testPoint(id)

#include "LockFreeQueue.h"
StackLog g_log[ce_logSize];
int64_t  g_logIndex = -1;
long     g_stopLog = 0;

//------------------------------------------------------------
// 스레드 유틸
//------------------------------------------------------------
struct Job
{
    int role;
    std::function<void()> fn;
};

uint32_t WINAPI jobThread(LPVOID param)
{
    Job* job = (Job*)param;
    t_role = job->role;
    job->fn();
    delete job;
    return 0;
}

HANDLE startThread(int role, std::function<void()> fn)
{
    return (HANDLE)_beginthreadex(NULL, 0, jobThread, new Job { role, fn }, 0, NULL);
}

bool waitThread(HANDLE h, DWORD ms)
{
    return WaitForSingleObject(h, ms) == WAIT_OBJECT_0;
}

template<typename T>
class OldQueue
{
public:
    OldQueue() : _size(0)
    {
        Node* newNode = _pool.Alloc();
        newNode->data = T();
        newNode->next = nullptr;
        _head = (uint64_t)newNode;
        _tail = _head;
    }

    void enqueue(T data);                   // 12/15 버전
    void enqueueRetryOnTailFail(T data);    // 12/10 버전 (② 실패하면 처음부터)
    void dequeue(T& data);                  // 12/15 버전

    long size() const { return _size; }
    int  peekForDebug(T* out, int maxCount) const;
    void flushRetiredForDebug() {}          // OLD는 dequeue에서 바로 Free하므로 할 일 없음

    volatile long helpCrashHit = 0;         // 원본의 DEQUEUE_HELP Crash() 줄을 지나간 횟수

private:
    struct Node
    {
        T     data;
        Node* next;
    };

    static constexpr uint64_t ce_addrMask = 0x00007FFF'FFFFFFFFull;
    static constexpr int      ce_cntShift = 47;
    static Node* toNode(uint64_t packed) { return (Node*)(packed & ce_addrMask); }
    static uint64_t getCnt(uint64_t packed) { return packed >> ce_cntShift; }
    static uint64_t pack(Node* node, uint64_t cnt) { return (cnt << ce_cntShift) | (uint64_t)node; }

    volatile uint64_t _head;
    volatile uint64_t _tail;
    ObjectFreeList<Node> _pool;
    volatile long _size;
};

template<typename T>
void OldQueue<T>::enqueue(T data)
{
    Node* newNode = _pool.Alloc();
    newNode->data = data;
    newNode->next = nullptr;                                    // ◀ [문제1-a] 아직 큐 밖인 노드가 "끝 노드"와 똑같이 보이게 됨

    uint64_t tail;
    uint64_t next;
    Node* tnode;

    do
    {
        tail = _tail;
        tnode = toNode(tail);
        Node* tnext = tnode->next;
        LFQ_TEST_POINT(1);

        if (tnext != nullptr)
        {
            uint64_t helpTail = pack(tnext, getCnt(tail) + 1);
            InterlockedCompareExchange64((LONG64 volatile*)&_tail, (LONG64)helpTail, (LONG64)tail);
            continue;
        }

        LFQ_TEST_POINT(2);
        if (InterlockedCompareExchangePointer((PVOID volatile*)&tnode->next, newNode, nullptr) == nullptr)   // ◀ [문제1-b] nullptr이기만 하면 어느 세대의 노드든 링크
        {
            LFQ_TEST_POINT(3);
            next = pack(newNode, getCnt(tail) + 1);
            InterlockedCompareExchange64((LONG64 volatile*)&_tail, (LONG64)next, (LONG64)tail);
            break;
        }

    } while (true);

    InterlockedAdd(&_size, 1);
}

template<typename T>
void OldQueue<T>::enqueueRetryOnTailFail(T data)
{
    Node* newNode = _pool.Alloc();
    newNode->data = data;
    newNode->next = nullptr;

    uint64_t tail;
    uint64_t next;
    Node* tnode;

    do
    {
        tail = _tail;
        tnode = toNode(tail);
        Node* tnext = tnode->next;
        LFQ_TEST_POINT(1);

        if (tnext != nullptr)
        {
            uint64_t helpTail = pack(tnext, getCnt(tail) + 1);
            InterlockedCompareExchange64((LONG64 volatile*)&_tail, (LONG64)helpTail, (LONG64)tail);
            continue;
        }

        LFQ_TEST_POINT(2);
        if (InterlockedCompareExchangePointer((PVOID volatile*)&tnode->next, newNode, nullptr) == nullptr)
        {
            LFQ_TEST_POINT(3);
            next = pack(newNode, getCnt(tail) + 1);
            auto ret = InterlockedCompareExchange64((LONG64 volatile*)&_tail, (LONG64)next, (LONG64)tail);

            if (ret == (LONG64)tail)                            // ◀ [문제4] ① 성공 후 ② 실패하면 루프 처음으로
            {
                break;
            }
        }

    } while (true);

    InterlockedAdd(&_size, 1);
}

template<typename T>
void OldQueue<T>::dequeue(T& data)
{
    if (_size == 0)                                             // ◀ [문제2] 두 스레드가 동시에 통과할 수 있음
    {
        return;
    }
    LFQ_TEST_POINT(5);

    uint64_t head;
    uint64_t tail;
    Node* next;
    Node* hnode;
    do
    {
        head = _head;
        tail = _tail;
        hnode = toNode(head);
        next = hnode->next;

        if (head != _head)
        {
            continue;
        }

        if (next == nullptr)                                    // ◀ [문제2] 꺼낼 게 없는데 영원히 재시도
        {
            continue;
        }

        if (toNode(tail) == hnode)
        {
            uint64_t helpTail = pack(next, getCnt(tail) + 1);
            InterlockedCompareExchange64((LONG64 volatile*)&_tail, (LONG64)helpTail, (LONG64)tail);
            InterlockedIncrement(&helpCrashHit);                // ◀ [문제3] 원본은 여기서 g_crashDump.Crash(); → 정상 경로에서 크래시
            continue;
        }

        T value = next->data;

        uint64_t newHead = pack(next, getCnt(head) + 1);
        if (InterlockedCompareExchange64((LONG64 volatile*)&_head, (LONG64)newHead, (LONG64)head) == (LONG64)head)
        {
            data = value;
            _pool.Free(hnode);
            break;
        }

    } while (true);

    InterlockedAdd(&_size, -1);
}

template<typename T>
int OldQueue<T>::peekForDebug(T* out, int maxCount) const
{
    int count = 0;
    Node* node = toNode(_head)->next;
    while (node != nullptr && count < maxCount)
    {
        out[count++] = node->data;
        node = node->next;
    }
    return count;
}

//------------------------------------------------------------
// 출력 유틸
//------------------------------------------------------------
template<typename Q>
void printQueue(const Q& q, const char* label)
{
    int buf[12];
    int n = q.peekForDebug(buf, 12);
    printf("    %s:", label);
    for (int i = 0; i < n; ++i)
    {
        printf(" %d", buf[i]);
    }
    if (n == 12)
    {
        printf(" ...  ← 끝나지 않음 (사이클)");
    }
    printf("\n");
}

//============================================================
// 재현 1: ①의 ABA → 본인 순서 위반
//   A가 넣는 값: 101 → 102 순서.  B가 넣는 값: 201
//============================================================
template<typename Q>
void repro1(Q& q, const char* name)
{
    printf("\n[재현 1 - %s] ①의 ABA\n", name);

    q.enqueue(1);
    printf("  1) main  : 1 넣음                      큐: D → N1,  tail = (1|N1)\n");
    
    int pa = armPause(ROLE_A, 1);
    HANDLE hA = startThread(ROLE_A, [&q] { q.enqueue(101); q.enqueue(102); });
    waitArrive(pa);
    printf("  2) A     : 101 넣으려고 tail=(1|N1), N1->next=nullptr 를 읽고 멈춤\n");
    
    int v = 0;
    q.enqueue(2);
    q.dequeue(v);
    q.dequeue(v);
    q.flushRetiredForDebug();   // FIXED: 반납 대기 목록을 지금 바로 scan (OLD는 이미 바로 Free함)
    printf("  3) main  : 2 넣고 2개 꺼냄 → D, N1 반납 시도\n");
    printf("             OLD  : 바로 풀로 → 풀 맨 위 = N1\n");
    printf("             FIXED: D는 풀로, N1은 A가 hazard로 보는 중이라 반납 대기에 남음\n");
    
    int pb = armPause(ROLE_B, 2);
    HANDLE hB = startThread(ROLE_B, [&q] {q.enqueue(201); });
    waitArrive(pb);
    printf("  4) B     : 201 넣으려고 Alloc (OLD: N1을 다시 받음 / FIXED: N1이 아닌 노드) → ① 직전에 멈춤\n");

    resumePause(pa);
    waitThread(hA, 3000);
    printf("  5) A     : 깨어나서 101 넣기 재개 → 102 넣기까지 끝냄\n");

    resumePause(pb);
    waitThread(hB, 3000);
    printf("  6) B     : 201 넣기 끝\n");

    printQueue(q, "큐 내용(head부터)");

    int order[3] = { 0 };
    for (int i = 0; i < 3; ++i)
    {
        q.dequeue(order[i]);
    }
    printf("    꺼낸 순서: %d %d %d\n", order[0], order[1], order[2]);

    int pos101 = -1;
    int pos102 = -1;
    for (int i = 0; i < 3; ++i)
    {
        if (order[i] == 101) pos101 = i;
        if (order[i] == 102) pos102 = i;
    }
    if (pos102 < pos101)
    {
        printf("  ▶ 결과: A가 101 → 102 순서로 넣었는데 102가 먼저 나옴 = 본인 순서 위반 재현\n");
    }
    else
    {
        printf("  ▶ 결과: 101 → 102 순서 유지 (정상)\n");
    }

    CloseHandle(hA);
    CloseHandle(hB);
}

//============================================================
// 재현 2: _size == 0 검사 → dequeue 무한 루프
//============================================================
template<typename Q>
void repro2(Q& q, const char* name)
{
    printf("\n[재현 2 - %s] dequeue 개수 검사\n", name);

    q.enqueue(7);
    printf("  1) main  : 7 넣음 (size 1)\n");

    static volatile int cValue = -1;
    cValue = -1;
    int pc = armPause(ROLE_C, 5);
    HANDLE hC = startThread(ROLE_C, [&q] { int v = -1; q.dequeue(v); cValue = v; });
    waitArrive(pc);
    printf("  2) C     : dequeue 시작 → 개수 검사를 통과하고 멈춤\n");

    int mainValue = -1;
    q.dequeue(mainValue);
    printf("  3) main  : dequeue → %s\n", mainValue == -1 ? "꺼낸 것 없음" : "7을 꺼냄");

    resumePause(pc);
    bool finished = waitThread(hC, 2000);
    if (finished)
    {
        printf("  4) C     : 깨어나서 dequeue 끝 → %d\n", cValue);
        printf("  ▶ 결과: 원소 1개를 정확히 한 스레드만 가져감 (정상)\n");
        CloseHandle(hC);
    }
    else
    {
        printf("  4) C     : 깨어났는데 2초가 지나도 dequeue에서 못 빠져나옴\n");
        printf("  ▶ 결과: 무한 루프 재현 (C는 계속 도는 중 → 프로그램 끝에서 같이 종료)\n");
    }
}

//============================================================
// 재현 3: ② 실패 후 처음부터 다시 → 같은 노드 두 번 링크 → 사이클
//============================================================
template<typename Q, typename EnqueueA>
void repro3(Q& q, const char* name, EnqueueA enqueueA)
{
    printf("\n[재현 3 - %s] ① 성공 후 ② 실패\n", name);

    int pa = armPause(ROLE_A, 3);
    HANDLE hA = startThread(ROLE_A, [&q, enqueueA] { enqueueA(q, 101); });
    waitArrive(pa);
    printf("  1) A     : 101을 D 뒤에 링크(① 성공), tail 옮기기(②) 직전에 멈춤    tail = (0|D)\n");

    q.enqueue(1);
    printf("  2) main  : 1 넣기 → D->next가 있으니 tail을 NA로 밀어주고, NA 뒤에 N1 링크  tail = (2|N1)\n");

    resumePause(pa);
    waitThread(hA, 3000);
    printf("  3) A     : 깨어나서 ② 시도 → 기대값 (0|D) ≠ 실제 (2|N1) → 실패\n");

    printQueue(q, "큐 내용(head부터)");

    int buf[12];
    if (q.peekForDebug(buf, 12) == 12)
    {
        printf("  ▶ 결과: NA → N1 → NA → ... 사이클 재현 (A가 이미 큐에 있는 자기 노드를 N1 뒤에 또 링크)\n");
    }
    else
    {
        printf("  ▶ 결과: 101 → 1, 끝 (정상)\n");
    }

    CloseHandle(hA);
}

int wmain()
{
    printf("================ LockFreeQueue 버그 재현 ================\n");

    {
        static OldQueue<int>      oldQ;
        static LockFreeQueue<int> newQ;
        repro1(oldQ, "OLD (12/15 코드)");
        printf("  ※ OLD 마지막 dequeue에서 DEQUEUE_HELP 경로를 %ld번 지나감 → 원본 코드였다면 여기서 Crash()\n", oldQ.helpCrashHit);
        repro1(newQ, "FIXED");
    }

    {
        static OldQueue<int>      oldQ;
        static LockFreeQueue<int> newQ;
        repro3(oldQ, "OLD (12/10 코드)", [](OldQueue<int>& q, int v) { q.enqueueRetryOnTailFail(v); });
        repro3(newQ, "FIXED", [](LockFreeQueue<int>& q, int v) { q.enqueue(v); });
    }

    {
        static OldQueue<int>      oldQ;
        static LockFreeQueue<int> newQ;
        repro2(newQ, "FIXED");
        repro2(oldQ, "OLD (12/15 코드)");     // 무한 루프 스레드가 남으므로 마지막에
    }

    printf("\n================ 끝 ================\n");
    fflush(stdout);
    ExitProcess(0);     // 재현 2-OLD의 무한 루프 스레드까지 같이 종료

    return 0;
}