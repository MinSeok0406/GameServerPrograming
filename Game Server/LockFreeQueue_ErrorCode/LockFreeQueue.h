#pragma once
#include <Windows.h>
#include <cstdint>
#include <type_traits>
#include "ObjectFreeList.h"
#include "QueueLog.h"

//------------------------------------------------------------
// Lock-Free Queue (Michael-Scott 큐 + Hazard Pointer)
//
//  _head, _tail : (17비트 카운터 << 47) | 47비트 주소
//  Node::next   : 평범한 포인터 (nullptr = 마지막 노드)
//
//  ①의 ABA는 "내가 보고 있는 노드가 그 사이 풀로 돌아가서 다른 스레드에게 재할당되는 것"이 원인이었다.
//  Hazard Pointer는 그 재할당 자체를 막는다.
//
//   - 노드를 쓰기 전에 "나 이 노드 보고 있다"를 공개한다 (hazard pointer 등록)
//   - dequeue로 빠진 노드는 바로 풀에 반납하지 않고 내 반납 대기 목록에 넣는다 (retire)
//   - 대기 목록이 차면, 모든 스레드의 hazard pointer를 확인해서
//     아무도 보고 있지 않은 노드만 풀에 반납한다 (scan)
//
//  → 누군가 보고 있는 노드는 절대 재할당되지 않으므로,
//    "같은 주소의 다른 세대 노드"라는 상황 자체가 생기지 않는다.
//------------------------------------------------------------

//------------------------------------------------------------
// 테스트 포인트 (평소에는 아무 코드도 생성되지 않음)
//   1: enqueue - tail 보호 + next 읽기 직후        (오래된 스냅샷 → 예전 ①의 ABA 구간)
//   2: enqueue - ① 직전
//   3: enqueue - ①과 ② 사이                       (tail이 뒤처지는 구간 → helping)
//   4: dequeue - CAS 직전
//   5: dequeue - 개수 예약 직후
//------------------------------------------------------------
#ifndef LFQ_TEST_POINT
#define LFQ_TEST_POINT(id) ((void)0)
#endif

//------------------------------------------------------------
// 스레드 슬롯: 스레드마다 0 ~ HP_MAX_THREAD-1 번호를 하나씩 받는다 (모든 큐가 공유)
// 스레드가 끝나면 thread_local 소멸자가 번호를 반납 → 다른 스레드가 재사용
//------------------------------------------------------------
constexpr int HP_MAX_THREAD = 64;
constexpr int HP_PER_THREAD = 2;

inline long* hpSlotTable()
{
    static long used[HP_MAX_THREAD] = { 0 };
    return used;
}

