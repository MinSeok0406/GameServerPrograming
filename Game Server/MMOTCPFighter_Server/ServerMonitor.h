#pragma once
#include <WinSock2.h>
#include <Windows.h>

//---------------------------------------------------------------
// 서버 모니터링
//
// 게임 로직 / 네트워크는 메인 스레드 하나에서만 돈다.
// 모니터 스레드는 1초마다 값을 읽어서 출력만 한다 (서버 상태를 바꾸지 않음).
// → 콘솔 출력, PDH 수집에 걸리는 시간이 메인 루프를 멈추지 않는다.
//
// 스레드 간 규칙 (두 스레드가 같은 값을 동시에 쓰지 않게)
//   - 누적 값    : 메인 스레드만 증가시키고, 모니터 스레드는 읽기만 한다.
//                  초당 값은 모니터 스레드가 1초 전에 읽은 값과의 차이로 계산 → 0 으로 되돌리는 쓰기가 없음
//   - 1초 최대값 : 메인 스레드는 updateMonitorMax (InterlockedCompareExchange) 로 갱신,
//                  모니터 스레드는 InterlockedExchange 로 읽으면서 0 으로 바꾼다
//   - 현재 값    : 메인 스레드가 덮어쓰고, 모니터 스레드는 읽기만 한다
//   - volatile   : 컴파일러가 레지스터에 담아두지 않고 매번 메모리를 읽고 쓰게 함.
//                  x64 에서 정렬된 8바이트 이하 읽기/쓰기는 쪼개지지 않는다
//   - _LOG 는 전역 버퍼(g_logBuff)를 같이 쓰므로 모니터 스레드에서는 사용하지 않는다
//---------------------------------------------------------------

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

struct st_SERVER_MONITOR
{
	// 누적 값 (메인 스레드만 증가)
	unsigned long long	_totalLoop;			// 메인 루프 횟수
	unsigned long long	_totalFrame;		// Update 실행 횟수 (25 가 나와야 정상)
	unsigned long long	_totalAccept;
	unsigned long long	_totalRecvPacket;
	unsigned long long	_totalSendPacket;
	unsigned long long	_totalSync;			// 좌표 오차로 SYNC 를 보낸 횟수 (0 에 가까워야 정상)
	unsigned long long	_totalDisconnect[dfDISCONNECT_MAX];			

	// 1초 최대값 (메인 스레드가 updateMonitorMax 로 갱신, 모니터 스레드가 읽으면서 0 으로)
	long		_maxDeltaTime;				// 가장 컸던 Update 간격(ms). 40 근처면 정상, 크면 루프가 밀리는 중
	long		_maxSendQUse;				// SendQ 최대 사용량 (버퍼 크기 결정용)

	// 현재 값 (메인 스레드가 덮어씀)
	unsigned int	_sessionCount;
	unsigned int	_characterCount;
};

extern st_SERVER_MONITOR g_serverMonitor;

bool serverMonitorStart();		// 모니터 스레드 시작 (메인 스레드에서 호출)
bool serverMonitorStop();		// 모니터 스레드에 종료를 알리고 끝날 때까지 대기

// target 보다 value 가 크면 value 로 바꾼다 (모니터 스레드의 0 초기화와 겹쳐도 안전)
bool updateMonitorMax(volatile long* target, long value);