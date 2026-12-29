#include "ChatServer.h"
#include "Monitor.h"
#include <iostream>
#include <process.h>
using namespace std;

#pragma comment(lib, "Winmm.lib")
#pragma comment(lib, "Ws2_32.lib")

#define SERVERPORT 6000

ChatServer server;
Monitor monitor;

uint32_t WINAPI monitorThread(LPVOID param);

int wmain()
{
    setlocale(LC_ALL, "");
    timeBeginPeriod(1);

    SYSTEM_INFO si;
    GetSystemInfo(&si);

    monitor.monitorInit();
    monitor.collectQueryData();

    HANDLE hThread;
    hThread = (HANDLE)_beginthreadex(NULL, 0, monitorThread, NULL, 0, NULL);
    CloseHandle(hThread);

    if (!server.Start(SERVERPORT, 6, true, si.dwNumberOfProcessors, 20000))
    {
        return 1;
    }

    server.Update();
    server.Stop();

    return 0;
}

uint32_t monitorThread(LPVOID param)
{
    double recvBytes = 0;
    double sendBytes = 0;

    while (1)
    { 
        Sleep(1000);

        monitor.collectQueryData();

        PDH_FMT_COUNTERVALUE counterVal;
        monitor.getQueryData(MONITORTYPE::CPUTOTAL, &counterVal);
        wprintf(L"CPU Total : %f%%\n", counterVal.doubleValue);

        monitor.getQueryData(MONITORTYPE::CPUUSER, &counterVal);
        wprintf(L"CPU User : %f%%\n", counterVal.doubleValue);

        monitor.getQueryData(MONITORTYPE::PROCESSUSER, &counterVal);
        wprintf(L"Process User : %f%%\n", counterVal.doubleValue);

        monitor.getQueryData(MONITORTYPE::PROCESSNONPAGED, &counterVal);
        wprintf(L"Process NonPaged : %f%%\n", counterVal.doubleValue);

        monitor.getQueryData(MONITORTYPE::MEMORYAVAIL, &counterVal);
        wprintf(L"Memory Avail : %f%%\n", counterVal.doubleValue);

        monitor.getQueryData(MONITORTYPE::MEMORYNONPAGED, &counterVal);
        wprintf(L"Memory NonPaged : %f%%\n", counterVal.doubleValue);

        monitor.getNetworkMonitor(recvBytes, sendBytes);
        wprintf(L"recvBytes : %f \t sendBytes : %f\n", recvBytes, sendBytes);

        auto ret = InterlockedExchange64((long long*)&server.acceptCount, 0);
        server.acceptCountTotal += ret;
        wprintf(L"Accept TPS : %llu / AcceptCountTotal : %llu\n", ret, server.acceptCountTotal);

        wprintf(L"ConnectCount : %ld\n", server.connectCount);
        wprintf(L"PlayerCount : %ld\n", server.getPlayerCount());

        wprintf(L"\n\n");
    }

    return 0;
}
