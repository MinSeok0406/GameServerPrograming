#include <process.h>
#include <conio.h>
#include <cstdio>
#include <clocale>
#include <Windows.h>
#include <time.h>

#pragma comment(lib, "winmm.lib")

#define PROFILE				// 권장: 프로젝트 설정의 전처리기 정의로 옮기기
#include "Profile.h"

#define WORKER_COUNT	4

static long g_bShutdown = FALSE;

void Busy(int iWork)
{
	PRO_BEGIN(L"Busy");
	volatile __int64 sum = 0;
	for (int i = 0; i < iWork; ++i)
		sum += i;
	PRO_END(L"Busy");
}

void Empty()
{
	PRO_BEGIN(L"Empty");
	PRO_END(L"Empty");
}

// ------------------------------------------------------------------
// 테스트 1: 1단계와 같은 작업. Loop - (Busy + Empty)를 1단계 결과와 비교한다.
// ------------------------------------------------------------------
unsigned __stdcall WorkerThread(void* pParam)
{
	int work = ((int)(long long)pParam + 1) * 10000;

	while (!g_bShutdown)
	{
		PRO_BEGIN(L"Loop");
		Busy(work);
		Empty();
		PRO_END(L"Loop");
	}
	return 0;
}

void SaveProfile()
{
	SYSTEMTIME st;
	GetLocalTime(&st);

	wchar_t szFileName[64];
	swprintf_s(szFileName, L"Profile_%04d%02d%02d_%02d%02d%02d.txt",
		st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

	LARGE_INTEGER freq, start, end;
	QueryPerformanceFrequency(&freq);
	QueryPerformanceCounter(&start);

	ProfileDataOutText(szFileName);

	QueryPerformanceCounter(&end);
	wprintf(L"[저장] %ls (%.2lf ms, 워커는 계속 실행 중)\n",
		szFileName, (double)(end.QuadPart - start.QuadPart) * 1000.0 / freq.QuadPart);
}

int wmain()
{
	srand((unsigned int)time(nullptr));
	timeBeginPeriod(1);
	_wsetlocale(LC_ALL, L"korean");

	HANDLE hThread[WORKER_COUNT];
	for (auto i = 0; i < WORKER_COUNT; ++i)
	{
		hThread[i] = (HANDLE)_beginthreadex(nullptr, 0, WorkerThread, (void*)(long long)i, 0, nullptr);
	}

	wprintf(L"서버 실행 중... [S] 프로파일 저장   [Q] 종료\n");

	while (true)
	{
		if (_kbhit())
		{
			unsigned short key = _getwch();
			if (key == L's' || key == L'S')
			{
				SaveProfile();
			}
			else if (key == L'q' || key == L'Q')
			{
				break;
			}
		}
		Sleep(50);
	}
	
	InterlockedExchange(&g_bShutdown, TRUE);
	WaitForMultipleObjects(WORKER_COUNT, hThread, TRUE, INFINITE);
	for (auto i = 0; i < WORKER_COUNT; ++i)
	{
		CloseHandle(hThread[i]);
	}

	return 0;
}
