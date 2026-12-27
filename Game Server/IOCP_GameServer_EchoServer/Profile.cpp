#define _CRT_SECURE_NO_WARNINGS
#include "Profile.h"
#include <cstdio>
#include <cwchar>
#include <climits>

// 모든 스레드의 테이블. 스레드가 끝나도 데이터는 남는다.
static THREAD_PROFILE   g_threadProfiles[PROFILE_MAX_THREAD];
static long             g_threadCount = 0;

LARGE_INTEGER InitFrequency()
{
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    return freq;
}

static const LARGE_INTEGER g_freq = InitFrequency();

static double TickToMicro(__int64 tick)
{
    return (double)tick * 1000000.0 / (double)g_freq.QuadPart;
}

// 새 스레드에게 테이블 하나를 발급한다. (유일한 동기화 지점, 스레드당 한 번)
// 인덱스는 사용자가 정하지 않고 InterlockedIncrement로 자동 발급한다.
static THREAD_PROFILE* registerThread()
{
    long idx = InterlockedIncrement(&g_threadCount) - 1;
    if (idx >= PROFILE_MAX_THREAD)
    {
        __debugbreak();
    }

    THREAD_PROFILE* tp = &g_threadProfiles[idx];
    tp->dwThreadId = GetCurrentThreadId();
    return tp;
}

#if PROFILE_USE_DYNAMIC_TLS

// [동적 TLS]
// g_tlsIndex를 "전역 생성자에서 TlsAlloc()"으로 초기화하면 안 된다.
//  → 다른 cpp의 전역 객체 생성자가 먼저 ProfileBegin을 부르면, 아직 0인 인덱스로
//    남의 TLS 슬롯(0번)을 읽고 쓰게 된다. (정적 초기화 순서 문제)
// 그래서 컴파일 타임 상수(TLS_OUT_OF_INDEXES)로 시작하고, 처음 쓰는 스레드가 CAS로 한 번만 할당한다.
static long g_tlsIndex = (long)TLS_OUT_OF_INDEXES;

static unsigned long getTlsIndex()
{
    unsigned long idx = (unsigned long)g_tlsIndex;
    if (idx != TLS_OUT_OF_INDEXES)
    {
        return idx;
    }

    unsigned long newIdx = TlsAlloc();
    if (newIdx == TLS_OUT_OF_INDEXES)
    {
        __debugbreak();
    }

    long prev = InterlockedCompareExchange(&g_tlsIndex, (long)newIdx, (long)TLS_OUT_OF_INDEXES);
    if (prev != (long)TLS_OUT_OF_INDEXES)
    {
        TlsFree(newIdx);
        return (long)prev;
    }

    return newIdx;
}

static THREAD_PROFILE* getMyProfile()
{
    const unsigned long lastError = GetLastError();

    const unsigned long tlsIndex = getTlsIndex();
    THREAD_PROFILE* tp = (THREAD_PROFILE*)TlsGetValue(tlsIndex);
    if (tp == nullptr)
    {
        tp = registerThread();
        TlsSetValue(tlsIndex, tp);
    }

    SetLastError(lastError);
    return tp;
}

#else

// [정적 TLS]
// 포인터 하나라 생성자가 없고 0으로 초기화된다. → 초기화 순서 문제도, 초기화 가드도 없다.
// x64에서는 gs:[58h](TEB.ThreadLocalStoragePointer) → _tls_index → 오프셋 으로 바로 접근하고,
// API 호출이 없으니 LastError도 건드리지 않는다.
static thread_local THREAD_PROFILE* t_pMyProfile = nullptr;

static THREAD_PROFILE* getMyProfile()
{
    THREAD_PROFILE* tp = t_pMyProfile;
    if (tp == nullptr)
    {
        tp = registerThread();
        t_pMyProfile = tp;
    }

    return tp;
}

#endif

static void PushMin(__int64 m[2], __int64 v)
{
    if (v < m[0]) { m[1] = m[0]; m[0] = v; }
    else if (v < m[1]) { m[1] = v; }
}

static void PushMax(__int64 m[2], __int64 v)
{
    if (v > m[0]) { m[1] = m[0]; m[0] = v; }
    else if (v > m[1]) { m[1] = v; }
}

static void ClearStat(PROFILE_SAMPLE* s)
{
    s->iTotalTime = 0;
    s->iCall = 0;
    s->iMin[0] = s->iMin[1] = LLONG_MAX;		// [수정 5] 어떤 측정값보다도 큰 값
    s->iMax[0] = s->iMax[1] = 0;				//          어떤 측정값보다도 작은 값
}

static PROFILE_SAMPLE* FindSample(THREAD_PROFILE* tp, const WCHAR* szName)
{
    for (int i = 0; i < PROFILE_MAX_SAMPLE; ++i)
    {
        PROFILE_SAMPLE* s = &tp->samples[i];
        if (!s->bUse)
            return nullptr;

        if (wcscmp(s->szName, szName) == 0)
            return s;
    }
    return nullptr;
}

static PROFILE_SAMPLE* AddSample(THREAD_PROFILE* tp, const WCHAR* szName)
{
    // [수정 2] 이름이 버퍼보다 길면 조용히 넘치게 두지 않는다.
    if (wcslen(szName) >= PROFILE_NAME_LEN)
        __debugbreak();

    for (int i = 0; i < PROFILE_MAX_SAMPLE; ++i)
    {
        PROFILE_SAMPLE* s = &tp->samples[i];
        if (!s->bUse)
        {
            wcscpy_s(s->szName, PROFILE_NAME_LEN, szName);
            s->lStartTime.QuadPart = 0;
            ClearStat(s);

            s->bUse = true;
            return s;
        }
    }

    // [수정 1] 슬롯이 꽉 찼을 때 g_profile[-1]에 쓰던 문제.
    __debugbreak();
    return nullptr;
}

