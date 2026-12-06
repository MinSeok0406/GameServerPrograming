#include "ServerMonitor.h"
#include "Monitor.h"
#include "Log.h"
#include <process.h>
#include <strsafe.h>
#include <cstdio>
#include <cstdarg>
#include <cerrno>

#pragma comment(lib, "Winmm.lib")

st_SERVER_MONITOR g_serverMonitor;
Monitor g_monitor;					// 시스템 모니터링 (PDH)

static HANDLE g_monitorThread = nullptr;
static HANDLE g_monitorExitEvent = nullptr;

unsigned int WINAPI monitorThread(LPVOID param);

const WCHAR* disconnectReasonName(int reason)
{
	switch (reason)
	{
	case dfDISCONNECT_CLOSED:		return L"closed";
	case dfDISCONNECT_RECV_ERROR:	return L"recvErr";
	case dfDISCONNECT_SEND_ERROR:	return L"sendErr";
	case dfDISCONNECT_RECVQ_FULL:	return L"recvQFull";
	case dfDISCONNECT_SENDQ_FULL:	return L"sendQFull";
	case dfDISCONNECT_BAD_CODE:		return L"badCode";
	case dfDISCONNECT_BAD_PACKET:	return L"badPacket";
	case dfDISCONNECT_TIMEOUT:		return L"timeout";
	case dfDISCONNECT_DEAD:			return L"dead";
	case dfDISCONNECT_SHUTDOWN:		return L"shutdown";
	default:						return L"?";
	}
}

bool serverMonitorStart()
{
	g_monitorExitEvent = CreateEvent(nullptr, TRUE, FALSE, nullptr);
	if (g_monitorExitEvent == nullptr)
	{
		_LOG(dfLOG_LEVEL_SYSTEM, L"CreateEvent : %d", GetLastError());
		return false;
	}
	
	g_monitorThread = (HANDLE)_beginthreadex(nullptr, 0, monitorThread, nullptr, 0, nullptr);
	if (g_monitorThread == nullptr)
	{
		_LOG(dfLOG_LEVEL_SYSTEM, L"_beginthreadex : %d", errno);
		CloseHandle(g_monitorExitEvent);
		return false;
	}

	return true;
}

bool serverMonitorStop()
{
	if (g_monitorThread == nullptr)
	{
		return false;
	}

	SetEvent(g_monitorExitEvent);
	WaitForSingleObject(g_monitorThread, INFINITE);

	CloseHandle(g_monitorThread);
	CloseHandle(g_monitorExitEvent);

	return true;
}

bool updateMonitorMax(volatile long* target, long value)
{
	long current = *target;
	while (value > current)
	{
		long prev = InterlockedCompareExchange(target, value, current);
		if (prev == current)
		{
			break;
		}
		current = prev;
	}

	return true;
}

//---------------------------------------------------------------
// 모니터 스레드
//---------------------------------------------------------------

struct st_MONITOR_SNAPSHOT
{
	unsigned long long _loop;
	unsigned long long _frame;
	unsigned long long _accept;
	unsigned long long _recvPacket;
	unsigned long long _sendPacket;
	unsigned long long _sync;
	unsigned long long _disconnect[dfDISCONNECT_MAX];
};

bool takeSnapshot(st_MONITOR_SNAPSHOT* snapshot)
{
	snapshot->_loop = g_serverMonitor._totalLoop;
	snapshot->_frame = g_serverMonitor._totalFrame;
	snapshot->_accept = g_serverMonitor._totalAccept;
	snapshot->_recvPacket = g_serverMonitor._totalRecvPacket;
	snapshot->_sendPacket = g_serverMonitor._totalSendPacket;
	snapshot->_sync = g_serverMonitor._totalSync;
	for (int i = 0; i < dfDISCONNECT_MAX; ++i)
	{
		snapshot->_disconnect[i] = g_serverMonitor._totalDisconnect[i];
	}

	return true;
}

double getCounter(MONITORTYPE type)
{
	PDH_FMT_COUNTERVALUE counterVal;
	memset(&counterVal, 0, sizeof(counterVal));
	g_monitor.getQueryData(type, &counterVal);
	return counterVal.doubleValue;
}

// 출력할 내용을 버퍼 하나에 이어 붙인다 (마지막에 한 번에 출력 → 메인 스레드 로그와 섞이지 않음)
void appendText(wchar_t** end, size_t* remain, const wchar_t* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	StringCchVPrintfExW(*end, *remain, end, remain, 0, fmt, args);
	va_end(args);
}

