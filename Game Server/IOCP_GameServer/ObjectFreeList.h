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
template<typename T>
class ObjectFreeList
{
public:

    ObjectFreeList() { }
    ObjectFreeList(uint32_t objectCount, bool isPlacementNew);
    virtual ~ObjectFreeList();

    T* Alloc();
    bool Free(T* object);

    int64_t getCreateCount() const { return _countCreate; }

private:
    ObjectFreeList(const ObjectFreeList& obj) = delete;
    ObjectFreeList& operator=(const ObjectFreeList& rhs) = delete;
    ObjectFreeList(ObjectFreeList&& obj) = delete;
    ObjectFreeList& operator=(ObjectFreeList&& rhs) = delete;

    struct Node
    {
        uint64_t    cookie_front;
        T           data;
        uint64_t    cookie_end;
        Node*       next;         // 프리리스트 링크 (침투형)
        long        isUse;         // 1: 사용 중, 0: 풀에 있음
    };

    static constexpr uint64_t   ce_addrMask = 0x00007FFF'FFFFFFFFull;
    static constexpr int        ce_cntShift = 47;

    static Node*    toNode(uint64_t packed)         { return (Node*)(packed & ce_addrMask); }
    static uint64_t getCnt(uint64_t packed)         { return packed >> ce_cntShift; }
    static uint64_t pack(Node* node, uint64_t cnt)  { return (cnt << ce_cntShift) | (uint64_t)node; }

    // 힙에서 새 노드 할당 (풀이 비었을 때만)
    Node*   createNode();

    // 프리리스트 pop, 비었으면 nullptr
    Node*   popFree();

    // 프리리스트 push
    void    pushFree(Node* node);

    // 모든 스레드가 CAS하는 변수 → 캐시라인 단독 사용
    alignas(64) uint64_t    _head;

    alignas(64) int64_t     _countCreate;
    uint64_t                _cookieValue;
    bool                    _isplacementNew;
};

template<typename T>
ObjectFreeList<T>::ObjectFreeList(uint32_t objectCount, bool isPlacementNew)
    : _head(0), _countCreate(0), _cookieValue((uint64_t)this), _isplacementNew(isPlacementNew)
{
    for (uint32_t i = 0; i < objectCount; ++i)
    {
        Node* node = createNode();

        // placement new 모드가 아니면 생성자는 처음 한 번만
        if (_isplacementNew == false)
        {
            new (&(node->data)) T;
        }

        pushFree(node);
    }
}

template<typename T>
ObjectFreeList<T>::~ObjectFreeList()
{
    int64_t freeCount = 0;
    Node* node = toNode(_head);
    while (node != nullptr)
    {
        Node* nextNode = node->next;
        if (_isplacementNew == false)
        {
            node->data.~T();
        }

        ::operator delete(node);
        node = nextNode;
        ++freeCount;
    }

    if (freeCount != _countCreate)
    {
        // 메모리 누수
        OutputDebugStringW(L"[ObjectFreeList] leak detected\n");
    }
}

template<typename T>
T* ObjectFreeList<T>::Alloc()
{
    Node* node = popFree();
    bool isNewNode = false;

    if (node == nullptr)
    {
        node = createNode();
        isNewNode = true;
    }

    // 사용 중인 노드가 또 할당됨 = 프리리스트 손상
    if (InterlockedExchange(&node->isUse, 1) != 0)
    {
        // Crash
        g_crashDump.Crash();
    }

    // 새 노드는 모드와 상관없이 생성자 1회, 재사용 노드는 placement new 모드일 때만
    if (isNewNode || _isplacementNew)
    {
        new (&(node->data)) T;
    }

    return &(node->data);
}

template<typename T>
bool ObjectFreeList<T>::Free(T* object)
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
    
    pushFree(node);
    return true;
}

template<typename T>
typename ObjectFreeList<T>::Node* ObjectFreeList<T>::createNode()
{
    Node* node = static_cast<Node*>(::operator new(sizeof(Node)));

    if ((uint64_t)node & ~ce_addrMask)
    {
        // Crash
        g_crashDump.Crash();
    }

    node->cookie_front = _cookieValue;
    node->cookie_end = _cookieValue;
    node->next = nullptr;
    node->isUse = 0;

    InterlockedIncrement64(&_countCreate);
    return node;
}

template<typename T>
typename ObjectFreeList<T>::Node* ObjectFreeList<T>::popFree()
{
    uint64_t oldHead;
    uint64_t newHead;
    Node* node;
    do
    {
        oldHead = _head;
        node = toNode(oldHead);
        if (node == nullptr)
        {
            return nullptr;
        }

        newHead = pack(node->next, getCnt(oldHead) + 1);
        if (InterlockedCompareExchange64((LONG64 volatile*)&_head, (LONG64)newHead, (LONG64)oldHead) == (LONG64)oldHead)
        {
            break;
        }

    } while (true);

    return node;
}

template<typename T>
void ObjectFreeList<T>::pushFree(Node* node)
{
    uint64_t oldHead;
    uint64_t newHead;
    do
    {
        oldHead = _head;
        node->next = toNode(oldHead);
        newHead = pack(node, getCnt(oldHead) + 1);
        if (InterlockedCompareExchange64((LONG64 volatile*)&_head, (LONG64)newHead, (LONG64)oldHead) == (LONG64)oldHead)
        {
            break;
        }
    } while (true);
}