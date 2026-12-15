//------------------------------------------------------------
// LockFreeQueue 검증 테스트
//
// 사용법:  QueueTest.exe [스레드 수=10] [실행 시간(분), 0=무한] [라운드당 반복 수=20000] [노이즈 1/0=1]
//          실행 중 'q'를 누르면 현재 라운드를 마치고 종료
//          노이즈 0 = 레이스 유도 없이 순수 성능에 가깝게 (검증용으로는 1 권장)
//
// 1) 단위 테스트 (싱글 스레드)
//    - 빈 큐, FIFO 순서, 교차 사용, 풀 재사용
//
// 2) 장시간 검증 테스트 (멀티 스레드, 라운드 반복)
//    라운드 = [혼합 단계] → 배리어 → [비우기 단계] → 배리어 → [검증 단계] → 배리어
//    - 순서: 같은 생산자가 넣은 데이터는 어떤 소비자가 꺼내든 seq가 증가해야 함
//            (소비자 == 생산자면 "본인이 넣은 데이터의 순서")
//    - 유실/중복: 라운드마다 생산자별 (넣은 개수, seq 합) == 모든 소비자가 꺼낸 (개수, seq 합)
//    - 손상: 값마다 매직 바이트와 생산자 번호를 넣어서 쓰레기 값 검출
//    - 구조: 라운드 끝에 size == 0, head == tail, head->next == 끝
//    - 행/라이브락: 일정 시간 동안 아무 연산도 진행되지 않으면 실패
//    실패하면 로그를 멈추고 CrashDump로 덤프를 남긴다.
//------------------------------------------------------------

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00     // SynchronizationBarrier (Windows 8+)
#endif

#include <Windows.h>
#include <process.h>
#include <conio.h>
#include <cstdio>
#include <cstdint>
#include <cstdarg>
#include <cwchar>
#include <cstdlib>
#include "CrashDump.h"

//------------------------------------------------------------
// 노이즈 주입 (LockFreeQueue.h를 include하기 "전에" 정의해야 함)
//  레이스는 "특정 몇 줄 사이에서 선점당해야" 터지기 때문에 그냥 돌리면 수 시간에 한 번 나올 수도 있다.
//  위험 구간마다 가끔 양보/잠깐 잠들기를 끼워 넣어서 그런 interleaving을 훨씬 자주 만든다.
//  실제로 예전 버그(①의 ABA, ② 실패 후 재링크)를 다시 넣으면 노이즈가 있어야 빨리 잡힌다.
//------------------------------------------------------------
long g_noise = 1;

void testPoint(int id)
{
    if (g_noise == 0)
    {
        return;
    }

    thread_local uint64_t state = 0;
    if (state == 0)
    {
        state = 0x2545F4914F6CDD1Dull ^ ((uint64_t)GetCurrentThreadId() << 21) ^ GetTickCount64();
        if (state == 0) state = 1;
    }
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    uint32_t r = (uint32_t)(state & 1023);

    // tail 스냅샷을 든 채 오래 잠들기 → 그 사이 노드가 해제/재할당되는 상황을 만든다
    if (id == 1 && r < 4)
    {
        Sleep(1);
        return;
    }

    if (r < 64)
    {
        SwitchToThread();
    }
}

#define LFQ_TEST_POINT(id) testPoint(id)
#include "LockFreeQueue.h"

CrashDump g_crashDump;

// QueueLog.h에서 extern으로 선언한 로그 버퍼
StackLog  g_log[ce_logSize];
int64_t   g_logIndex = -1;
long      g_stopLog = 0;

//------------------------------------------------------------
// 실패 처리
//------------------------------------------------------------
void testFail(const char* format, ...)
{
    stopQueueLog();

    va_list args;
    va_start(args, format);
    printf("\n========== TEST FAILED ==========\n");
    vprintf(format, args);
    printf("\n(thread %lu, logIndex %lld → 마지막 로그 칸 %lld)\n",
        GetCurrentThreadId(), (long long)g_logIndex, (long long)(g_logIndex & (ce_logSize - 1)));
    va_end(args);
    fflush(stdout);

    g_crashDump.Crash();
}

