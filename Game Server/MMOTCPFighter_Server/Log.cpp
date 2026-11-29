#include "Log.h"

int		g_logLevel = dfLOG_LEVEL_ERROR;
WCHAR	g_logBuff[1024];

static FILE* g_logFile = nullptr;

const WCHAR* logLevelName(int logLevel)
{
	switch (logLevel)
	{
	case dfLOG_LEVEL_DEBUG:		return L"DEBUG";
	case dfLOG_LEVEL_ERROR:		return L"ERROR";
	case dfLOG_LEVEL_SYSTEM:	return L"SYSTEM";
	default:					return L"?";
	}
}

void logInit(const WCHAR* filePrefix)
{
	SYSTEMTIME now;
	GetLocalTime(&now);

	WCHAR fileName[MAX_PATH];
	swprintf_s(fileName, _countof(fileName), L"%s_%04d%02d%02d_%02d%02d%02d.txt",
		filePrefix, now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);

	// 한글이 깨지지 않도록 UTF-16 으로 저장
	if (_wfopen_s(&g_logFile, fileName, L"a, ccs=UTF-16LE") != 0)
	{
		g_logFile = nullptr;
		wprintf(L"[LOG] log file open failed : %s\n", fileName);
	}
}

void logRelease()
{
	if (g_logFile != nullptr)
	{
		fclose(g_logFile);
		g_logFile = nullptr;
	}
}

void Log(const WCHAR* string, int logLevel)
{
	SYSTEMTIME now;
	GetLocalTime(&now);

	WCHAR line[1100];
	swprintf_s(line, _countof(line), L"[%02d:%02d:%02d.%03d][%-6s] %s\n",
		now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, logLevelName(logLevel), string);

	fputws(line, stdout);

	// 파일은 ERROR 이상만. 서버가 죽어도 남도록 매번 flush
	if (g_logFile != nullptr && logLevel >= dfLOG_LEVEL_ERROR)
	{
		fputws(line, g_logFile);
		fflush(g_logFile);
	}
}
