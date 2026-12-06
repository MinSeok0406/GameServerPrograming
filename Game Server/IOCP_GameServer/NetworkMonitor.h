#pragma once
#include <Pdh.h>

#pragma comment(lib, "Pdh.lib")

#define df_PDH_ETHERNET_MAX 8

class NetworkMonitor
{
public:

    NetworkMonitor();
    ~NetworkMonitor();
    
    struct Ethernet
    {
        bool _bUse;
        wchar_t _szName[128];
        PDH_HCOUNTER _pdh_Counter_Network_RecvBytes;
        PDH_HCOUNTER _pdh_Counter_Network_SendBytes;
    };

    Ethernet _ethernetStruct[df_PDH_ETHERNET_MAX];  // 랜카드 별 PDH 정보
    double _pdh_value_Network_RecvBytes;            // 총 Recv Bytes 모든 이더넷의 Recv 수치 합산
    double _pdh_value_Network_SendBytes;            // 총 Send Bytes 모든 이더넷의 Send 수치 합산

    int _cnt;
    bool _bErr;
    wchar_t* _szCur;
    wchar_t* _szCounters;
    wchar_t* _szInterfaces;
    unsigned long _dwCounterSize;
    unsigned long _dwInterfaceSize;
    wchar_t _szQuery[1024];
};