// 하나의 함수 Profiling 시작.
void ProfileBegin(const WCHAR* szName)
{
    THREAD_PROFILE* tp = getMyProfile();

    PROFILE_SAMPLE* s = FindSample(tp, szName);
    if (s == nullptr)
    {
        s = AddSample(tp, szName);
    }

    if (s->lStartTime.QuadPart != 0)
    {
        __debugbreak();
    }

    QueryPerformanceCounter(&s->lStartTime);
}

// 하나의 함수 Profiling 끝 함수.
void ProfileEnd(const WCHAR* szName)
{
    LARGE_INTEGER end;
    QueryPerformanceCounter(&end);

    THREAD_PROFILE* tp = getMyProfile();

    PROFILE_SAMPLE* s = FindSample(tp, szName);
    if (s == nullptr || s->lStartTime.QuadPart == 0)
    {
        __debugbreak();
    }

    __int64 t = end.QuadPart - s->lStartTime.QuadPart;
    s->lStartTime.QuadPart = 0;

    s->iTotalTime += t;
    s->iCall++;
    PushMin(s->iMin, t);
    PushMax(s->iMax, t);
}

struct SAMPLE_SNAPSHOT
{
    __int64 iTotalTime;
    __int64 iCall;
    __int64 iMin[2];
    __int64 iMax[2];
};

static void ReadSnapshot(const PROFILE_SAMPLE* s, SAMPLE_SNAPSHOT* out)
{
    out->iTotalTime = s->iTotalTime;
    out->iCall = s->iCall;
    out->iMin[0] = s->iMin[0];
    out->iMin[1] = s->iMin[1];
    out->iMax[0] = s->iMax[0];
    out->iMax[1] = s->iMax[1];
}

static void WriteLine(FILE* fp)
{
    fwprintf(fp, L"-----------------------------------------------------------------------------\r\n");
}

static void WriteHeader(FILE* fp)
{
    WriteLine(fp);
    fwprintf(fp, L"%-20ls| %14ls| %14ls| %14ls| %10ls|\r\n", L"Name", L"Average", L"Min", L"Max", L"Call");
    WriteLine(fp);
}

static void WriteRow(FILE* fp, const WCHAR* szName, const SAMPLE_SNAPSHOT* snap)
{
    __int64 trimmedTotal = snap->iTotalTime;
    __int64 trimmedCall = snap->iCall;
    if (trimmedCall > 4)
    {
        trimmedTotal -= snap->iMin[0] + snap->iMin[1] + snap->iMax[0] + snap->iMax[1];
        trimmedCall -= 4;
    }

    const double avg = TickToMicro(trimmedTotal) / (double)trimmedCall;
    const double mn = TickToMicro(snap->iMin[0]);
    const double mx = TickToMicro(snap->iMax[0]);

    // 평균은 반드시 Min과 Max 사이. 벗어나면 집계가 깨진 것이므로 줄 끝에 표시한다.
    const bool bBroken = (avg < mn || avg > mx);

    fwprintf(fp, L"%-20ls| %12.4lf㎲| %12.4lf㎲| %12.4lf㎲| %10lld|%ls\r\n",
        szName, avg, mn, mx, snap->iCall, bBroken ? L" !! 집계 이상" : L"");
}

// Profiling 된 데이터를 Text 파일로 출력한다.
void ProfileDataOutText(const WCHAR* szFileName)
{
    FILE* fp = nullptr;
    _wfopen_s(&fp, szFileName, L"wb");
    if (fp == nullptr)
        return;

    // [수정 12] 바이너리 모드 + WCHAR 출력 = BOM 없는 UTF-16LE. BOM과 \r\n을 직접 넣는다.
    fputwc(0xFEFF, fp);

    SYSTEMTIME st;
    GetLocalTime(&st);
    fwprintf(fp, L"Profile Snapshot  %04d-%02d-%02d %02d:%02d:%02d.%03d\r\n",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    long threadCount = g_threadCount;
    if (threadCount > PROFILE_MAX_THREAD)
    {
        threadCount = PROFILE_MAX_THREAD;
    }

    for (long t = 0; t < threadCount; ++t)
    {
        const THREAD_PROFILE* tp = &g_threadProfiles[t];

        if (!tp->samples[0].bUse)
        {
            continue;
        }

        fwprintf(fp, L"\r\n[Thread ID : %lu]\r\n", tp->dwThreadId);
        WriteHeader(fp);

        for (int i = 0; i < PROFILE_MAX_SAMPLE; ++i)
        {
            const PROFILE_SAMPLE* s = &tp->samples[i];
            if (!s->bUse)
            {
                break;
            }

            SAMPLE_SNAPSHOT snap;
            ReadSnapshot(s, &snap);
            if (snap.iCall == 0)
            {
                continue;
            }

            WriteRow(fp, s->szName, &snap);
        }
        WriteLine(fp);
    }
    
    fclose(fp);
}

// 프로파일링 된 데이터를 모두 초기화 한다.
void ProfileReset(void)
{
    long threadCount = g_threadCount;
    if (threadCount > PROFILE_MAX_THREAD)
    {
        threadCount = PROFILE_MAX_THREAD;
    }

    for (long t = 0; t < threadCount; ++t)
    {
        for (int i = 0; i < PROFILE_MAX_SAMPLE; ++i)
        {
            PROFILE_SAMPLE* s = &g_threadProfiles[t].samples[i];
            if (!s->bUse)
                break;
            ClearStat(s);
        }
    }
}