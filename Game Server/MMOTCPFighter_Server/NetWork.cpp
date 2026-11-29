#include "Network.h"
#include "GameDefine.h"
#include "Log.h"
#include <cstring>

#pragma comment(lib, "Ws2_32.lib")

static SOCKET g_listenSocket = INVALID_SOCKET;

bool netStartUp()
{
	WSADATA wsa;
	int startRet = WSAStartup(MAKEWORD(2, 2), &wsa);
	if (startRet != 0)
	{
		_LOG(dfLOG_LEVEL_SYSTEM, L"WSAStartup : %d", startRet);
		return false;
	}

	g_listenSocket = socket(AF_INET, SOCK_STREAM, 0);
	if (g_listenSocket == INVALID_SOCKET)
	{
		_LOG(dfLOG_LEVEL_SYSTEM, L"socket : %d", WSAGetLastError());
		WSACleanup();
		return false;
	}

	//-----------------------------------------------------------
	// LINGER {1, 0} : closesocket 시 RST 로 바로 정리 → 서버에 TIME_WAIT 가 쌓이지 않음.
	// accept 로 만들어지는 소켓은 리슨 소켓의 옵션을 물려받는다.
	//-----------------------------------------------------------
	LINGER linger;
	linger.l_onoff = 1;
	linger.l_linger = 0;
	int optRet = setsockopt(g_listenSocket, SOL_SOCKET, SO_LINGER, (const char*)&linger, sizeof(linger));
	if (optRet == SOCKET_ERROR)
	{
		_LOG(dfLOG_LEVEL_SYSTEM, L"setsockopt(SO_LINGER) : %d", WSAGetLastError());
		netCleanUp();
		return false;
	}

	int newSize = 0;
	setsockopt(g_listenSocket, SOL_SOCKET, SO_SNDBUF, (const char*)&newSize, sizeof(newSize));
	setsockopt(g_listenSocket, SOL_SOCKET, SO_RCVBUF, (const char*)&newSize, sizeof(newSize));

	SOCKADDR_IN serveraddr;
	memset(&serveraddr, 0, sizeof(serveraddr));
	serveraddr.sin_family = AF_INET;
	serveraddr.sin_addr.s_addr = htonl(INADDR_ANY);
	serveraddr.sin_port = htons(SERVERPORT);

	int bindRet = bind(g_listenSocket, (SOCKADDR*)&serveraddr, sizeof(serveraddr));
	if (bindRet == SOCKET_ERROR)
	{
		_LOG(dfLOG_LEVEL_SYSTEM, L"bind : %d (port %d)", WSAGetLastError(), SERVERPORT);
		netCleanUp();
		return false;
	}

	// 논블로킹 : accept 로 만들어지는 소켓도 논블로킹을 물려받는다
	u_long mode = 1;
	int ioctRet = ioctlsocket(g_listenSocket, FIONBIO, &mode);
	if (ioctRet == SOCKET_ERROR)
	{
		_LOG(dfLOG_LEVEL_SYSTEM, L"ioctlsocket : %d", WSAGetLastError());
		netCleanUp();
		return false;
	}

	// 대량 접속 대비 backlog 확대 (SOMAXCONN_HINT 는 200 ~ 65535 로 맞춰짐)
	int listenRet = listen(g_listenSocket, SOMAXCONN_HINT(65535));
	if (listenRet == SOCKET_ERROR)
	{
		_LOG(dfLOG_LEVEL_SYSTEM, L"listen : %d", WSAGetLastError());
		netCleanUp();
		return false;
	}

	_LOG(dfLOG_LEVEL_SYSTEM, L"Listen OK (port %d)", SERVERPORT);
	return true;
}

void netCleanUp()
{
	// TODO 2단계: 전체 세션 끊기 / 정리

	if (g_listenSocket != INVALID_SOCKET)
	{
		closesocket(g_listenSocket);
		g_listenSocket = INVALID_SOCKET;
	}
	WSACleanup();
}

void netIOProcess()
{
	// TODO 2단계: 세션 64개 단위 select → accept / recv / send
}
