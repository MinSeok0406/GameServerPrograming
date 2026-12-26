#include "Network.h"
#include "Contents.h"
#include "Log.h"
#include "ServerMonitor.h"
#include "Profile.h"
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
std::vector<st_SESSION*>					g_disconnectList;
static unsigned int							g_id = 0;

bool selectSocket(st_SESSION** sessionTable, int sessionCount, fd_set* rset, fd_set* wset);
bool netProc_Accept();
bool netProc_Recv(st_SESSION* session);
bool netProc_Send(st_SESSION* session);
st_SESSION* fcreateSession(SOCKET clientSocket, SOCKADDR_IN* clientaddr);
bool releaseSessions();
bool flushSendQ(st_SESSION* session);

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
	int listenRet = listen(g_listenSocket, SOMAXCONN_HINT(65000));
	if (listenRet == SOCKET_ERROR)
	{
		_LOG(dfLOG_LEVEL_SYSTEM, L"listen : %d", WSAGetLastError());
		netCleanUp();
		return false;
	}

	g_sessionMap.reserve(20000);
	g_acceptList.reserve(1000);
	g_disconnectList.reserve(1000);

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
// 1. 세션을 FD_SETSIZE(64)개씩 묶어서 select (첫 묶음에는 리슨 소켓 포함)
//    - 묶음에 넣은 세션은 sessionTable 에 같은 순서로 기록 → select 후 FD_ISSET 으로 확인
//    - 묶음을 만들면서 타임아웃도 같이 확인 (세션 순회를 한 번만 하기 위해)
// 2. 새 세션을 맵에 추가
// 3. 끊긴 세션 삭제
//---------------------------------------------------------------
bool netIOProcess()
{
	const unsigned int now = timeGetTime();

	st_SESSION* sessionTable[FD_SETSIZE];
	int sessionCount = 0;

	fd_set rset;
	fd_set wset;
	FD_ZERO(&rset);
	FD_ZERO(&wset);

	FD_SET(g_listenSocket, &rset);
	sessionTable[sessionCount++] = nullptr;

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

		sessionTable[sessionCount++] = session;
		FD_SET(session->_socket, &rset);
		if (session->_sendQ.GetUseSize() > 0)
		{
			FD_SET(session->_socket, &wset);
		}

		if (sessionCount == FD_SETSIZE)
		{
			selectSocket(sessionTable, sessionCount, &rset, &wset);

			sessionCount = 0;
			FD_ZERO(&rset);
			FD_ZERO(&wset);

			// 네트워크 한 바퀴가 40ms 를 넘어도 프레임이 밀리지 않도록 묶음마다 확인
			Update();
		}
	}

	if (sessionCount > 0)
	{
		selectSocket(sessionTable, sessionCount, &rset, &wset);
	}

	// 이번 루프에 접속하자마자 끊긴 세션도 맵에서 지울 수 있도록 한다
	for (st_SESSION* session : g_acceptList)
	{
		g_sessionMap.insert(std::make_pair(session->_socket, session));
	}
	g_acceptList.clear();

	PRO_BEGIN(L"Release");
	releaseSessions();
	PRO_END(L"Release");

	g_serverMonitor._sessionCount = (unsigned int)g_sessionMap.size();

	return true;
}

bool fdisconnect(st_SESSION* session, int reason)
{
	if (session->_bDisconnect)
	{
		return false;
	}

	session->_bDisconnect = true;
	session->_disconnectReason = reason;
	++g_serverMonitor._totalDisconnect[reason];
	g_disconnectList.push_back(session);

	_LOG(dfLOG_LEVEL_DEBUG, L"Disconnect [%s:%d] id %u : %s", session->_ip, session->_port,
		session->_dwSessionID, disconnectReasonName(reason));

	return true;
}

bool sendPacket_Unicast(st_SESSION* session, SerializationBuffer* packet)
{
	if (session->_bDisconnect)
	{
		return false;
	}

	int size = packet->getDataSize();
	if (session->_sendQ.Enqueue(packet->getWritePtr(), size) != size)
	{
		fdisconnect(session, dfDISCONNECT_SENDQ_FULL);
		return false;
	}

	++g_serverMonitor._totalSendPacket;
	updateMonitorMax(&g_serverMonitor._maxSendQUse, (long)session->_sendQ.GetUseSize());

	return true;
}

