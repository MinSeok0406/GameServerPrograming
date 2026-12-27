#pragma once
#include <Windows.h>
#include <cstdint>
#include <type_traits>
#include "ObjectFreeList.h"

//------------------------------------------------------------
// LockFreeQueue (서버용)
//  Michael-Scott 큐 + head/tail 태그 + Hazard Pointer
//
//  불변식
//   1. ①(링크)이 커밋 지점. 성공하면 ②의 결과와 상관없이 끝낸다.
//   2. tail은 마지막 노드거나 한 칸 뒤처져 있다. 발견한 스레드가 밀어준다.
//   3. head는 tail을 앞지르지 않는다.
//   4. 누군가 보고 있는 노드는 재사용되지 않는다. (공개 → 재확인)
//   5. 원소 수는 예약한다. dequeue는 먼저 깎고, enqueue는 링크 후 올린다.
//
//  세션마다 큐를 하나씩 두는 용도(sendQ)를 위해
//  노드 풀, hazard 목록, 반납 대기 목록은 같은 T의 모든 큐가 공유한다.
//  → 큐 하나의 크기는 head/tail/size 세 줄(192바이트)뿐이다.
//
//  사용 조건: x64 Windows, T는 trivially copyable, 동시에 살아 있는 스레드 64개 이하
//------------------------------------------------------------

constexpr int LFQ_MAX_THREAD = 64;

// 스레드마다 0 ~ LFQ_MAX_THREAD-1 번호 하나 (스레드가 끝나면 반납)
inline volatile long* lfqSlotTable()
{
    static volatile long used[LFQ_MAX_THREAD] = { 0 };
    return used;
}

inline int lfqThreadIndex()
{
    struct Holder
    {
        int index = -1;
        ~Holder()
        {
            if (index >= 0)
            {
                InterlockedExchange(&lfqSlotTable()[index], 0);
            }
        }
    };
    thread_local Holder holder;

    if (holder.index < 0)
    {
        for (int i = 0; i < LFQ_MAX_THREAD; ++i)
        {
            if (InterlockedCompareExchange(&lfqSlotTable()[i], 1, 0) == 0)
            {
                holder.index = i;
                break;
            }
        }

        if (holder.index < 0)
        {
            __debugbreak();     // 동시에 살아 있는 스레드가 LFQ_MAX_THREAD를 넘음
        }
    }

    return holder.index;
}

#pragma warning(push)
#pragma warning(disable: 4324)

template<typename T>
class LockFreeQueue
{
    static_assert(std::is_trivially_copyable<T>::value, "LockFreeQueue<T>: T must be trivially copyable");

public:
    LockFreeQueue();
    ~LockFreeQueue();   // 큐를 쓰는 스레드가 더 없을 때만 호출. 남은 원소는 호출 전에 꺼내서 정리할 것

    LockFreeQueue(const LockFreeQueue&) = delete;
    LockFreeQueue& operator=(const LockFreeQueue&) = delete;

    void enqueue(T data);
    bool dequeue(T& data);      // 비어 있으면 false

    long size() const { return _size; }     // 대략값

private:
    struct Node
    {
        T     data;
        Node* next;
    };

    static constexpr int HP_PER_THREAD = 2;
    static constexpr int RETIRE_CAPACITY = LFQ_MAX_THREAD * HP_PER_THREAD * 2;

    struct alignas(64) HazardRecord
    {
        void* volatile hp[HP_PER_THREAD];
    };

    struct RetireList
    {
        Node* nodes[RETIRE_CAPACITY];
        int   count = 0;

        ~RetireList();          // 스레드가 끝날 때 남은 노드 정리
    };

    static constexpr uint64_t ce_addrMask = 0x00007FFF'FFFFFFFFull;
    static constexpr int      ce_cntShift = 47;

    static Node* toNode(uint64_t packed) { return (Node*)(packed & ce_addrMask); }
    static uint64_t getCnt(uint64_t packed) { return packed >> ce_cntShift; }
    static uint64_t pack(Node* node, uint64_t cnt) { return (cnt << ce_cntShift) | (uint64_t)node; }

    // 같은 T의 모든 큐가 공유
    static TlsObjectFreeList<Node>& pool() { static TlsObjectFreeList<Node> p; return p; }
    static HazardRecord* hazards() { static HazardRecord h[LFQ_MAX_THREAD] = {}; return h; }
    static RetireList& retired() { thread_local RetireList list; return list; }

    // 공개는 full fence (x64 store-load 재배치 때문에, 공개가 재확인보다 늦게 보이면 안 됨)
    static void protect(int me, int slot, Node* node) { InterlockedExchangePointer((PVOID volatile*)&hazards()[me].hp[slot], node); }
    static void release(int me, int slot) { hazards()[me].hp[slot] = nullptr; }

    static void retire(Node* node);
    static void scan(RetireList& list);

    alignas(64) volatile uint64_t _head;
    alignas(64) volatile uint64_t _tail;
    alignas(64) volatile long     _size;
};

#pragma warning(pop)