inline int hpThreadIndex()
{
    struct Holder
    {
        int index = -1;
        ~Holder()
        {
            if (index >= 0)
            {
                InterlockedExchange(&hpSlotTable()[index], 0);
            }
        }
    };
    thread_local Holder holder;

    if (holder.index < 0)
    {
        for (int i = 0; i < HP_MAX_THREAD; ++i)
        {
            if (InterlockedCompareExchange(&hpSlotTable()[i], 1, 0) == 0)
            {
                holder.index = i;
                break;
            }
        }

        if (holder.index < 0)
        {
            DebugBreak();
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
    static constexpr int RETIRE_CAPACITY = HP_MAX_THREAD * HP_PER_THREAD * 2;

    LockFreeQueue();
    ~LockFreeQueue();

    LockFreeQueue(const LockFreeQueue&) = delete;
    LockFreeQueue& operator=(const LockFreeQueue&) = delete;

    bool enqueue(T data);
    bool dequeue(T& data);

    long size() const { return _size; }

    bool isEmptyForDebug() const;
    int64_t getPoolCreateCount() const { return _pool.getCreateCount(); }
    int peekForDebug(T* out, int maxCount) const;
    bool flushRetiredForDebug();

private:
    struct Node
    {
        T       data;
        Node*   next;
    };

    struct alignas(64) HazardRecord
    {
        void* volatile hp[HP_PER_THREAD];
    };

    struct RetireList
    {
        Node* nodes[RETIRE_CAPACITY];
        int count;
    };

    static constexpr uint64_t   ce_addrMask = 0x00007FFF'FFFFFFFFull;
    static constexpr int        ce_cntShift = 47;

    static Node*    toNode(uint64_t packed)             { return (Node*)(packed & ce_addrMask); }
    static uint64_t getCnt(uint64_t packed)             { return packed >> ce_cntShift; }
    static uint64_t pack(Node* node, uint64_t cnt)      { return (cnt << ce_cntShift) | (uint64_t)node; }

    // 등록은 반드시 full fence (InterlockedExchange)
    // → "등록"이 "다시 확인하는 읽기"보다 늦게 보이면 scan이 내 보호를 놓칠 수 있다 (x64의 store-load 재배치)
    void protect(int me, int slot, Node* node)  { InterlockedExchangePointer((PVOID volatile*)&_hazard[me].hp[slot], node); }
    void release(int me, int slot)              { _hazard[me].hp[slot] = nullptr; }

    bool retire(int me, Node* node);
    bool scan(RetireList& list);

    alignas(64) uint64_t _head;
    alignas(64) uint64_t _tail;
    alignas(64) long _size;

    HazardRecord _hazard[HP_MAX_THREAD];
    RetireList* _retired;

    ObjectFreeList<Node> _pool;
};

#pragma warning(pop)

template<typename T>
LockFreeQueue<T>::LockFreeQueue()
{
    for (int i = 0; i < HP_MAX_THREAD; ++i)
    {
        for (int s = 0; s < HP_PER_THREAD; ++s)
        {
            _hazard[i].hp[s] = nullptr;
        }
    }

    _retired = new RetireList[HP_MAX_THREAD];
    for (int i = 0; i < HP_MAX_THREAD; ++i)
    {
        _retired[i].count = 0;
    }

    Node* dummy = _pool.Alloc();
    dummy->next = nullptr;

    _head = pack(dummy, 0);
    _tail = pack(dummy, 0);
    _size = 0;
}

template<typename T>
LockFreeQueue<T>::~LockFreeQueue()
{
    for (int i = 0; i < HP_MAX_THREAD; ++i)
    {
        for (int k = 0; k < _retired[i].count; ++k)
        {
            _pool.Free(_retired[i].nodes[k]);
        }
    }
    delete[] _retired;

    Node* node = toNode(_head);
    while (node != nullptr)
    {
        Node* next = node->next;
        _pool.Free(node);
        node = next;
    }
}

template<typename T>
bool LockFreeQueue<T>::enqueue(T data)
{
    Node* newNode = _pool.Alloc();
    newNode->data = data;
    newNode->next = nullptr;

    const int me = hpThreadIndex();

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
        LFQ_TEST_POINT(1);

        if (tnext != nullptr)
        {
            uint64_t helpTail = pack(tnext, getCnt(tail) + 1);
            uint64_t ret = (uint64_t)InterlockedCompareExchange64((LONG64 volatile*)&_tail, (LONG64)helpTail, (LONG64)tail);
            writeLog(_size, LogType::ENQUEUE_HELP, (void*)tail, (void*)helpTail, tnode, (void*)ret);
            continue;
        }

        LFQ_TEST_POINT(2);

        // ① 링크
        // tnode는 보호 중이라 재할당될 수 없다. 즉 tnode는 "내가 본 그 세대"의 노드다.
        //  - 아직 마지막 노드면 next == nullptr → 성공
        //  - 그 사이 뒤에 누가 붙었거나 dequeue로 빠졌으면 next != nullptr → 실패
        //    (dequeue로 빠지는 노드는 항상 next가 있는 노드이고, 재할당 전에는 nullptr로 돌아가지 않음)
        if (InterlockedCompareExchangePointer((PVOID volatile*)&tnode->next, newNode, nullptr) == nullptr)
        {
            writeLog(_size, LogType::ENQUEUE1, (void*)tail, newNode, tnode, nullptr);
            LFQ_TEST_POINT(3);

            // ② tail 이동: 한 번만 시도. 실패해도 누군가 이미 밀어줬거나 다음 스레드가 밀어준다
            uint64_t newTail = pack(newNode, getCnt(tail) + 1);
            uint64_t ret = (uint64_t)InterlockedCompareExchange64((LONG64 volatile*)&_tail, (LONG64)newTail, (LONG64)tail);
            writeLog(_size, LogType::ENQUEUE2, (void*)tail, (void*)newTail, newNode, (void*)ret);
            break;
        }
    }

    release(me, 0);

    // 링크한 "뒤에" 증가 → dequeue가 예약에 성공하면 꺼낼 노드가 반드시 연결돼 있다
    InterlockedIncrement(&_size);

    return true;
}

template<typename T>
bool LockFreeQueue<T>::dequeue(T& data)
{
    // 꺼낼 개수부터 예약 (_size == 0 검사는 두 스레드가 동시에 통과할 수 있음)
    if (InterlockedDecrement(&_size) < 0)
    {
        InterlockedIncrement(&_size);
        return false;
    }
    LFQ_TEST_POINT(5);

    const int me = hpThreadIndex();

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

        if (next == nullptr)
        {
            continue;
        }

        if (toNode(tail) == hnode)
        {
            uint64_t helpTail = pack(next, getCnt(tail) + 1);
            uint64_t ret = (uint64_t)InterlockedCompareExchange64((LONG64 volatile*)&_tail, (LONG64)helpTail, (LONG64)tail);
            writeLog(_size, LogType::DEQUEUE_HELP, (void*)tail, (void*)helpTail, hnode, (void*)ret);
            continue;
        }

        T value = next->data;
        LFQ_TEST_POINT(4);

        uint64_t newHead = pack(next, getCnt(head) + 1);
        if (InterlockedCompareExchange64((LONG64 volatile*)&_head, (LONG64)newHead, (LONG64)head) == (LONG64)head)
        {
            writeLog(_size, LogType::DEQUEUE, (void*)head, (void*)newHead, hnode, next);
            release(me, 0);
            release(me, 1);
            data = value;
            retire(me, hnode);
            return true;
        }
    }


    return true;
}

