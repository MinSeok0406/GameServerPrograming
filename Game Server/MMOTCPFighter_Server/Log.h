#pragma once
#include <WinSock2.h>
#include <Windows.h>
#include <cstdio>		// _snwprintf_s (매크로를 쓰는 모든 파일에서 필요)
#include <cwchar>

//---------------------------------------------------------------
// 로그
//
// g_logLevel 이상인 로그만 출력된다.
//   - 콘솔 : 출력 대상 전부
//   - 파일 : ERROR 이상만 (부하 테스트 중 원인 추적용)
//
// 나중에 로그 클래스(가변인자 함수)로 바꿀 예정. 지금은 문서대로 매크로 사용.
//---------------------------------------------------------------
#define dfLOG_LEVEL_DEBUG		0
#define dfLOG_LEVEL_ERROR		1
#define dfLOG_LEVEL_SYSTEM		2

extern int		g_logLevel;				// 출력.저장 대상의 로그 레벨
extern WCHAR	g_logBuff[1024];		// 로그 저장시 필요한 임시 버퍼

void logInit(const WCHAR* filePrefix);	// 로그 파일 열기 (<filePrefix>_YYYYMMDD_HHMMSS.txt)
void logRelease();
void Log(const WCHAR* string, int logLevel);
const WCHAR* logLevelName(int logLevel);

//---------------------------------------------------------------
// do ~ while(0) : if / else 사이에서 매크로를 써도 문법이 깨지지 않게
// _TRUNCATE      : 버퍼보다 길면 잘라서 넣음 (버퍼 넘침 방지)
//---------------------------------------------------------------
#define _LOG(logLevel, fmt, ...)												\
do {																			\
	if (g_logLevel <= (logLevel))												\
	{																			\
		_snwprintf_s(g_logBuff, _countof(g_logBuff), _TRUNCATE,				\
			fmt, ##__VA_ARGS__);												\
		Log(g_logBuff, (logLevel));												\
	}																			\
} while (0)
