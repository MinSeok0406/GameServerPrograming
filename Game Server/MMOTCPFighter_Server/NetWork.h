#pragma once
#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>
#include "Protocol.h"

//---------------------------------------------------------------
// 네트워크부
//---------------------------------------------------------------
#define dfACCEPT_LIMIT                  100

struct st_SESSION
{
    SOCKET          _socket;
    unsigned int    _dwSessionID;
    wchar_t         _ip[INET_ADDRSTRLEN];
    unsigned short  _port;
    RingBuffer      _recvQ { RECVBUFSIZE };
    RingBuffer      _sendQ { SENDBUFSIZE };
    unsigned int    _dwLastRecvTime;
    bool            _bDisconnect;
};

bool netStartUp();		// 윈속 초기화, 리슨 소켓 생성 및 listen
bool netCleanUp();		// 전체 세션 / 리슨 소켓 정리, 윈속 정리
bool netIOProcess();	

// 끊김 표시
bool fdisconnect(st_SESSION* session, int reason);

// 패킷 송신 (SendQ 에 넣기)
bool sendPacket_Unicast(st_SESSION* session, SerializationBuffer* packet);