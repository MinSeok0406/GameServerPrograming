#include <iostream>
#include <time.h>
#include <process.h>
#include <Windows.h>
#include "ObjectFreeList.h"
using namespace std;

#pragma comment(lib, "winmm.lib")

#define CLIENT 10

CrashDump g_crashDump;

enum class LogType
{
    PUSH = 1,
    POP = 2,
    ENQUEUE1 = 3,
    ENQUEUE2 = 4,
    DEQUEUE = 5,
    DEQUEUE_HELP = 6
};

struct StackLog
{
    uint32_t threadId;
    LogType type;
    void* oldTop;
    void* newTop;
    void* oldTopNext;
    void* newTopNext;
};

constexpr uint64_t ce_logSize = 1 << 8;
StackLog g_log[ce_logSize];
int64_t g_logIndex = -1;
long g_stopLog = 0;

void writeLog(LogType type, void* oldTop, void* newTop, void* oldTopNext, void* newTopNext);

template<typename T>
class LockFreeQueue
{
public:
    LockFreeQueue() : _size(0)
    {
        Node* newNode = _pool.Alloc();
        newNode->data = -1;
        newNode->next = nullptr;

        if ((uint64_t)newNode & ~ce_addrMask)
        {
            g_crashDump.Crash();
        }

        _head = (uint64_t)newNode;
        _tail = _head;
    }

    ~LockFreeQueue() {}

    void enqueue(T data);
    void dequeue(T& data);

private:
    struct Node
    {
        T data;
        Node* next;
    };

    static constexpr uint64_t ce_addrMask = 0x00007FFF'FFFFFFFFull;
    static constexpr int ce_cntShift = 47;

    static Node* toNode(uint64_t packed) { return (Node*)(packed & ce_addrMask); }
    static uint64_t getCnt(uint64_t packed) { return packed >> ce_cntShift; }
    static uint64_t pack(Node* node, uint64_t cnt) { return (cnt << ce_cntShift) | (uint64_t)node; }

    uint64_t _head;
    uint64_t _tail;
    ObjectFreeList<Node> _pool;
    long _size;
};

LockFreeQueue<int> g_queue;

HANDLE hEvent;
long cnt = 0;
uint32_t WINAPI threadProc(LPVOID param);

int wmain()
{
    timeBeginPeriod(1);
    srand((uint32_t)time(nullptr));

    hEvent = CreateEvent(NULL, TRUE, FALSE, NULL);

    HANDLE hThread[CLIENT];

    for (auto i = 0; i < CLIENT; ++i)
    {
        hThread[i] = (HANDLE)_beginthreadex(NULL, 0, threadProc, NULL, 0, NULL);
    }

    Sleep(1000);

    SetEvent(hEvent);

    WaitForMultipleObjects(CLIENT, hThread, TRUE, INFINITE);

    for (auto i = 0; i < CLIENT; ++i)
    {
        CloseHandle(hThread[i]);
    }

    return 0;
}

template<typename T>
void LockFreeQueue<T>::enqueue(T data)
{
    Node* newNode = _pool.Alloc();
    newNode->data = data;
    newNode->next = nullptr;

    uint64_t tail;
    uint64_t next;
    Node* tnode;
    int linkCount = 0;

    do
    {
        tail = _tail;
        tnode = toNode(tail);
        next = pack(newNode, getCnt(tail) + 1);
        if (tnode->next == nullptr)
        {
            if (InterlockedCompareExchangePointer((PVOID* volatile)&tnode->next, newNode, nullptr) == nullptr)
            {
                ++linkCount;
                writeLog(LogType::ENQUEUE1, (void*)tail, newNode, tnode, (void*)(uint64_t)linkCount);

                if (linkCount >= 2)
                {
                    InterlockedExchange(&g_stopLog, 1);
                    g_crashDump.Crash();
                }

                auto ret = InterlockedCompareExchange64((LONG64* volatile)&_tail, (LONG64)next, (LONG64)tail);
                writeLog(LogType::ENQUEUE2, (void*)tail, (void*)next, newNode, (void*)ret);

                if (ret == tail)
                {
                    break;
                }
            }
        }

    } while (true);

    InterlockedAdd(&_size, 1);
}

template<typename T>
void LockFreeQueue<T>::dequeue(T& data)
{
    if (_size == 0)
    {
        return;
    }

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

        if (next == nullptr)
        {
            continue;
        }

        // head가 tail을 앞지르지 않도록 tail부터 밀어주는 코드
        if (toNode(tail) == hnode)
        {
            uint64_t helpTail = pack(next, getCnt(tail) + 1);
            uint64_t ret = (uint64_t)InterlockedCompareExchange64((LONG64 volatile*)&_tail, (LONG64)helpTail, (LONG64)tail);
            writeLog(LogType::DEQUEUE_HELP, (void*)tail, (void*)helpTail, hnode, (void*)ret);
            continue;
        }

        T value = next->data;

        uint64_t newHead = pack(next, getCnt(head) + 1);
        if (InterlockedCompareExchange64((LONG64 volatile*)&_head, (LONG64)newHead, (LONG64)head) == (LONG64)head)
        {
            writeLog(LogType::DEQUEUE, (void*)head, (void*)newHead, hnode, next);
            data = value;
            _pool.Free(hnode);
            break;
        }

    } while (true);

    InterlockedAdd(&_size, -1);
}

void writeLog(LogType type, void* oldTop, void* newTop, void* oldTopNext, void* newTopNext)
{
    if (g_stopLog)
    {
        return;
    }

    int64_t cnt = InterlockedIncrement64(&g_logIndex);
    StackLog& log = g_log[cnt & (ce_logSize - 1)];
    log.threadId = GetCurrentThreadId();
    log.type = type;
    log.oldTop = oldTop;
    log.newTop = newTop;
    log.oldTopNext = oldTopNext;
    log.newTopNext = newTopNext;
}

uint32_t __stdcall threadProc(LPVOID param)
{
    WaitForSingleObject(hEvent, INFINITE);

    int data = InterlockedAdd(&cnt, 1);

    while (true)
    {
        for (auto i = 0; i < CLIENT; ++i)
        {
            g_queue.enqueue(data);
        }

        for (auto i = 0; i < CLIENT; ++i)
        {
            g_queue.dequeue(data);
        }
    }

    return 0;
}
