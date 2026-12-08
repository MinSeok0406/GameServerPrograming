#define _CRT_SECURE_NO_WARNINGS
#include "Profile.h"
#include <cstdio>
#include <cwchar>
#include <climits>

static PROFILE_SAMPLE g_profile[PROFILE_MAX_SAMPLE];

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

static void ClearStat(PROFILE_SAMPLE* s)
{
    s->iTotalTime = 0;
    s->iCall = 0;
    s->iMin[0] = s->iMin[1] = LLONG_MAX;		// [수정 5] 어떤 측정값보다도 큰 값
    s->iMax[0] = s->iMax[1] = 0;				//          어떤 측정값보다도 작은 값
}

static PROFILE_SAMPLE* FindSample(const WCHAR* szName)
{
    for (int i = 0; i < PROFILE_MAX_SAMPLE; ++i)
    {
        PROFILE_SAMPLE* s = &g_profile[i];
        if (!s->bUse)
            return nullptr;

        if (wcscmp(s->szName, szName) == 0)
            return s;
    }
    return nullptr;
}

static PROFILE_SAMPLE* AddSample(const WCHAR* szName)
{
    // [수정 2] 이름이 버퍼보다 길면 조용히 넘치게 두지 않는다.
    if (wcslen(szName) >= PROFILE_NAME_LEN)
        __debugbreak();

    for (int i = 0; i < PROFILE_MAX_SAMPLE; ++i)
    {
        PROFILE_SAMPLE* s = &g_profile[i];
        if (!s->bUse)
        {
            s->bUse = true;
            wcscpy_s(s->szName, PROFILE_NAME_LEN, szName);
            s->lStartTime.QuadPart = 0;
            ClearStat(s);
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
    PROFILE_SAMPLE* s = FindSample(szName);
    if (s == nullptr)
    {
        s = AddSample(szName);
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

    PROFILE_SAMPLE* s = FindSample(szName);

    if (s == nullptr || s->lStartTime.QuadPart == 0)
    {
        __debugbreak();
    }

    __int64 t = end.QuadPart - s->lStartTime.QuadPart;
    s->lStartTime.QuadPart = 0;

    s->iTotalTime = t;
    s->iCall++;

    if (t < s->iMin[0])
    {
        s->iMin[1] = s->iMin[0];
        s->iMin[0] = t;
    }
    else if (t < s->iMin[1])
    {
        s->iMin[1] = t;
    }

    if (t > s->iMax[0])
    { 
        s->iMax[1] = s->iMax[0];
        s->iMax[0] = t;
    }
    else if (t > s->iMax[1])
    { 
        s->iMax[1] = t;
    }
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

    fwprintf(fp, L"-----------------------------------------------------------------------------\r\n");
    fwprintf(fp, L"%-20ls| %14ls| %14ls| %14ls| %10ls|\r\n", L"Name", L"Average", L"Min", L"Max", L"Call");
    fwprintf(fp, L"-----------------------------------------------------------------------------\r\n");

    for (int i = 0; i < PROFILE_MAX_SAMPLE; ++i)
    {
        const PROFILE_SAMPLE* s = &g_profile[i];
        if (!s->bUse)
            break;
        if (s->iCall == 0)				// 리셋 직후 등 완료된 호출이 없는 샘플
            continue;

        // [수정 11] 호출이 충분하면 최소 2개, 최대 2개를 빼고 평균을 낸다.
        __int64 total = s->iTotalTime;
        __int64 call = s->iCall;
        if (call > 4)
        {
            total -= s->iMin[0] + s->iMin[1] + s->iMax[0] + s->iMax[1];
            call -= 4;
        }

        // [수정 13] 이미 ㎲로 변환한 값을 다시 1,000,000으로 나누던 문제
        fwprintf(fp, L"%-20ls| %12.4lf㎲| %12.4lf㎲| %12.4lf㎲| %10lld|\r\n",
            s->szName,
            TickToMicro(total) / (double)call,
            TickToMicro(s->iMin[0]),
            TickToMicro(s->iMax[0]),
            s->iCall);
    }

    fwprintf(fp, L"-----------------------------------------------------------------------------\r\n");
    fclose(fp);
}

// 프로파일링 된 데이터를 모두 초기화 한다.
void ProfileReset(void)
{
    for (int i = 0; i < PROFILE_MAX_SAMPLE; ++i)
    {
        if (!g_profile[i].bUse)
            break;
        ClearStat(&g_profile[i]);
    }
}