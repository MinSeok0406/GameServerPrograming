//#include <iostream>
//#include <time.h>
//#include <process.h>
//#include <Windows.h>
//#include "CrashDump.h"
//#include "ObjectFreeList.h"
//using namespace std;
//
//#pragma comment(lib, "winmm.lib")
//
//#define CLIENT 10
//
//CrashDump g_crashDump;
//
//enum class LogType
//{
//    PUSH = 1,
//    POP = 2
//};
//
//struct StackLog
//{
//    uint32_t threadId;
//    LogType type;
//    void* oldBeforeTop;
//    void* oldAfterTop;
//    void* newTop;
//};
//
//constexpr uint64_t ce_logSize = 1 << 8;
//StackLog g_logAfter[ce_logSize];
//int64_t g_logAfterIndex = -1;
//long g_stopLog = 0;
//
//void writeLogAfter(LogType type, void* oldBeforeTop, void* oldAfterTop, void* newTop);
//
//template<typename T>
//class LockFreeStack
//{
//public:
//    LockFreeStack() : _top(0)
//    {
//
//    }
//
//    ~LockFreeStack() {}
//
//    void push(T data);
//    void pop(T& data);
//
//private:
//    struct Node
//    {
//        T data;
//        Node* next;
//    };
//
//    static constexpr uint64_t ce_addrMask = 0x00007FFF'FFFFFFFFull;
//    static constexpr int ce_cntShift = 47;
//
//    static Node* toNode(uint64_t packed) { return (Node*)(packed & ce_addrMask); }
//    static uint64_t getCnt(uint64_t packed) { return packed >> ce_cntShift; }
//    static uint64_t pack(Node* node, uint64_t cnt) { return (cnt << ce_cntShift) | (uint64_t)node; }
//
//    uint64_t _top;
//    ObjectFreeList<Node> _pool;
//};
//
//LockFreeStack<int> g_stack;
//
////------------------------------
//
//HANDLE hEvent;
//long cnt = 0;
//uint32_t WINAPI threadProc(LPVOID param);
//
//int wmain()
//{
//    timeBeginPeriod(1);
//    srand((uint32_t)time(nullptr));
//
///*    for (auto i = 0; i < CLIENT * 10000; ++i)
//    {
//        g_stack.push(rand() % 100);
//    }*/
//
//    hEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
//
//    HANDLE hThread[CLIENT];
//
//    for (auto i = 0; i < CLIENT; ++i)
//    {
//        hThread[i] = (HANDLE)_beginthreadex(NULL, 0, threadProc, NULL, 0, NULL);
//    }
//
//    Sleep(10);
//
//    SetEvent(hEvent);
//
//    WaitForMultipleObjects(CLIENT, hThread, TRUE, INFINITE);
//
//    for (auto i = 0; i < CLIENT; ++i)
//    {
//        CloseHandle(hThread[i]);
//    }
//
//    return 0;
//}
//
//template<typename T>
//void LockFreeStack<T>::push(T data)
//{
//    Node* newNode = _pool.Alloc();
//    newNode->data = data;
//
//    if ((uint64_t)newNode & ~ce_addrMask)
//    {
//        g_crashDump.Crash();
//    }
//    
//    uint64_t oldTop;
//    uint64_t newTop;
//    do
//    {
//        oldTop = _top;
//        newNode->next = toNode(oldTop);
//        newTop = pack(newNode, getCnt(oldTop) + 1);
//        if (InterlockedCompareExchange64((LONG64 volatile*)&_top, (LONG64)newTop, (LONG64)oldTop) == (LONG64)oldTop)
//        {
//            //writeLogAfter(LogType::PUSH, &oldTop, &_top, &newTop);
//            break;
//        }
//
//    } while (true);
//}
//
//template<typename T>
//void LockFreeStack<T>::pop(T& data)
//{
//    uint64_t oldTop;
//    uint64_t newTop;
//    Node* top;
//    do
//    {
//        oldTop = _top;
//        top = toNode(oldTop);
//        if (top == nullptr)
//        {
//            g_crashDump.Crash();
//        }
//
//        newTop = pack(top->next, getCnt(oldTop) + 1);
//        if (InterlockedCompareExchange64((LONG64 volatile*)&_top, (LONG64)newTop, (LONG64)oldTop) == (LONG64)oldTop)
//        {
//            //writeLogAfter(LogType::POP, &oldTop, &_top, &newTop);
//
//            data = top->data;
//            _pool.Free(top);
//            break;
//        }
//
//    } while (true);
//}
//
//void writeLogAfter(LogType type, void* oldBeforeTop, void* oldAfterTop, void* newTop)
//{
//    if (g_stopLog)
//    {
//        return;
//    }
//
//    int64_t cnt = InterlockedIncrement64(&g_logAfterIndex);
//    StackLog& log = g_logAfter[cnt & (ce_logSize - 1)];
//    log.threadId = GetCurrentThreadId();
//    log.type = type;
//    log.oldBeforeTop = oldBeforeTop;
//    log.oldAfterTop = oldAfterTop;
//    log.newTop = newTop;
//}
//
///*uint32_t __stdcall threadProc(LPVOID param)
//{
//    WaitForSingleObject(hEvent, INFINITE);
//
//    int data = InterlockedAdd(&cnt, 1);
//
//    while (true)
//    {
//        for (auto i = 0; i < CLIENT * 1000; ++i)
//        {
//            g_stack.pop(data);
//        }
//    }
//
//    return 0;
//}*/
//
//uint32_t __stdcall threadProc(LPVOID param)
//{
//    WaitForSingleObject(hEvent, INFINITE);
//
//    int data = InterlockedAdd(&cnt, 1);
//
//    while (true)
//    {
//        for (auto i = 0; i < CLIENT; ++i)
//        {
//            g_stack.push(data);
//        }
//
//        for (auto i = 0; i < CLIENT; ++i)
//        {
//            g_stack.pop(data);
//        }
//    }
//
//    return 0;
//}