//---------------------------------------------------------------
// 묶음 하나를 select 하고, 반응한 소켓을 처리
//
// sessionTable 의 세션은 이번 루프가 끝날 때까지 삭제되지 않으므로
// (삭제는 releaseSessions 에서만) 포인터를 그대로 써도 안전하다.
//---------------------------------------------------------------
bool selectSocket(st_SESSION** sessionTable, int sessionCount, fd_set* rset, fd_set* wset)
{
	timeval t;
	t.tv_sec = 0;
	t.tv_usec = 0;
	
	PRO_BEGIN(L"select");
	int selectRet = select(0, rset, wset, nullptr, &t);
	PRO_END(L"select");
	if (selectRet == SOCKET_ERROR)
	{
		_LOG(dfLOG_LEVEL_ERROR, L"select : %d", WSAGetLastError());
		return false;
	}

	for (auto i = 0; i < sessionCount && selectRet > 0; ++i)
	{
		st_SESSION* session = sessionTable[i];

		if (session == nullptr)
		{
			if (FD_ISSET(g_listenSocket, rset))
			{
				--selectRet;
				PRO_BEGIN(L"Accept");
				netProc_Accept();
				PRO_END(L"Accept");
			}
			continue;
		}

		if (FD_ISSET(session->_socket, rset))
		{
			--selectRet;
			PRO_BEGIN(L"Recv");
			netProc_Recv(session);
			PRO_END(L"Recv");
		}

		if (FD_ISSET(session->_socket, wset))
		{
			--selectRet;
			PRO_BEGIN(L"Send");
			netProc_Send(session);
			PRO_END(L"Send");
		}
	}

	return true;
}

bool netProc_Accept()
{
	for (auto i = 0; i < dfACCEPT_LIMIT; ++i)
	{
		SOCKADDR_IN clientaddr;
		int addrlen = sizeof(clientaddr);
		SOCKET clientSocket = accept(g_listenSocket, (SOCKADDR*)&clientaddr, &addrlen);
		if (clientSocket == INVALID_SOCKET)
		{
			auto err = WSAGetLastError();
			if (err == WSAEWOULDBLOCK)
			{
				break;
			}
			if (err == WSAECONNRESET)
			{
				continue;
			}
			_LOG(dfLOG_LEVEL_ERROR, L"accept : %d", err);
			break;
		}

		fcreateSession(clientSocket, &clientaddr);
		++g_serverMonitor._totalAccept;
	}

	return true;
}

bool netProc_Recv(st_SESSION* session)
{
	if (session->_bDisconnect)
	{
		return false;
	}

	int directSize = session->_recvQ.DirectEnqueueSize();
	if (directSize == 0)
	{
		fdisconnect(session, dfDISCONNECT_RECVQ_FULL);
		return false;
	}

	int recvRet = recv(session->_socket, session->_recvQ.GetRearBufferPtr(), directSize, 0);
	if (recvRet == SOCKET_ERROR)
	{
		if (WSAGetLastError() != WSAEWOULDBLOCK)
		{
			_LOG(dfLOG_LEVEL_DEBUG, L"recv : %d [%s:%d] id %u", WSAGetLastError(), session->_ip,
				session->_port, session->_dwSessionID);
			fdisconnect(session, dfDISCONNECT_RECV_ERROR);
		}
		return false;
	}
	if (recvRet == 0)
	{
		fdisconnect(session, dfDISCONNECT_CLOSED);
		return true;
	}

	session->_recvQ.MoveRear(recvRet);
	session->_dwLastRecvTime = timeGetTime();

	SerializationBuffer packet;
	while (true)
	{
		st_HEADER header;
		if (session->_recvQ.GetUseSize() < (int)sizeof(header))
		{
			break;
		}
		session->_recvQ.Peek((char*)&header, sizeof(header));

		if (header._byCode != dfNETWORK_PACKET_CODE)
		{
			_LOG(dfLOG_LEVEL_DEBUG, L"bad code 0x%02X [%s:%d] id %u", header._byCode, session->_ip,
				session->_port, session->_dwSessionID);
			fdisconnect(session, dfDISCONNECT_BAD_CODE);
			return false;
		}

		if (session->_recvQ.GetUseSize() < (int)sizeof(header) + header._bySize)
		{
			break;
		}

		session->_recvQ.MoveFront(sizeof(header));
		packet.clear();
		session->_recvQ.Dequeue(packet.getReadPtr(), header._bySize);
		packet.moveReadPos(header._bySize);
		++g_serverMonitor._totalRecvPacket;

		PRO_BEGIN(L"PacketProc");
		const bool procRet = packetProc(session, header._byType, &packet);
		PRO_END(L"PacketProc");

		if (!procRet)
		{
			_LOG(dfLOG_LEVEL_DEBUG, L"bad packet type %d size %d [%s:%d] id %u", header._byType, header._bySize,
				session->_ip, session->_port, session->_dwSessionID);
			fdisconnect(session, dfDISCONNECT_BAD_PACKET);
			return false;
		}

		// 처리 도중 끊겼으면 (응답을 넣다가 SendQ 가득 등) 더 처리하지 않음
		if (session->_bDisconnect)
		{
			return true;
		}
	}

	return true;
}

