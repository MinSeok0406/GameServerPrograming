#pragma once
#include <Pdh.h>

#pragma comment(lib, "Pdh.lib")

enum class MONITORTYPE
{
    CPUTOTAL,
    CPUUSER,
    PROCESSUSER,
    PROCESSNONPAGED,
    MEMORYAVAIL,
    MEMORYNONPAGED
};

class NetworkMonitor;

class Monitor
{
public:
    Monitor();
    ~Monitor();

    bool monitorInit();
    bool collectQueryData();
    bool getQueryData(MONITORTYPE type, PDH_FMT_COUNTERVALUE* counterVal);
    bool getNetworkMonitor(double& recvBytes, double& sendBytes);

private:
    // 하드웨어 및 논리적 메모리 사용량 모니터링
    PDH_HQUERY _cpuQuery;
    PDH_HCOUNTER _cpuTotal;
    PDH_HCOUNTER _cpuProcess;
    PDH_HCOUNTER _processUserMemory;
    PDH_HCOUNTER _processNonPagedMemory;
    PDH_HCOUNTER _availableMemory;
    PDH_HCOUNTER _nonPagedMemory;

    // 네트워크 사용량 모니터링
    NetworkMonitor* _networkMonitor;
};