#define TEST_CHECK(cond) \
    do { if (!(cond)) testFail("[UNIT] %s(%d): %s", __FILE__, __LINE__, #cond); } while (0)

//------------------------------------------------------------
// 1) 단위 테스트
//------------------------------------------------------------
void runUnitTests()
{
    printf("[UNIT] start\n");

    // 빈 큐
    {
        LockFreeQueue<uint64_t> q;
        uint64_t v = 0;
        TEST_CHECK(q.size() == 0);
        TEST_CHECK(q.isEmptyForDebug());
        TEST_CHECK(q.dequeue(v) == false);
        TEST_CHECK(q.size() == 0);          // 실패한 dequeue가 size를 망가뜨리지 않는지
        TEST_CHECK(q.isEmptyForDebug());
    }

    // FIFO 순서
    {
        LockFreeQueue<uint64_t> q;
        const uint64_t count = 10000;
        for (uint64_t i = 1; i <= count; ++i)
        {
            q.enqueue(i);
        }
        TEST_CHECK(q.size() == (long)count);

        uint64_t v = 0;
        for (uint64_t i = 1; i <= count; ++i)
        {
            TEST_CHECK(q.dequeue(v));
            TEST_CHECK(v == i);
        }
        TEST_CHECK(q.dequeue(v) == false);
        TEST_CHECK(q.isEmptyForDebug());
    }

    // 교차 사용
    {
        LockFreeQueue<uint64_t> q;
        uint64_t v = 0;
        q.enqueue(1);
        q.enqueue(2);
        TEST_CHECK(q.dequeue(v) && v == 1);
        q.enqueue(3);
        TEST_CHECK(q.dequeue(v) && v == 2);
        TEST_CHECK(q.dequeue(v) && v == 3);
        TEST_CHECK(q.dequeue(v) == false);
        q.enqueue(4);
        TEST_CHECK(q.dequeue(v) && v == 4);
        TEST_CHECK(q.isEmptyForDebug());
    }

    // 풀 재사용: 넣고 빼기를 반복해도 노드 수가 늘어나지 않아야 함
    // (빠진 노드는 반납 대기 목록에 최대 RETIRE_CAPACITY개까지 머물다가 풀로 돌아감)
    {
        LockFreeQueue<uint64_t> q;
        uint64_t v = 0;
        const int64_t before = q.getPoolCreateCount();

        for (uint64_t i = 0; i < 100000; ++i)
        {
            q.enqueue(i);
            TEST_CHECK(q.dequeue(v) && v == i);
        }

        TEST_CHECK(q.getPoolCreateCount() - before <= LockFreeQueue<uint64_t>::RETIRE_CAPACITY + 2);
        TEST_CHECK(q.isEmptyForDebug());
    }

    printf("[UNIT] all passed\n\n");
}

//------------------------------------------------------------
// 2) 장시간 검증 테스트
//------------------------------------------------------------
constexpr int      MAX_THREAD = 64;       // WaitForMultipleObjects 한계
constexpr uint64_t VALUE_MAGIC = 0xA5;
constexpr uint64_t SEQ_MASK = (1ull << 48) - 1;
constexpr int      MAX_BURST = 8;
constexpr int      HANG_SECONDS = 10;       // 디버거로 멈춰두면 이것 때문에 실패 처리됨 → 디버깅할 땐 늘릴 것

LockFreeQueue<uint64_t> g_queue;

int g_threadCount = 10;
int g_roundOps = 20000;

// 생산자별 통계 (해당 스레드만 씀)
struct alignas(64) ProducerStat
{
    uint64_t nextSeq;       // 라운드를 넘어 계속 증가
    uint64_t roundCount;
    uint64_t roundSum;
};

// 소비자별 통계 (해당 스레드만 씀). [p] = 생산자 p에게서 받은 것
struct alignas(64) ConsumerStat
{
    uint64_t lastSeq[MAX_THREAD];   // 라운드를 넘어 유지 → 순서 검증
    uint64_t recvCount[MAX_THREAD];
    uint64_t recvSum[MAX_THREAD];
};

struct alignas(64) OpCounter
{
    volatile int64_t value;
};

ProducerStat g_producer[MAX_THREAD];
ConsumerStat g_consumer[MAX_THREAD];
OpCounter    g_ops[MAX_THREAD];

SYNCHRONIZATION_BARRIER g_barrier;
volatile long    g_quitRequest = 0;
volatile long    g_continue = 1;
volatile int64_t g_round = 0;
volatile int64_t g_maxPoolNode = 0;

inline uint64_t makeValue(int producer, uint64_t seq)
{
    return (VALUE_MAGIC << 56) | ((uint64_t)producer << 48) | (seq & SEQ_MASK);
}

inline uint64_t nextRand(uint64_t& state)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

// 꺼낸 값 하나를 검증
void verifyItem(int consumer, uint64_t value)
{
    if ((value >> 56) != VALUE_MAGIC)
    {
        testFail("[CORRUPT] consumer %d: 매직 바이트가 깨진 값 0x%016llx", consumer, (unsigned long long)value);
    }

    int producer = (int)((value >> 48) & 0xFF);
    if (producer >= g_threadCount)
    {
        testFail("[CORRUPT] consumer %d: 존재하지 않는 생산자 %d (값 0x%016llx)", consumer, producer, (unsigned long long)value);
    }

    uint64_t seq = value & SEQ_MASK;
    ConsumerStat& stat = g_consumer[consumer];

    if (seq <= stat.lastSeq[producer])
    {
        if (seq == stat.lastSeq[producer])
        {
            testFail("[DUPLICATE] consumer %d: 생산자 %d의 seq %llu를 두 번 꺼냄",
                consumer, producer, (unsigned long long)seq);
        }

        testFail("[ORDER] consumer %d: 생산자 %d의 seq %llu 다음에 seq %llu를 꺼냄%s",
            consumer, producer,
            (unsigned long long)stat.lastSeq[producer], (unsigned long long)seq,
            consumer == producer ? "  ← 본인이 넣은 데이터의 순서 위반" : "");
    }

    stat.lastSeq[producer] = seq;
    stat.recvCount[producer]++;
    stat.recvSum[producer] += seq;
}

// 모든 스레드가 배리어에서 기다리는 동안 스레드 0이 호출
void verifyRound()
{
    if (g_queue.size() != 0)
    {
        testFail("[STRUCT] round %lld: 비우기 후 size = %ld", (long long)g_round, g_queue.size());
    }

    if (!g_queue.isEmptyForDebug())
    {
        testFail("[STRUCT] round %lld: size는 0인데 head/tail/next 구조가 빈 큐가 아님", (long long)g_round);
    }

    for (int p = 0; p < g_threadCount; ++p)
    {
        uint64_t count = 0;
        uint64_t sum = 0;
        for (int c = 0; c < g_threadCount; ++c)
        {
            count += g_consumer[c].recvCount[p];
            sum += g_consumer[c].recvSum[p];
        }

        if (count != g_producer[p].roundCount || sum != g_producer[p].roundSum)
        {
            testFail("[LOST/DUP] round %lld, 생산자 %d: 넣은 개수 %llu / 꺼낸 개수 %llu, 넣은 seq합 %llu / 꺼낸 seq합 %llu",
                (long long)g_round, p,
                (unsigned long long)g_producer[p].roundCount, (unsigned long long)count,
                (unsigned long long)g_producer[p].roundSum, (unsigned long long)sum);
        }

        g_producer[p].roundCount = 0;
        g_producer[p].roundSum = 0;
    }

    for (int c = 0; c < g_threadCount; ++c)
    {
        for (int p = 0; p < g_threadCount; ++p)
        {
            g_consumer[c].recvCount[p] = 0;
            g_consumer[c].recvSum[p] = 0;
        }
    }

    int64_t poolNode = g_queue.getPoolCreateCount();
    if (poolNode > g_maxPoolNode)
    {
        g_maxPoolNode = poolNode;
    }

    ++g_round;
}

uint32_t WINAPI stressThread(LPVOID param)
{
    const int me = (int)(intptr_t)param;
    uint64_t rng = (0x9E3779B97F4A7C15ull * (uint64_t)(me + 1)) ^ GetTickCount64();
    if (rng == 0)
    {
        rng = 1;
    }

    ProducerStat& prod = g_producer[me];
    uint64_t value = 0;

    while (true)
    {
        // 1) 혼합 단계: 넣고 빼기를 무작위 묶음으로 반복
        //    꺼내는 쪽을 조금 더 많이 → 빈 큐 / head == tail 상황이 자주 생김
        for (int op = 0; op < g_roundOps; ++op)
        {
            int enqCount = 1 + (int)(nextRand(rng) % MAX_BURST);
            for (int i = 0; i < enqCount; ++i)
            {
                uint64_t seq = ++prod.nextSeq;
                prod.roundCount++;
                prod.roundSum += seq;
                g_queue.enqueue(makeValue(me, seq));
                g_ops[me].value++;
            }

            int deqCount = 1 + (int)(nextRand(rng) % (MAX_BURST + 2));
            for (int i = 0; i < deqCount; ++i)
            {
                if (g_queue.dequeue(value))
                {
                    verifyItem(me, value);
                    g_ops[me].value++;
                }
            }
        }

        EnterSynchronizationBarrier(&g_barrier, 0);

        // 2) 비우기 단계: 모든 스레드가 동시에 남은 것을 꺼냄
        //    (이 단계엔 enqueue가 없으므로 false = 진짜 빈 큐)
        while (g_queue.dequeue(value))
        {
            verifyItem(me, value);
            g_ops[me].value++;
        }

        EnterSynchronizationBarrier(&g_barrier, 0);

        // 3) 검증 단계
        if (me == 0)
        {
            verifyRound();
            g_continue = (g_quitRequest == 0) ? 1 : 0;
        }

        EnterSynchronizationBarrier(&g_barrier, 0);

        if (g_continue == 0)
        {
            break;
        }
    }

    return 0;
}

int64_t sumOps()
{
    int64_t total = 0;
    for (int i = 0; i < g_threadCount; ++i)
    {
        total += g_ops[i].value;
    }
    return total;
}

void runStressTest(int minutes)
{
    if (minutes == 0)
    {
        printf("[STRESS] threads %d, round ops %d, duration infinite (q to quit)\n", g_threadCount, g_roundOps);
    }
    else
    {
        printf("[STRESS] threads %d, round ops %d, duration %d min (q to quit early)\n", g_threadCount, g_roundOps, minutes);
    }

    InitializeSynchronizationBarrier(&g_barrier, g_threadCount, -1);

    HANDLE threads[MAX_THREAD];
    for (int i = 0; i < g_threadCount; ++i)
    {
        threads[i] = (HANDLE)_beginthreadex(NULL, 0, stressThread, (void*)(intptr_t)i, 0, NULL);
    }

    const ULONGLONG start = GetTickCount64();
    ULONGLONG       lastChange = start;
    ULONGLONG       lastPrint = start;
    int64_t         lastOps = 0;
    int64_t         printOps = 0;

    while (true)
    {
        DWORD ret = WaitForMultipleObjects(g_threadCount, threads, TRUE, 1000);
        if (ret != WAIT_TIMEOUT)
        {
            break;  // 모든 스레드 종료
        }

        ULONGLONG now = GetTickCount64();
        int64_t   ops = sumOps();

        // 행 / 라이브락 감지
        if (ops != lastOps)
        {
            lastOps = ops;
            lastChange = now;
        }
        else if (now - lastChange > HANG_SECONDS * 1000ull)
        {
            testFail("[HANG] %d초 동안 연산이 하나도 진행되지 않음 (round %lld, size %ld) → 덤프에서 모든 스레드의 콜스택 확인",
                HANG_SECONDS, (long long)g_round, g_queue.size());
        }

        // 5초마다 상태 출력
        if (now - lastPrint >= 5000)
        {
            ULONGLONG sec = (now - start) / 1000;
            printf("[%02llu:%02llu:%02llu] round %lld | ops %lld (%.0f/s) | size %ld | pool nodes %lld (max %lld) | log %lld\n",
                sec / 3600, (sec / 60) % 60, sec % 60,
                (long long)g_round,
                (long long)ops, (double)(ops - printOps) * 1000.0 / (double)(now - lastPrint),
                g_queue.size(),
                (long long)g_queue.getPoolCreateCount(), (long long)g_maxPoolNode,
                (long long)g_logIndex);
            lastPrint = now;
            printOps = ops;
        }

        // 종료 조건
        if (g_quitRequest == 0)
        {
            bool timeUp = (minutes > 0) && (now - start >= (ULONGLONG)minutes * 60000ull);
            bool keyQ = _kbhit() && (_getch() == 'q');
            if (timeUp || keyQ)
            {
                printf("[STRESS] finishing current round...\n");
                InterlockedExchange(&g_quitRequest, 1);
            }
        }
    }

    for (int i = 0; i < g_threadCount; ++i)
    {
        CloseHandle(threads[i]);
    }
    DeleteSynchronizationBarrier(&g_barrier);

    ULONGLONG sec = (GetTickCount64() - start) / 1000;
    printf("\n========== TEST PASSED ==========\n");
    printf("time %02llu:%02llu:%02llu, rounds %lld, total ops %lld, max pool nodes %lld\n",
        sec / 3600, (sec / 60) % 60, sec % 60,
        (long long)g_round, (long long)sumOps(), (long long)g_maxPoolNode);
}

int wmain(int argc, wchar_t* argv[])
{
    int minutes = 0;

    if (argc > 1) g_threadCount = _wtoi(argv[1]);
    if (argc > 2) minutes = _wtoi(argv[2]);
    if (argc > 3) g_roundOps = _wtoi(argv[3]);
    if (argc > 4) g_noise = _wtoi(argv[4]) != 0 ? 1 : 0;

    if (g_threadCount < 2)          g_threadCount = 2;
    if (g_threadCount > MAX_THREAD) g_threadCount = MAX_THREAD;
    if (g_roundOps < 1)             g_roundOps = 1;
    if (minutes < 0)                minutes = 0;

    runUnitTests();
    runStressTest(minutes);
    return 0;
}