unsigned int __stdcall monitorThread(LPVOID param)
{
	if (!g_monitor.monitorInit())
	{
		wprintf(L"[Monitor] monitorInit failed (network counter)\n");
	}
	g_monitor.collectQueryData();

	const unsigned int startTick = timeGetTime();
	const double MB = 1024.0 * 1024.0;

	st_MONITOR_SNAPSHOT prev;
	st_MONITOR_SNAPSHOT cur;
	takeSnapshot(&prev);

	while (WaitForSingleObject(g_monitorExitEvent, 1000) == WAIT_TIMEOUT)
	{
		takeSnapshot(&cur);
		const long maxDeltaTime = InterlockedExchange(&g_serverMonitor._maxDeltaTime, 0);
		const long maxSendQUse = InterlockedExchange(&g_serverMonitor._maxSendQUse, 0);
		const unsigned int sessionCount = g_serverMonitor._sessionCount;
		const unsigned int characterCount = g_serverMonitor._characterCount;

		unsigned long long serverKick = 0;
		for (int i = dfDISCONNECT_RECVQ_FULL; i <= dfDISCONNECT_TIMEOUT; ++i)
		{
			serverKick += cur._disconnect[i];
		}

		// 시스템 값 (PDH)
		g_monitor.collectQueryData();
		double recvBytes = 0.0;
		double sendBytes = 0.0;
		g_monitor.getNetworkMonitor(recvBytes, sendBytes);

		const unsigned int upSec = (unsigned int)(timeGetTime() - serverKick) / 1000;

		wchar_t text[4 * 1024];
		wchar_t* end = text;
		size_t remain = _countof(text);

		appendText(&end, &remain, L"\n=============== TCPFighter Server [%02u:%02u:%02u] ===============\n",
			upSec / 3600, (upSec / 60) % 60, upSec % 60);
		appendText(&end, &remain, L" Loop/s     : %-10llu  Update/s  : %llu  (max delta %ld ms)\n",
			cur._loop - prev._loop, cur._frame - prev._frame, maxDeltaTime);
		appendText(&end, &remain, L" Session    : %-10u  Character : %u\n", sessionCount, characterCount);
		appendText(&end, &remain, L" Accept/s   : %-10llu  (total %llu)\n", cur._accept - prev._accept, cur._accept);
		appendText(&end, &remain, L" RecvPkt/s  : %-10llu  SendPkt/s : %-10llu  Sync/s : %llu\n",
			cur._recvPacket - prev._recvPacket, cur._sendPacket - prev._sendPacket, cur._sync - prev._sync);
		appendText(&end, &remain, L" SendQ max  : %ld bytes\n", maxSendQUse);

		appendText(&end, &remain, L" Disconnect/s:");
		for (int i = 0; i < dfDISCONNECT_MAX; ++i)
		{
			appendText(&end, &remain, L" %s %llu", disconnectReasonName(i), cur._disconnect[i] - prev._disconnect[i]);
		}
		appendText(&end, &remain, L"\n");
		appendText(&end, &remain, L" Server kick (total, dead excluded) : %llu\n", serverKick);

		appendText(&end, &remain, L" ----------------------------------------------------------------\n");
		appendText(&end, &remain, L" CPU(system): total %.1f%%  user %.1f%%\n",
			getCounter(MONITORTYPE::CPUTOTAL), getCounter(MONITORTYPE::CPUUSER));
		appendText(&end, &remain, L" Process(MMOTCPFighter_Server) : private %.1f MB  nonpaged %.1f MB\n",
			getCounter(MONITORTYPE::PROCESSUSER) / MB, getCounter(MONITORTYPE::PROCESSNONPAGED) / MB);
		appendText(&end, &remain, L" Memory     : available %.1f MB  nonpaged %.1f MB\n",
			getCounter(MONITORTYPE::MEMORYAVAIL) / MB, getCounter(MONITORTYPE::MEMORYNONPAGED) / MB);
		appendText(&end, &remain, L" Network    : recv %.1f KB/s  send %.1f KB/s\n", recvBytes / 1024.0, sendBytes / 1024.0);
		appendText(&end, &remain, L" LogLevel   : %s\n", logLevelName(g_logLevel));

		fputws(text, stdout);

		prev = cur;
	}

	return 0;
}
