#pragma once
#include <Windows.h>
#include <cstdint>

#ifndef USE_QUEUE_LOG
#define USE_QUEUE_LOG 1
#endif

enum class LogType : uint32_t
{
    PUSH            = 1,
    POP             = 2,
    ENQUEUE1        = 3,    // ① 링크 성공       old=tail스냅샷  new=내 노드        oldNext=tnode          newNext=-
    ENQUEUE2        = 4,    // ② tail 이동 시도  old=tail스냅샷  new=새 tail 값     oldNext=내 노드        newNext=CAS 반환값
    DEQUEUE         = 5,    //                   old=head스냅샷  new=새 head 값     oldNext=반납한 더미    newNext=새 더미
    DEQUEUE_HELP    = 6,    // dequeue가 tail을 밀어줌
    ENQUEUE_HELP    = 7,    // enqueue가 tail을 밀어줌
    ENQUEUE_STALE   = 8
};

struct StackLog
{
    uint32_t    threadId;
    long        size;
    LogType     type;
    void*       oldTop;
    void*       newTop;
    void*       oldTopNext;
    void*       newTopNext;
};

constexpr uint64_t ce_logSize = 1 << 14;

extern StackLog g_log[ce_logSize];
extern int64_t g_logIndex;
extern long g_stopLog;

inline void writeLog(long size, LogType type, void* oldTop, void* newTop, void* oldTopNext, void* newTopNext)
{
#if USE_QUEUE_LOG
    if (g_stopLog)
    {
        return;
    }

    int64_t index = InterlockedIncrement64((int64_t volatile*)&g_logIndex);
    StackLog& log = g_log[index & (ce_logSize - 1)];
    log.threadId = GetCurrentThreadId();
    log.size = size;
    log.type = type;
    log.oldTop = oldTop;
    log.newTop = newTop;
    log.oldTopNext = oldTopNext;
    log.newTopNext = newTopNext;
#else
    (void)size; (void)type; (void)oldTop; (void)newTop; (void)oldTopNext; (void)newTopNext;
#endif
}

inline void stopQueueLog()
{
    InterlockedExchange(&g_stopLog, 1);
}