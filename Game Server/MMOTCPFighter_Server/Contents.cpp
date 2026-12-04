#include "Contents.h"
#include "Network.h"
#include "MakePacket.h"
#include "GameDefine.h"
#include "Log.h"
#include "Monitor.h"

#pragma comment(lib, "Winmm.lib")

static unsigned int g_lastUpdateTime;	// 마지막으로 Update 를 실행한 시각

static void updateCharacter(unsigned int deltaTime);
static bool netPacketProc_Echo(st_SESSION* session, SerializationBuffer* packet);

void contentsInit()
{
	g_lastUpdateTime = timeGetTime();
}

//---------------------------------------------------------------
// 게임 로직 업데이트 (델타 타임)
//
// 고정 프레임(1프레임에 6px)이 아니라 "흐른 시간만큼" 움직인다.
//   이동량 = 초당 속도 * deltaTime / 1000
// → 메인 루프가 느려지거나 멈췄다 돌아와도 실제 흐른 시간만큼 정확히 이동하므로
//   클라이언트와 위치가 벌어지지 않는다. (밀린 프레임을 따라잡거나 버릴 필요 없음)
//
// 단, 매 루프마다 실행하지는 않는다.
//   메인 루프는 1초에 수천 번 돌 수 있어서 델타가 0~1ms 가 되는데,
//   그러면 1회 이동량이 0.1px 수준이라 정수로 저장하면 0 으로 잘려 영원히 움직이지 않고,
//   14,000 캐릭터를 루프마다 도는 비용도 크다.
//   → 최소 dfFRAME_MS(40ms) 가 지났을 때만 실행. 실제 이동량은 델타로 계산.
//---------------------------------------------------------------
void Update()
{
	const unsigned int now = timeGetTime();
	const unsigned int deltaTime = now - g_lastUpdateTime;
	if (deltaTime < dfFRAME_MS)
	{
		return;
	}
	g_lastUpdateTime = now;

	if (deltaTime >= dfFRAME_MS * dfFRAME_FPS)
	{
		_LOG(dfLOG_LEVEL_ERROR, L"Update delayed : %u ms", deltaTime);
	}

	if (deltaTime > g_monitor._maxDeltaTime)
	{
		g_monitor._maxDeltaTime = deltaTime;
	}
	++g_monitor._frameCount;

	updateCharacter(deltaTime);
}

static void updateCharacter(unsigned int deltaTime)
{

}


bool packetProc(st_SESSION* session, unsigned char packetType, SerializationBuffer* packet)
{
	switch (packetType)
	{
	case dfPACKET_CS_ECHO:
		return netPacketProc_Echo(session, packet);
	case dfPACKET_CS_MOVE_START:
		return packet->getDataSize() == sizeof(st_CS_MOVE_START);
	case dfPACKET_CS_MOVE_STOP:
		return packet->getDataSize() == sizeof(st_CS_MOVE_STOP);
	case dfPACKET_CS_ATTACK1:
		return packet->getDataSize() == sizeof(st_CS_ATTACK1);
	case dfPACKET_CS_ATTACK2:
		return packet->getDataSize() == sizeof(st_CS_ATTACK2);
	case dfPACKET_CS_ATTACK3:
		return packet->getDataSize() == sizeof(st_CS_ATTACK3);
	}
}

static bool netPacketProc_Echo(st_SESSION* session, SerializationBuffer* packet)
{
	if (packet->getDataSize() != sizeof(st_CS_ECHO))
	{
		return false;
	}

	unsigned int time;
	*packet >> time;

	SerializationBuffer sendPacket;
	sendPacket.clear();
	npfEcho(&sendPacket, time);
	sendPacket_Unicast(session, &sendPacket);

	return true;
}