bool netProc_Send(st_SESSION* session)
{
	if (session->_bDisconnect)
	{
		return false;
	}

	while (session->_sendQ.GetUseSize() > 0)
	{
		int directSize = session->_sendQ.DirectDequeueSize();
		int sendRet = send(session->_socket, session->_sendQ.GetFrontBufferPtr(), directSize, 0);
		if (sendRet == SOCKET_ERROR)
		{
			if (WSAGetLastError() != WSAEWOULDBLOCK)
			{
				_LOG(dfLOG_LEVEL_DEBUG, L"send : %d [%s:%d] id %u", WSAGetLastError(), session->_ip,
					session->_port, session->_dwSessionID);
				fdisconnect(session, dfDISCONNECT_SEND_ERROR);
			}
			return false;
		}

		session->_sendQ.MoveFront(sendRet);

		if (sendRet < directSize)
		{
			return false;
		}
	}

	return true;
}

st_SESSION* fcreateSession(SOCKET clientSocket, SOCKADDR_IN* clientaddr)
{
	st_SESSION* session = new st_SESSION;
	session->_socket = clientSocket;
	session->_dwSessionID = ++g_id;
	InetNtop(AF_INET, &clientaddr->sin_addr, session->_ip, _countof(session->_ip));
	session->_port = ntohs(clientaddr->sin_port);
	session->_dwLastRecvTime = timeGetTime();
	session->_bDisconnect = false;
	session->_disconnectReason = dfDISCONNECT_CLOSED;

	g_acceptList.push_back(session);

	_LOG(dfLOG_LEVEL_DEBUG, L"Accept [%s:%d] id %u", session->_ip, session->_port, session->_dwSessionID);

	// 캐릭터 생성 + 생성 패킷 송수신
	createCharacter(session);

	return session;
}

//---------------------------------------------------------------
// 끊긴 세션 실제 삭제
//
// 3단계부터는 캐릭터를 지우면서 주변에 DELETE 패킷을 보내고,
// 그 과정에서 다른 세션이 SendQ 가득으로 끊겨 g_disconnectList 가 늘어날 수 있다.
// → 범위 for 대신 인덱스로 돌아서 도중에 늘어난 것까지 처리
//---------------------------------------------------------------
bool releaseSessions()
{
	for (auto i = 0; i < g_disconnectList.size(); ++i)
	{
		st_SESSION* session = g_disconnectList[i];

		// 캐릭터 삭제 + 주변에 DELETE 패킷 (세션이 아직 살아 있을 때)
		deleteCharacter(session);

		//-------------------------------------------------------
		// 사망: 마지막 데미지(HP 0) 패킷이 클라이언트에 도착해야 한다.
		//
		// LINGER {1, 0} 그대로 닫으면 RST 로 끊기면서 아직 보내지 못한 데이터
		// (SendQ, 커널 송신 버퍼)가 모두 버려진다. 그러면 클라이언트는 HP 가 남은 채로
		// 끊긴 것으로 보고, 더미는 이것을 에러로 센다.
		// → 남은 SendQ 를 여기서 바로 보내고, 이 소켓만 LINGER 를 꺼서
		//   closesocket 후 커널이 남은 데이터를 보낸 뒤 FIN 으로 정상 종료하게 한다.
		// 다른 원인(클라이언트 종료, 오류, 타임아웃 등)은 보낼 필요가 없으므로 RST 그대로.
		//-------------------------------------------------------
		if (session->_disconnectReason == dfDISCONNECT_DEAD)
		{
			flushSendQ(session);

			LINGER linger;
			linger.l_linger = 0;
			linger.l_onoff = 0;
			setsockopt(session->_socket, SOL_SOCKET, SO_LINGER, (const char*)&linger, sizeof(linger));
		}

		closesocket(session->_socket);
		g_sessionMap.erase(session->_socket);
		delete session;
	}
	g_disconnectList.clear();

	return true;
}

bool flushSendQ(st_SESSION* session)
{
	while (session->_sendQ.GetUseSize() > 0)
	{
		int directSize = session->_sendQ.DirectDequeueSize();
		int sendRet = send(session->_socket, session->_sendQ.GetFrontBufferPtr(), directSize, 0);
		if (sendRet == SOCKET_ERROR)
		{
			_LOG(dfLOG_LEVEL_ERROR, L"flushSendQ : %d, %d bytes not sent [%s:%d] id %u",
				WSAGetLastError(), session->_sendQ.GetUseSize(), session->_ip, session->_port, session->_dwSessionID);
			return false;
		}
		session->_sendQ.MoveFront(sendRet);
	}

	return true;
}