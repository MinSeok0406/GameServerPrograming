#pragma once
#include <WinSock2.h>
#include <Windows.h>

//---------------------------------------------------------------
// 끊김 원인
// 더미의 "HP 가 남아있는데 끊김" 에러는 대부분 서버가 끊은 경우에서 나온다.
// → 원인별로 세어 두면 어디를 고쳐야 할지 바로 보인다.
//---------------------------------------------------------------
enum en_DISCONNECT_REASON
{
	dfDISCONNECT_CLOSED = 0,	// 클라이언트가 연결 종료 (recv 0)
	dfDISCONNECT_RECV_ERROR,	// recv 오류 (10054 등, 클라이언트 쪽 강제 종료 포함)
	dfDISCONNECT_SEND_ERROR,	// send 오류
	dfDISCONNECT_RECVQ_FULL,	// 수신 버퍼 가득 참          ┐
	dfDISCONNECT_SENDQ_FULL,	// 송신 버퍼 가득 참          │
	dfDISCONNECT_BAD_CODE,		// 패킷 코드 오류             │ 서버가 끊은 경우
	dfDISCONNECT_BAD_PACKET,	// 타입/크기 오류, 파싱 실패   │ (사망 제외)
	dfDISCONNECT_TIMEOUT,		// 30초 수신 없음             ┘
	dfDISCONNECT_DEAD,			// HP 0 (정상적인 사망)
	dfDISCONNECT_SHUTDOWN,		// 서버 종료
	dfDISCONNECT_MAX
};

const WCHAR* disconnectReasonName(int reason);

//---------------------------------------------------------------
// 모니터링 값
// 각 파트(네트워크 / 컨텐츠)가 값을 올리고, Monitor() 가 1초마다 출력한다.
//---------------------------------------------------------------
struct st_MONITOR
{
	// 1초마다 0 으로 초기화
	unsigned int		_loopCount;			// 메인 루프 횟수
	unsigned int		_frameCount;		// Update 프레임 실행 횟수 (25 가 나와야 정상)
	unsigned int		_maxDeltaTime;		// 1초 동안 가장 컸던 Update 간격(ms)
	unsigned int		_acceptCount;
	unsigned int		_recvPacketCount;
	unsigned int		_sendPacketCount;
	unsigned int		_syncCount;			// 좌표 오차로 SYNC 를 보낸 횟수 (0 에 가까워야 정상)
	unsigned int		_maxSendQUse;		// 1초 동안 SendQ 최대 사용량 (버퍼 크기 결정용)
	unsigned int		_disconnect[dfDISCONNECT_MAX];

	// 현재 값 (각 파트가 직접 갱신)
	unsigned int		_sessionCount;
	unsigned int		_characterCount;

	// 누적
	unsigned long long	_totalAccept;
	unsigned long long	_totalDisconnect[dfDISCONNECT_MAX];
};

extern st_MONITOR g_monitor;

void monitorInit();
void Monitor();					// 메인 루프에서 매번 호출. 1초가 지났을 때만 출력
