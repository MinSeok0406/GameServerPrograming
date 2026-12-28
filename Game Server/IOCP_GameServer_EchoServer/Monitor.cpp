#include "Monitor.h"
#include "NetworkMonitor.h"
#include <strsafe.h>

Monitor::Monitor()
{
    PdhOpenQuery(NULL, NULL, &_cpuQuery);
    _networkMonitor = new NetworkMonitor;
}

Monitor::~Monitor()
{
    PdhCloseQuery(&_cpuQuery);
    delete _networkMonitor;
}

// 프로세스 이름 넣기
bool Monitor::monitorInit()
{
    PdhAddCounter(_cpuQuery, L"\\Processor(_Total)\\% Processor Time", NULL, &_cpuTotal);
    PdhAddCounter(_cpuQuery, L"\\Processor(_Total)\\% User Time", NULL, &_cpuProcess);
    PdhAddCounter(_cpuQuery, L"\\Process(IOCP_GameServer_EchoServer)\\Private Bytes", NULL, &_processUserMemory);
    PdhAddCounter(_cpuQuery, L"\\Process(IOCP_GameServer_EchoServer)\\Pool Nonpaged Bytes", NULL, &_processNonPagedMemory);
    PdhAddCounter(_cpuQuery, L"\\Memory\\Available Bytes", NULL, &_availableMemory);
    PdhAddCounter(_cpuQuery, L"\\Memory\\Pool Nonpaged Bytes", NULL, &_nonPagedMemory);

    // 네트워크 사용량 측정 코드
    PdhEnumObjectItems(NULL, NULL, L"Network Interface", nullptr, &(_networkMonitor->_dwCounterSize), nullptr,
        &(_networkMonitor->_dwInterfaceSize), PERF_DETAIL_WIZARD, 0);
    
    _networkMonitor->_szCounters = new wchar_t[_networkMonitor->_dwCounterSize];
    _networkMonitor->_szInterfaces = new wchar_t[_networkMonitor->_dwInterfaceSize];

    if (PdhEnumObjectItems(NULL, NULL, L"Network Interface", _networkMonitor->_szCounters, &(_networkMonitor->_dwCounterSize),
        _networkMonitor->_szInterfaces, &(_networkMonitor->_dwInterfaceSize), PERF_DETAIL_WIZARD, 0) != ERROR_SUCCESS)
    {
        delete[] _networkMonitor->_szCounters;
        delete[] _networkMonitor->_szInterfaces;
        return false;
    }

    _networkMonitor->_cnt = 0;
    _networkMonitor->_szCur = _networkMonitor->_szInterfaces;

    for (; *(_networkMonitor->_szCur) != L'\0' && _networkMonitor->_cnt < df_PDH_ETHERNET_MAX;
        _networkMonitor->_szCur += wcslen(_networkMonitor->_szCur) + 1, _networkMonitor->_cnt++)
    {
        int cnt = _networkMonitor->_cnt;
        _networkMonitor->_ethernetStruct[cnt]._bUse = true;
        _networkMonitor->_ethernetStruct[cnt]._szName[0] = L'\0';
        
        wcscpy_s(_networkMonitor->_ethernetStruct[cnt]._szName, _networkMonitor->_szCur);
        
        _networkMonitor->_szQuery[0] = L'\0';
        StringCbPrintf(_networkMonitor->_szQuery, sizeof(wchar_t) * 1024,
            L"\\Network Interface(%s)\\Bytes Received/sec", _networkMonitor->_szCur);
        PdhAddCounter(_cpuQuery, _networkMonitor->_szQuery, NULL, &(_networkMonitor->_ethernetStruct[cnt]._pdh_Counter_Network_RecvBytes));

        _networkMonitor->_szQuery[0] = L'\0';
        StringCbPrintf(_networkMonitor->_szQuery, sizeof(wchar_t) * 1024,
            L"\\Network Interface(%s)\\Bytes Sent/sec", _networkMonitor->_szCur);
        PdhAddCounter(_cpuQuery, _networkMonitor->_szQuery, NULL, &(_networkMonitor->_ethernetStruct[cnt]._pdh_Counter_Network_SendBytes));
    }

    return true;
}

bool Monitor::collectQueryData()
{
    PdhCollectQueryData(_cpuQuery);

    return true;
}

bool Monitor::getQueryData(MONITORTYPE type, PDH_FMT_COUNTERVALUE* counterVal)
{
    switch (type)
    {
    case MONITORTYPE::CPUTOTAL:
        PdhGetFormattedCounterValue(_cpuTotal, PDH_FMT_DOUBLE, NULL, counterVal);
        break;
    case MONITORTYPE::CPUUSER:
        PdhGetFormattedCounterValue(_cpuProcess, PDH_FMT_DOUBLE, NULL, counterVal);
        break;
    case MONITORTYPE::PROCESSUSER:
        PdhGetFormattedCounterValue(_processUserMemory, PDH_FMT_DOUBLE, NULL, counterVal);
        break;
    case MONITORTYPE::PROCESSNONPAGED:
        PdhGetFormattedCounterValue(_processNonPagedMemory, PDH_FMT_DOUBLE, NULL, counterVal);
        break;
    case MONITORTYPE::MEMORYAVAIL:
        PdhGetFormattedCounterValue(_availableMemory, PDH_FMT_DOUBLE, NULL, counterVal);
        break;
    case MONITORTYPE::MEMORYNONPAGED:
        PdhGetFormattedCounterValue(_nonPagedMemory, PDH_FMT_DOUBLE, NULL, counterVal);
        break;
    }

    return true;
}

bool Monitor::getNetworkMonitor(double& recvBytes, double& sendBytes)
{
    PDH_FMT_COUNTERVALUE counterVal;
    
    for (auto i = 0; i < df_PDH_ETHERNET_MAX; ++i)
    {
        if (_networkMonitor->_ethernetStruct[i]._bUse)
        {
            auto status = PdhGetFormattedCounterValue(_networkMonitor->_ethernetStruct[i]._pdh_Counter_Network_RecvBytes,
                                                      PDH_FMT_DOUBLE, NULL, &counterVal);
            if (status == 0)
            {
                _networkMonitor->_pdh_value_Network_RecvBytes += counterVal.doubleValue;
            }

            status = PdhGetFormattedCounterValue(_networkMonitor->_ethernetStruct[i]._pdh_Counter_Network_SendBytes,
                PDH_FMT_DOUBLE, NULL, &counterVal);
            if (status == 0)
            {
                _networkMonitor->_pdh_value_Network_SendBytes += counterVal.doubleValue;
            }
        }
    }

    recvBytes = _networkMonitor->_pdh_value_Network_RecvBytes;
    sendBytes = _networkMonitor->_pdh_value_Network_SendBytes;

    _networkMonitor->_pdh_value_Network_RecvBytes = 0;
    _networkMonitor->_pdh_value_Network_SendBytes = 0;

    return true;
}