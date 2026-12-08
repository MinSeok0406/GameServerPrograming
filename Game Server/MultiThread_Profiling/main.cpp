#include <cstdlib>
#include <ctime>
#include <Windows.h>

#define PROFILE				// 권장: 프로젝트 설정의 전처리기 정의로 옮기기
#include "Profile.h"

#pragma comment(lib, "winmm.lib")

void TestSleep()
{
	PRO_BEGIN(L"Sleep");
	Sleep((rand() % 10) + 10);			// 10 ~ 19ms
	PRO_END(L"Sleep");
}

void TestBusy()
{
	PRO_BEGIN(L"Busy");
	volatile __int64 sum = 0;
	for (int i = 0; i < 100000; ++i)
		sum += i;
	PRO_END(L"Busy");
}

void TestEmpty()					// 프로파일러 자체 오버헤드 측정용
{
	PRO_BEGIN(L"Empty");
	PRO_END(L"Empty");
}

int wmain()
{
	timeBeginPeriod(1);
	srand((unsigned int)time(nullptr));

	for (int i = 0; i < 100; ++i)
	{
		PRO_BEGIN(L"Loop");			// 서로 다른 태그끼리의 중첩은 정상 동작
		TestSleep();
		TestBusy();
		TestEmpty();
		PRO_END(L"Loop");
	}

	ProfileDataOutText(L"profile.txt");

	timeEndPeriod(1);
	return 0;
}
