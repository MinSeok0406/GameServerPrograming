#pragma once
#include <Windows.h>
#include <cstdint>
#include <type_traits>
#include "ObjectFreeList.h"

//------------------------------------------------------------
// [LF-STACK] 참고용 Lock-Free Stack
//  ObjectFreeList 의 pushFree / popFree 와 같은 방식
//   - _top = (17비트 카운터 << 47) | 47비트 주소  → ABA 방지
//   - 노드는 ObjectFreeList 에서 받고, 풀은 메모리를 OS 에 돌려주지 않으므로
//     pop 도중 다른 스레드가 가져간 노드의 next 를 읽어도 안전 (값이 틀리면 카운터 때문에 CAS 실패)
//
//  직접 만드신 LockFreeStack 이 있으면 그걸 쓰고,
//  LanServer 는 push(T) / pop(T&) 두 개만 사용하므로 이름만 맞춰 주면 된다.
//------------------------------------------------------------
template<typename T>
class LockFreeStack
{
    static_assert(std::is_trivially_copyable<T>::value, "LockFreeStack<T>: T must be trivially copyable");

public:
    explicit LockFreeStack(uint32_t initNodeCount = 0)
        : _top(0), _size(0), _pool(initNodeCount, false)   // ObjectFreeList 기본 생성자는 쓰지 않는다
    {}

    ~LockFreeStack()
    {
        T tmp;
        while (pop(tmp)) {}
    }

    LockFreeStack(const LockFreeStack&) = delete;
    LockFreeStack& operator=(const LockFreeStack&) = delete;

    bool push(T data)
    {
        Node* node = _pool.Alloc();
        node->data = data;

        uint64_t oldTop;
        uint64_t newTop;
        do
        {
            oldTop = _top;
            node->next = toNode(oldTop);
            newTop = pack(node, getCnt(oldTop) + 1);
        } while (InterlockedCompareExchange64((LONG64 volatile*)&_top, (LONG64)newTop, (LONG64)oldTop) != (LONG64)oldTop);

        InterlockedIncrement(&_size);
        return true;
    }

    bool pop(T& out)
    {
        uint64_t oldTop;
        uint64_t newTop;
        Node* node;
        do
        {
            oldTop = _top;
            node = toNode(oldTop);
            if (node == nullptr)
            {
                return false;
            }
            newTop = pack(node->next, getCnt(oldTop) + 1);
        } while (InterlockedCompareExchange64((LONG64 volatile*)&_top, (LONG64)newTop, (LONG64)oldTop) != (LONG64)oldTop);

        out = node->data;   // CAS 에 성공했으므로 이 노드는 이제 내 것
        _pool.Free(node);

        InterlockedDecrement(&_size);
        return true;
    }

    long size() const { return _size; }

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

    alignas(64) uint64_t    _top;
    alignas(64) long        _size;
    TlsObjectFreeList<Node>    _pool;
};
