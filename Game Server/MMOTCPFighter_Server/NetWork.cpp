#include "Network.h"
#include "Contents.h"
#include "Log.h"
#include "Monitor.h"
#include <unordered_map>
#include <vector>
#include <cstring>

#pragma comment(lib, "Ws2_32.lib")
#pragma comment(lib, "Winmm.lib")

SOCKET g_listenSocket = INVALID_SOCKET;

//---------------------------------------------------------------
// 세션 관리
//
// g_sessionMap 을 순회하면서 select 를 하는 도중에는 맵을 바꾸지 않는다.
//   - 새로 접속한 세션 → g_acceptList 에 모았다가 루프 끝에 맵에 추가
//   - 끊긴 세션       → g_disconnectList 에 모았다가 루프 끝에 삭제
// unordered_map 은 추가할 때 rehash 가 일어나면 순회 중인 iterator 가 무효화되기 때문.
//---------------------------------------------------------------
std::unordered_map<SOCKET, st_SESSION*>		g_sessionMap;
std::vector<st_SESSION*>					g_acceptList;
std::vector<st_SESSION*>					st_disconnectList;
static unsigned int							g_id = 0;

bool selectSocket(fd_set* rset, fd_set* wset);
bool netProc_Accept();
bool netProc_Recv(st_SESSION* session);
bool netProc_Send(st_SESSION* session);
st_SESSION* fcreateSession(SOCKET clientSocket, SOCKADDR_IN* clientaddr);
st_SESSION* findSession(SOCKET sock);
bool releaseSessions();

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

	g_sessionMap.reserve(20000);
	g_acceptList.reserve(1000);
	st_disconnectList.reserve(1000);

	_LOG(dfLOG_LEVEL_SYSTEM, L"Listen OK (port %d)", SERVERPORT);
	return true;
}

bool netCleanUp()
{
	// 아직 맵에 들어가지 않은 새 세션까지 포함해서 전부 끊고 정리
	for (st_SESSION* session : g_acceptList)
	{
		g_sessionMap.insert(std::make_pair(session->_socket, session));
	}
	g_acceptList.clear();

	for (auto& pair : g_sessionMap)
	{
		fdisconnect(pair.second, dfDISCONNECT_SHUTDOWN);
	}
	releaseSessions();

	if (g_listenSocket != INVALID_SOCKET)
	{
		closesocket(g_listenSocket);
		g_listenSocket = INVALID_SOCKET;
	}
	WSACleanup();

	return true;
}

//---------------------------------------------------------------
// 네트워크 처리
//
// 1. 세션을 64개씩 묶어서 select (첫 묶음에는 리슨 소켓 포함)
//    - FD_SET 매크로는 중복 검사로 선형 검색을 하므로 fd_array 에 직접 넣는다
//    - 묶음을 만들면서 타임아웃도 같이 확인 (세션 순회를 한 번만 하기 위해)
// 2. 새 세션을 맵에 추가
// 3. 끊긴 세션 삭제
//---------------------------------------------------------------
bool netIOProcess()
{
	const unsigned int now = timeGetTime();

	fd_set rset;
	fd_set wset;
	rset.fd_count = 0;
	wset.fd_count = 0;

	rset.fd_array[rset.fd_count++] = g_listenSocket;

	for (auto& pair : g_sessionMap)
	{
		st_SESSION* session = pair.second;
		if (session->_bDisconnect)
		{
			continue;
		}

		if (now - session->_dwLastRecvTime >= dfNETWORK_PACKET_RECV_TIMEOUT)
		{
			fdisconnect(session, dfDISCONNECT_TIMEOUT);
			continue;
		}

		rset.fd_array[rset.fd_count++] = session->_socket;
	}

	return true;
}

bool fdisconnect(st_SESSION* session, int reason)
{


	return true;
}

bool sendPacket_Unicast(st_SESSION* session, SerializationBuffer* packet)
{


	return true;
}

bool selectSocket(fd_set* rset, fd_set* wset)
{
	return false;
}

bool netProc_Accept()
{
	return false;
}

bool netProc_Recv(st_SESSION* session)
{
	return false;
}

bool netProc_Send(st_SESSION* session)
{
	return false;
}

st_SESSION* fcreateSession(SOCKET clientSocket, SOCKADDR_IN* clientaddr)
{
	return nullptr;
}

st_SESSION* findSession(SOCKET sock)
{
	return nullptr;
}

bool releaseSessions()
{
	return false;
}
