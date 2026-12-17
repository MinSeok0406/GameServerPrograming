#include "LanServer.h"
#include "Monitor.h"
#include <iostream>
#include <process.h>
using namespace std;

#pragma comment(lib, "Winmm.lib")
#pragma comment(lib, "Ws2_32.lib")

#define SERVERPORT 6000

long sessionCount = 0;
uint64_t acceptCount = 0;
uint64_t acceptCountTotal = 0;

class Contents : public LanServer
{
public:
    Contents() = default;
    ~Contents() = default;

    // LanServer을(를) 통해 상속됨
    bool OnConnectionRequest(const wchar_t* ip, uint16_t port) override
    {

        return true;
    }

    void OnAccept(uint64_t sessionID, const wchar_t* ip, uint16_t port) override
    {
        InterlockedIncrement(&sessionCount);
        SerializationBuffer* packet = allocPacket();

        short header = sizeof(int64_t);
        int64_t data = 0x7fffffffffffffff;

        *packet << header;
        *packet << data;

        sendPacket(sessionID, packet);
    }

    void OnRelease(uint64_t sessionID) override
    {
        InterlockedDecrement(&sessionCount);
    }

    void OnRecv(uint64_t sessionID, SerializationBuffer* packet) override
    {
        SerializationBuffer* echo = allocPacket();
        echo->putData(packet->getBufferPtr(), packet->getDataSize());
        sendPacket(sessionID, echo);
    }

private:
};

Contents server;
Monitor monitor;

uint32_t WINAPI monitorThread(LPVOID param);

int wmain()
{
    timeBeginPeriod(1);

    SYSTEM_INFO si;
    GetSystemInfo(&si);

    monitor.monitorInit();
    monitor.collectQueryData();

    HANDLE hThread;
    hThread = (HANDLE)_beginthreadex(NULL, 0, monitorThread, NULL, 0, NULL);

    if (!server.Start(SERVERPORT, 6, true, si.dwNumberOfProcessors, 20000))
    {
        return 1;
    }

    server.Update();
    server.Stop();
    CloseHandle(hThread);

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

        auto ret = InterlockedExchange64((long long*)&acceptCount, 0);
        acceptCountTotal += ret;
        wprintf(L"Accept TPS : %llu / AcceptCountTotal : %llu\n", ret, acceptCountTotal);

        wprintf(L"SessionCount : %ld\n", sessionCount);

        wprintf(L"\n\n");
    }

    return 0;
}
