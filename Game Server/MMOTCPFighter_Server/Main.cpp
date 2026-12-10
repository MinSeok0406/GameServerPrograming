//---------------------------------------------------------------
// MMO TCPFighter Server
//
// C 스타일 / select 모델 / 단일 스레드
//
// include 순서 주의: WinSock2.h 가 Windows.h 보다 먼저 와야 한다.
// (Windows.h 가 먼저 오면 구버전 winsock.h 와 충돌)
// Windows.h 만 include 하는 헤더(CrashDump.h 등)는 맨 뒤에 둔다.
//---------------------------------------------------------------
#include <WinSock2.h>
#include <Windows.h>
#include <conio.h>
#include <locale.h>
#include <cstdio>

#include "Protocol.h"
#include "GameDefine.h"
#include "Log.h"
#include "ServerMonitor.h"
#include "Network.h"
#include "Contents.h"
#include "Profile.h"
#include "CrashDump.h"

#pragma comment(lib, "Winmm.lib")

// 크래시 발생 시 덤프 저장. 전역 객체라 main 보다 먼저 핸들러가 등록된다.
CrashDump g_crashDump;

// 메인 루프는 이 변수를 늘 검사하면서 서버가 꺼지는 순간을 감지한다.
bool g_shutdown = false;

static void ServerControl();
static void saveProfile();

int wmain(int argc, WCHAR* argv[])
{
	setlocale(LC_ALL, "korean");			// wprintf 한글 출력
	timeBeginPeriod(1);						// 타이머 해상도 높이기

	logInit(L"TCPFighter");
	_LOG(dfLOG_LEVEL_SYSTEM, L"Server Start");

	// LoadData();							// 설정 / 게임 데이터 로딩 (지금은 GameDefine.h 상수 사용)

	// 컨텐츠 초기화 (접속을 받기 전에)
	contentsInit();

	if (!netStartUp())						// 네트워크 초기화, 리슨 소켓 생성 및 listen
	{
		_LOG(dfLOG_LEVEL_SYSTEM, L"netStartUp failed. Server Stop");
		logRelease();
		timeEndPeriod(1);
		return 1;
	}

	// 모니터 스레드 시작 (실패해도 서버는 계속 동작)
	if (!serverMonitorStart())
	{
		_LOG(dfLOG_LEVEL_SYSTEM, L"serverMonitorStart failed. Run without monitor");
	}

	_LOG(dfLOG_LEVEL_SYSTEM, L"Press U : Control Unlock");

	while (!g_shutdown)
	{
		PRO_BEGIN(L"Loop");

		PRO_BEGIN(L"NetIO");
		netIOProcess();						// 네트워크 송수신 처리
		PRO_END(L"NetIO");

		Update();							// 게임 로직 업데이트 (25fps)

		ServerControl();					// 키보드 입력을 통한 서버 제어

		PRO_END(L"Loop");

		++g_serverMonitor._totalLoop;
	}

	//-----------------------------------------------------------
	// 서버 종료
	// 서버는 함부로 종료해도 안 된다. 저장할 데이터나 마무리 작업이
	// 모두 끝났는지 확인한 뒤에 꺼야 한다. (지금은 저장할 데이터 없음)
	//-----------------------------------------------------------
	_LOG(dfLOG_LEVEL_SYSTEM, L"Server Shutdown...");

	serverMonitorStop();
	netCleanUp();

	_LOG(dfLOG_LEVEL_SYSTEM, L"Server Stop");
	logRelease();
	timeEndPeriod(1);
	return 0;
}

//---------------------------------------------------------------
// 키보드로 서버 제어 (개발, 디버깅, 긴급 상황용)
//
//   U : 컨트롤 Unlock        L : 컨트롤 Lock
//   Q : 서버 종료            (Unlock 상태에서만)
//   1 / 2 / 3 : 로그 레벨 DEBUG / ERROR / SYSTEM  (Unlock 상태에서만)
//---------------------------------------------------------------
static void ServerControl()
{
	static bool controlMode = false;

	if (!_kbhit())
	{
		return;
	}

	WCHAR controlKey = _getwch();

	// 키보드 제어 허용
	if (L'u' == controlKey || L'U' == controlKey)
	{
		controlMode = true;

		wprintf(L"Control Mode : Press Q - Quit\n");
		wprintf(L"Control Mode : Press L - Key Lock\n");
		wprintf(L"Control Mode : Press 1 / 2 / 3 - LogLevel DEBUG / ERROR / SYSTEM\n");
		wprintf(L"Control Mode : Press S - Sector Check\n");
		wprintf(L"Control Mode : Press P - Profile Save / R - Profile Reset\n");
		return;
	}

	if (!controlMode)
	{
		return;
	}

	switch (controlKey)
	{
		// 키보드 제어 잠금
	case L'l':
	case L'L':
		wprintf(L"Control Lock..! Press U - Control Unlock\n");
		controlMode = false;
		break;

		// 서버 종료
	case L'q':
	case L'Q':
		g_shutdown = true;
		break;

		// 로그 레벨 변경
	case L'1':
		g_logLevel = dfLOG_LEVEL_DEBUG;
		wprintf(L"LogLevel : DEBUG\n");
		break;
	case L'2':
		g_logLevel = dfLOG_LEVEL_ERROR;
		wprintf(L"LogLevel : ERROR\n");
		break;
	case L'3':
		g_logLevel = dfLOG_LEVEL_SYSTEM;
		wprintf(L"LogLevel : SYSTEM\n");
		break;

	// 섹터 검증 (메인 스레드에서 실행되므로 섹터를 바꾸는 코드와 겹치지 않음)
	case L's':
	case L'S':
		checkSectors();
		break;

		// 프로파일 (측정도 저장도 메인 스레드라 값이 바뀌는 도중에 읽는 일이 없음)
	case L'p':
	case L'P':
		saveProfile();
		break;
	case L'r':
	case L'R':
		ProfileReset();
		_LOG(dfLOG_LEVEL_SYSTEM, L"Profile Reset");
		break;
	}
}

//---------------------------------------------------------------
// 프로파일 저장 : Profile_YYYYMMDD_HHMMSS.txt
//---------------------------------------------------------------
static void saveProfile()
{
	SYSTEMTIME st;
	GetLocalTime(&st);

	wchar_t szFileName[64];
	swprintf_s(szFileName, _countof(szFileName), L"Profile_%04d%02d%02d_%02d%02d%02d.txt",
		st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

	LARGE_INTEGER freq;
	LARGE_INTEGER start;
	LARGE_INTEGER end;
	QueryPerformanceFrequency(&freq);
	QueryPerformanceCounter(&start);

	ProfileDataOutText(szFileName);

	QueryPerformanceCounter(&end);
	_LOG(dfLOG_LEVEL_SYSTEM, L"Profile Save : %s (%.2lf ms)",
		szFileName, (double)(end.QuadPart - start.QuadPart) * 1000.0 / freq.QuadPart);
}