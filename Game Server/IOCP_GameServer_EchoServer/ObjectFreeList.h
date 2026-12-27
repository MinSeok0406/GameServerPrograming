#pragma once
#include <Windows.h>
#include <cstdint>
#include <cstddef>
#include <new>
#include "CrashDump.h"

// 가비지 컬렉터 만들기 -> 오랫동안 사용되지 않는 메모리 삭제
// 노드가 메모리 침법을 했을 시 파악할 수 있는 코드 작성

extern CrashDump g_crashDump;

enum class OBJECTSIZE
{
    B8 =        8,
    B16 =       16,
    B32 =       32,
    B64 =       64,
    B128 =      128,
    B256 =      256,
    B512 =      512,
    KB1 =       1024,
    KB2 =       2 * 1024,
    KB4 =       4 * 1024,
    KB8 =       8 * 1024,
    KB16 =      16 * 1024,
    KB32 =      32 * 1024,
    KB64 =      64 * 1024,
    KB128 =     128 * 1024,
    KB256 =     256 * 1024,
    KB512 =     512 * 1024,
    MB1 =       1024 * 1024
};

uint64_t getObjectSize(unsigned __int64 objectsize);

//------------------------------------------------------------
// Lock-Free ObjectFreeList
//  - 프리리스트(_head)는 침습성 락프리 스택
//  - _head = (17비트 카운터 << 47) | 47비트 주소  → ABA 방지
//  - 실행 중에는 메모리를 절대 OS/힙에 돌려주지 않음
//    → 다른 스레드가 가져간 노드의 next를 읽어도 안전
//------------------------------------------------------------
template<typename T, int N = 100>
class TlsObjectFreeList
{
public:
    TlsObjectFreeList() : TlsObjectFreeList(0, false) { }

    // objectCount : 미리 만들어 둘 노드 수. 블록 단위로 만들므로 N의 배수로 올림한다.
    TlsObjectFreeList(uint32_t objectCount, bool isPlacementNew);
    virtual ~TlsObjectFreeList();

    T* Alloc();
    bool Free(T* object);

    int64_t getCreateCount() const { return _countBlock * N; }

private:
    TlsObjectFreeList(const TlsObjectFreeList& obj) = delete;
    TlsObjectFreeList& operator=(const TlsObjectFreeList& rhs) = delete;
    TlsObjectFreeList(TlsObjectFreeList&& obj) = delete;
    TlsObjectFreeList& operator=(TlsObjectFreeList&& rhs) = delete;

    struct Node
    {
        uint64_t    cookie_front;
        T           data;
        uint64_t    cookie_end;
        Node*       next;         // 프리리스트 링크 (침투형)
        long        isUse;         // 1: 사용 중, 0: 풀에 있음
    };

    struct MemoryBlock
    {
        MemoryBlock*    nextAll;
        Node            nodes[N];
    };

    struct NodeList
    {
        Node* head = nullptr;
        Node* tail = nullptr;
        int count = 0;

        void push(Node* node)
        {
            node->next = head;
            head = node;
            if (count == 0)
            {
                tail = node;
            }
            ++count;
        }

        Node* pop()
        {
            Node* node = head;
            head = node->next;
            --count;
            return node;
        }
    };

    struct alignas(64) LocalPool
    {
        NodeList    active;             // 지금 노드를 넣고 빼는 리스트 (0 ~ N개)
        NodeList    spare;              // 예비 리스트 (0개 또는 정확히 N개)
        LocalPool*  nextAll = nullptr;  // 만들어진 모든 LocalPool 목록 (소멸자에서 사용)
    };

    static constexpr uint64_t   ce_addrMask = 0x00007FFF'FFFFFFFFull;
    static constexpr int        ce_cntShift = 47;

    static Node*    toNode(uint64_t packed)         { return (Node*)(packed & ce_addrMask); }
    static uint64_t getCnt(uint64_t packed)         { return packed >> ce_cntShift; }
    static uint64_t pack(Node* node, uint64_t cnt)  { return (cnt << ce_cntShift) | (uint64_t)node; }

    // 메모리 블록 1개를 할당해서 노드 N개를 리스트에 담는다
    bool        createBlock(NodeList& list);

    // 지금 스레드의 LocalPool 찾기 (처음 온 스레드면 만들어서 등록)
    LocalPool*  getLocal();

    // 메인과 노드 N개를 CAS 1번으로 주고받기
    bool        mainPush(const NodeList& list);
    bool        mainPop(NodeList& list);            // 비었으면 false