template<typename T>
bool LockFreeQueue<T>::retire(int me, Node* node)
{
    RetireList& list = _retired[me];
    list.nodes[list.count++] = node;

    if (list.count >= RETIRE_CAPACITY)
    {
        scan(list);
    }

    return true;
}

template<typename T>
bool LockFreeQueue<T>::scan(RetireList& list)
{
    // 1) 지금 모든 스레드가 보고 있는 노드 수집
    void* hazards[HP_MAX_THREAD * HP_PER_THREAD];
    int hazardCount = 0;
    for (int i = 0; i < HP_MAX_THREAD; ++i)
    {
        for (int s = 0; s < HP_PER_THREAD; ++s)
        {
            void* p = _hazard[i].hp[s];
            if (p != nullptr)
            {
                hazards[hazardCount++] = p;
            }
        }
    }

    // 2) 아무도 안 보는 노드만 풀에 반납, 보고 있는 노드는 다음 scan까지 보관
    int keep = 0;
    for (int k = 0; k < list.count; ++k)
    {
        Node* node = list.nodes[k];
        bool hazardous = false;
        for (int h = 0; h < hazardCount; ++h)
        {
            if (hazards[h] == node)
            {
                hazardous = true;
                break;
            }
        }

        if (hazardous)
        {
            list.nodes[keep++] = node;
        }
        else
        {
            _pool.Free(node);
        }
    }
    list.count = keep;

    return true;
}

template<typename T>
bool LockFreeQueue<T>::flushRetiredForDebug()
{
    scan(_retired[hpThreadIndex()]);

    return true;
}

template<typename T>
bool LockFreeQueue<T>::isEmptyForDebug() const
{
    Node* hnode = toNode(_head);
    return _size == 0 && hnode == toNode(_tail) && hnode->next == nullptr;
}

template<typename T>
int LockFreeQueue<T>::peekForDebug(T* out, int maxCount) const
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