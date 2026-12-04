#include "Monitor.h"
#include "Log.h"
#include "CpuUsage.h"
#include <Psapi.h>
#include <cstdio>
#include <cstring>

#pragma comment(lib, "Winmm.lib")
#pragma comment(lib, "Psapi.lib")

st_MONITOR g_monitor;
CpuUsage g_cpuUsage;

static unsigned int g_startTick;
static unsigned int g_lastTick;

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

void monitorInit()
{
	memset(&g_monitor, 0, sizeof(g_monitor));
	g_startTick = timeGetTime();
	g_lastTick = g_startTick;
}

void Monitor()
{
	const unsigned int now = timeGetTime();
	if (now - g_lastTick < 1000)
	{
		return;
	}
	g_lastTick = now;

	// 누적 반영
	g_monitor._totalAccept += g_monitor._acceptCount;
	for (int i = 0; i < dfDISCONNECT_MAX; ++i)
	{
		g_monitor._totalDisconnect[i] += g_monitor._disconnect[i];
	}

	// 서버가 끊은 수 (클라이언트 종료 / 송수신 오류 / 사망 / 서버 종료 제외)
	unsigned long long serverKick = 0;
	for (int i = dfDISCONNECT_RECVQ_FULL; i <= dfDISCONNECT_TIMEOUT; ++i)
	{
		serverKick += g_monitor._totalDisconnect[i];
	}

	// CPU / 메모리
	g_cpuUsage.updateCpuTime();

	PROCESS_MEMORY_COUNTERS_EX memoryCounters;
	memset(&memoryCounters, 0, sizeof(memoryCounters));
	GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&memoryCounters, sizeof(memoryCounters));

	const unsigned int upSec = (now - g_startTick) / 1000;

	wprintf(L"\n=============== TCPFighter Server [%02u:%02u:%02u] ===============\n",
		upSec / 3600, (upSec / 60) % 60, upSec % 60);
	wprintf(L" Loop/s     : %-10u  Update/s  : %u  (max delta %u ms)\n",
		g_monitor._loopCount, g_monitor._frameCount, g_monitor._maxDeltaTime);
	wprintf(L" Session    : %-10u  Character : %u\n",
		g_monitor._sessionCount, g_monitor._characterCount);
	wprintf(L" Accept/s   : %-10u  (total %llu)\n",
		g_monitor._acceptCount, g_monitor._totalAccept);
	wprintf(L" RecvPkt/s  : %-10u  SendPkt/s : %-10u  Sync/s : %u\n",
		g_monitor._recvPacketCount, g_monitor._sendPacketCount, g_monitor._syncCount);
	wprintf(L" SendQ max  : %u bytes\n", g_monitor._maxSendQUse);

	wprintf(L" Disconnect/s:");
	for (int i = 0; i < dfDISCONNECT_MAX; ++i)
	{
		wprintf(L" %s %u", disconnectReasonName(i), g_monitor._disconnect[i]);
	}
	wprintf(L"\n");
	wprintf(L" Server kick (total, dead excluded) : %llu\n", serverKick);

	wprintf(L" CPU        : process %.1f%% (user %.1f / kernel %.1f)  system %.1f%%\n",
		g_cpuUsage.processTotal(), g_cpuUsage.processUser(), g_cpuUsage.processKernel(),
		g_cpuUsage.processorTotal());
	wprintf(L" Memory     : private %.1f MB\n", memoryCounters.PrivateUsage / (1024.0 * 1024.0));
	wprintf(L" LogLevel   : %s\n", logLevelName(g_logLevel));

	// 1초 값 초기화 (현재 값 / 누적 값은 유지)
	g_monitor._loopCount = 0;
	g_monitor._frameCount = 0;
	g_monitor._maxDeltaTime = 0;
	g_monitor._acceptCount = 0;
	g_monitor._recvPacketCount = 0;
	g_monitor._sendPacketCount = 0;
	g_monitor._syncCount = 0;
	g_monitor._maxSendQUse = 0;
	memset(g_monitor._disconnect, 0, sizeof(g_monitor._disconnect));
}