    unsigned long       _tlsIndex;
    uint64_t            _cookieValue;
    bool                _isplacementNew;

    // 모든 스레드가 CAS하는 변수 → 캐시라인 단독 사용
    alignas(64) uint64_t        _head;
    alignas(64) LocalPool*      _allLocals; // 만들어진 모든 LocalPool
    alignas(64) MemoryBlock*    _allBlocks; // 만들어진 모든 메모리 블록
    int64_t                     _countBlock; // 메모리 블록 수
};

template<typename T, int N>
TlsObjectFreeList<T, N>::TlsObjectFreeList(uint32_t objectCount, bool isPlacementNew)
    : _tlsIndex(TLS_OUT_OF_INDEXES), _cookieValue((uint64_t)this), _isplacementNew(isPlacementNew),
    _head(0), _allLocals(nullptr), _allBlocks(nullptr), _countBlock(0)
{
    _tlsIndex = TlsAlloc();
    if (_tlsIndex == TLS_OUT_OF_INDEXES)
    {
        g_crashDump.Crash();
    }

    // 블록 단위로 미리 만들어서 메인에 넣는다.
    const uint32_t blockCount = (uint32_t)(((uint64_t)objectCount + N - 1) / N);
    for (uint32_t i = 0; i < blockCount; ++i)
    {
        NodeList list;
        createBlock(list);
        mainPush(list);
    }
}

template<typename T, int N>
TlsObjectFreeList<T, N>::~TlsObjectFreeList()
{
    int64_t leakCount = 0;

    MemoryBlock* block = _allBlocks;
    while (block != nullptr)
    {
        MemoryBlock* nextBlock = block->nextAll;

        int64_t useCount = 0;
        for (auto i = 0; i < N; ++i)
        {
            if (block->nodes[i].isUse != 0)
            {
                ++useCount;
            }
            else if (_isplacementNew == false)
            {
                block->nodes[i].data.~T();
            }
        }

        // 아직 사용 중인 노드가 있는 블록은 해제하지 않는다.
        if (useCount == 0)
        {
            ::operator delete(block);
        }

        leakCount += useCount;
        block = nextBlock;
    }

    LocalPool* local = _allLocals;
    while (local != nullptr)
    {
        LocalPool* nextLocal = local->nextAll;
        _aligned_free(local);
        local = nextLocal;
    }

    if (leakCount != 0)
    {
        // 메모리 누수
    }

    if (_tlsIndex != TLS_OUT_OF_INDEXES)
    {
        TlsFree(_tlsIndex);
    }
}

template<typename T, int N>
T* TlsObjectFreeList<T, N>::Alloc()
{
    LocalPool* local = getLocal();

    if (local->active.count == 0)
    {
        if (local->spare.count == N)
        {
            local->active = local->spare;
            local->spare = NodeList();
        }
        else if (mainPop(local->active) == false)
        {
            createBlock(local->active);
        }
    }

    Node* node = local->active.pop();

    // 사용 중인 노드가 또 할당됨 = 프리리스트 손상
    if (InterlockedExchange(&node->isUse, 1) != 0)
    {
        // Crash
        g_crashDump.Crash();
    }

    if (_isplacementNew)
    {
        new (&(node->data)) T;
    }

    return &(node->data);
}

template<typename T, int N>
bool TlsObjectFreeList<T, N>::Free(T* object)
{
    if (object == nullptr)
    {
        return false;
    }

    // T 타입이 다형성을 가지고 독립적으로 존재하는 두 개의 풀에서
    // 서로 다른 풀에서 Free를 하는 사고를 방지하는 코드가 들어가야함
    Node* node = (Node*)((char*)object - offsetof(Node, data));

    // 다른 풀의 노드이거나 앞뒤로 메모리 침범이 있었는지
    if (node->cookie_front != _cookieValue || node->cookie_end != _cookieValue)
    {
        // Crash
        g_crashDump.Crash();
        return false;
    }

    // 1을 받은 스레드 하나만 통과 → 동시 이중 해제도 잡힘
    if (InterlockedExchange(&node->isUse, 0) != 1)
    {
        // Crash
        g_crashDump.Crash();
        return false;
    }

    if (_isplacementNew)
    {
        node->data.~T();
    }
    
    LocalPool* local = getLocal();

    if (local->active.count == N)
    {
        if (local->spare.count == N)
        {
            mainPush(local->spare);
        }
        local->spare = local->active;
        local->active = NodeList();
    }

    // 누가 만든 노드든 내 스레드 풀에 넣는다.
    local->active.push(node);
    
    return true;
}

