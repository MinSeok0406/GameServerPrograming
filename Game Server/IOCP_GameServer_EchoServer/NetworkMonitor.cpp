#include "NetworkMonitor.h"

NetworkMonitor::NetworkMonitor() : _cnt(0), _bErr(false), _szCur(nullptr), _szCounters(nullptr),
 _szInterfaces(nullptr), _dwCounterSize(0), _dwInterfaceSize(0), _pdh_value_Network_RecvBytes(0.0), _pdh_value_Network_SendBytes(0.0)
{
    for (auto i = 0; i < df_PDH_ETHERNET_MAX; ++i)
    {
        memset(&_ethernetStruct[i], 0, sizeof(_ethernetStruct[i]));
    }

    memset(_szQuery, 0, sizeof(_szQuery));
}

NetworkMonitor::~NetworkMonitor()
{}