template<typename T>
LockFreeQueue<T>::LockFreeQueue()
{
    Node* dummy = pool().Alloc();
    dummy->next = nullptr;

    _head = pack(dummy, 0);
    _tail = pack(dummy, 0);
    _size = 0;
}

template<typename T>
LockFreeQueue<T>::~LockFreeQueue()
{
    // 남은 노드(더미 포함)를 풀에 반납. 아무도 이 큐를 쓰지 않으니 hazard 검사가 필요 없다
    Node* node = toNode(_head);
    while (node != nullptr)
    {
        Node* next = node->next;
        pool().Free(node);
        node = next;
    }
}

template<typename T>
void LockFreeQueue<T>::enqueue(T data)
{
    Node* newNode = pool().Alloc();
    newNode->data = data;
    newNode->next = nullptr;

    const int me = lfqThreadIndex();

    while (true)
    {
        uint64_t tail = _tail;
        Node* tnode = toNode(tail);

        protect(me, 0, tnode);
        if (tail != _tail)
        {
            continue;
        }

        Node* tnext = tnode->next;

        // 남이 링크만 하고 tail은 못 옮긴 상태 → 밀어주고 처음부터
        if (tnext != nullptr)
        {
            InterlockedCompareExchange64((LONG64 volatile*)&_tail, (LONG64)pack(tnext, getCnt(tail) + 1), (LONG64)tail);
            continue;
        }

        // ① 링크 (커밋)
        if (InterlockedCompareExchangePointer((PVOID volatile*)&tnode->next, newNode, nullptr) == nullptr)
        {
            // ② tail 이동: 한 번만. 실패해도 다른 스레드가 밀어준다
            InterlockedCompareExchange64((LONG64 volatile*)&_tail, (LONG64)pack(newNode, getCnt(tail) + 1), (LONG64)tail);
            break;
        }
    }

    release(me, 0);
    InterlockedIncrement(&_size);
}

template<typename T>
bool LockFreeQueue<T>::dequeue(T& data)
{
    if (InterlockedDecrement(&_size) < 0)
    {
        InterlockedIncrement(&_size);
        return false;
    }

    const int me = lfqThreadIndex();

    while (true)
    {
        uint64_t head = _head;
        Node* hnode = toNode(head);

        protect(me, 0, hnode);
        if (head != _head)
        {
            continue;
        }

        uint64_t tail = _tail;
        Node* next = hnode->next;

        protect(me, 1, next);
        if (head != _head)
        {
            continue;
        }

        // 예약했으므로 빈 큐가 아님 → 링크가 아직 안 보인 것
        if (next == nullptr)
        {
            continue;
        }

        // head가 tail을 앞지르지 않도록 tail부터 밀어준다
        if (toNode(tail) == hnode)
        {
            InterlockedCompareExchange64((LONG64 volatile*)&_tail, (LONG64)pack(next, getCnt(tail) + 1), (LONG64)tail);
            continue;
        }

        T value = next->data;

        if (InterlockedCompareExchange64((LONG64 volatile*)&_head, (LONG64)pack(next, getCnt(head) + 1), (LONG64)head) == (LONG64)head)
        {
            release(me, 0);
            release(me, 1);
            data = value;
            retire(hnode);
            return true;
        }
    }
}

template<typename T>
void LockFreeQueue<T>::retire(Node* node)
{
    RetireList& list = retired();
    list.nodes[list.count++] = node;

    if (list.count >= RETIRE_CAPACITY)
    {
        scan(list);
    }
}

template<typename T>
void LockFreeQueue<T>::scan(RetireList& list)
{
    void* protectedNodes[LFQ_MAX_THREAD * HP_PER_THREAD];
    int   protectedCount = 0;

    HazardRecord* records = hazards();
    for (int i = 0; i < LFQ_MAX_THREAD; ++i)
    {
        for (int s = 0; s < HP_PER_THREAD; ++s)
        {
            void* p = records[i].hp[s];
            if (p != nullptr)
            {
                protectedNodes[protectedCount++] = p;
            }
        }
    }

    int keep = 0;
    for (int k = 0; k < list.count; ++k)
    {
        Node* node = list.nodes[k];
        bool  inUse = false;
        for (int h = 0; h < protectedCount; ++h)
        {
            if (protectedNodes[h] == node)
            {
                inUse = true;
                break;
            }
        }

        if (inUse)
        {
            list.nodes[keep++] = node;
        }
        else
        {
            pool().Free(node);
        }
    }
    list.count = keep;
}

template<typename T>
LockFreeQueue<T>::RetireList::~RetireList()
{
    // 스레드 종료 시: 다른 스레드의 보호는 연산 한 번 동안만 유지되므로 잠깐 기다리면 풀린다
    for (int attempt = 0; count > 0 && attempt < 1000; ++attempt)
    {
        scan(*this);
        if (count > 0)
        {
            Sleep(0);
        }
    }
    // 그래도 남으면(연산 도중 멈춘 스레드가 있을 때) 그 노드들은 반납하지 않는다
}