template<typename T, int N>
bool TlsObjectFreeList<T, N>::createBlock(NodeList& list)
{
    MemoryBlock* block = static_cast<MemoryBlock*>(::operator new(sizeof(MemoryBlock)));

    if ((uint64_t)(block + 1) & ~ce_addrMask)
    {
        g_crashDump.Crash();
        return false;
    }

    list = NodeList();
    for (auto i = N - 1; i >= 0; --i)
    {
        Node* node = &block->nodes[i];
        node->cookie_front = _cookieValue;
        node->cookie_end = _cookieValue;
        node->isUse = 0;

        if (_isplacementNew == false)
        {
            new (&(node->data)) T;
        }

        list.push(node);
    }

    // 등록 목록은 넣기만 하고 빼지 않으므로 카운터 없이 CAS 로 충분하다.
    MemoryBlock* oldBlock;
    do
    {
        oldBlock = _allBlocks;
        block->nextAll = oldBlock;
    } while (InterlockedCompareExchangePointer((PVOID volatile*)&_allBlocks, block, oldBlock) != oldBlock);

    InterlockedIncrement64((LONG64 volatile*)&_countBlock);
    return true;
}

template<typename T, int N>
typename TlsObjectFreeList<T, N>::LocalPool* TlsObjectFreeList<T, N>::getLocal()
{
    const unsigned long lastError = GetLastError();

    LocalPool* local = (LocalPool*)TlsGetValue(_tlsIndex);
    if (local == nullptr)
    {
        void* memory = _aligned_malloc(sizeof(LocalPool), 64);
        if (memory == nullptr)
        {
            g_crashDump.Crash();
        }
        local = new (memory) LocalPool;

        LocalPool* oldLocal;
        do
        {
            oldLocal = _allLocals;
            local->nextAll = oldLocal;
        } while (InterlockedCompareExchangePointer((PVOID volatile*)&_allLocals, local, oldLocal) != oldLocal);

        if (TlsSetValue(_tlsIndex, local) == FALSE)
        {
            g_crashDump.Crash();
        }
    }

    SetLastError(lastError);
    return local;
}

// 리스트의 끝(tail)을 메인의 맨 위에 이어 붙이고, _head 를 리스트의 맨 앞으로 바꾼다.
// 노드가 몇 개든 CAS 는 1번이다. (기존 pushFree 는 N = 1 인 경우와 같다)
template<typename T, int N>
bool TlsObjectFreeList<T, N>::mainPush(const NodeList& list)
{
    uint64_t oldHead;
    uint64_t newHead;
    do
    {
        oldHead = _head;
        list.tail->next = toNode(oldHead);
        newHead = pack(list.head , getCnt(oldHead) + 1);
        if (InterlockedCompareExchange64((LONG64 volatile*)&_head, (LONG64)newHead, (LONG64)oldHead) == (LONG64)oldHead)
        {
            break;
        }
    } while (true);

    return true;
}

// 메인의 맨 위부터 N번째 노드까지 따라간 뒤, _head 를 그다음 노드로 바꾼다.
// 따라가는 동안 다른 스레드가 메인을 바꿔도 안전하다.
//  - 노드 메모리는 실행 중에 해제되지 않으므로 next 를 읽어도 문제없다.
//  - 메인이 한 번이라도 바뀌었으면 _head 의 카운터가 달라져서 CAS 가 실패하고, 처음부터 다시 한다.
//  - CAS 가 성공했다면 따라가는 동안 메인이 바뀌지 않은 것이므로, 읽은 N개는 올바른 N개다.
template<typename T, int N>
bool TlsObjectFreeList<T, N>::mainPop(NodeList& list)
{
    while (true)
    {
        const uint64_t oldHead = _head;
        Node* first = toNode(oldHead);
        if (first == nullptr)
        {
            return false;
        }

        Node* last = first;
        for (int i = 1; i < N && last != nullptr; ++i)
        {
            last = last->next;
        }

        if (last == nullptr)
        {
            continue;
        }

        const uint64_t newHead = pack(last->next, getCnt(oldHead) + 1);
        if (InterlockedCompareExchange64((LONG64 volatile*)&_head, (LONG64)newHead, (LONG64)oldHead) == (LONG64)oldHead)
        {
            last->next = nullptr;
            list.head = first;
            list.tail = last;
            list.count = N;
            return true;
        }
    }
}