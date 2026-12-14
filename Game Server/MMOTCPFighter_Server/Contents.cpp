#include "Contents.h"
#include "Network.h"
#include "MakePacket.h"
#include "GameDefine.h"
#include "Log.h"
#include "ServerMonitor.h"
#include "Profile.h"
#include <unordered_map>
#include <cstdlib>
#include <ctime>

#pragma comment(lib, "Winmm.lib")

std::unordered_map<unsigned int, st_CHARACTER*> g_characterMap;		// key = 세션 ID
unsigned int									g_lastUpdateTime;	// 마지막으로 Update 를 실행한 시각

bool updateCharacter(unsigned int deltaTime);
bool characterSectorUpdatePacket(st_CHARACTER* character);
bool netPacketProc_MoveStart(st_SESSION* session, SerializationBuffer* packet);
bool netPacketProc_MoveStop(st_SESSION* session, SerializationBuffer* packet);
bool netPacketProc_Attack1(st_SESSION* session, SerializationBuffer* packet);
bool netPacketProc_Attack2(st_SESSION* session, SerializationBuffer* packet);
bool netPacketProc_Attack3(st_SESSION* session, SerializationBuffer* packet);
bool netPacketProc_Echo(st_SESSION* session, SerializationBuffer* packet);

bool contentsInit()
{
	srand((unsigned int)time(nullptr));
	g_characterMap.reserve(20000);
	g_lastUpdateTime = timeGetTime();
	return true;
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
bool Update()
{
	const unsigned int now = timeGetTime();
	const unsigned int deltaTime = now - g_lastUpdateTime;
	if (deltaTime < dfFRAME_MS)
	{
		return false;
	}
	g_lastUpdateTime = now;

	if (deltaTime >= dfFRAME_MS * dfFRAME_FPS)
	{
		_LOG(dfLOG_LEVEL_ERROR, L"Update delayed : %u ms", deltaTime);
	}

	updateMonitorMax(&g_serverMonitor._maxDeltaTime, (long)deltaTime);
	++g_serverMonitor._totalFrame;

	PRO_BEGIN(L"UpdateCharacter");
	updateCharacter(deltaTime);
	PRO_END(L"UpdateCharacter");

	return true;
}

// 8방향별 이동 방향 (dfPACKET_MOVE_DIR_LL ~ LD 순서)
const float g_moveDirX[8] = { -1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, -1.0f };
const float g_moveDirY[8] = { 0.0f, -1.0f, -1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 1.0f };

// 초당 이동 속도 = 프레임당 속도 * 초당 프레임 → 클라이언트와 같은 속도 (X 150px, Y 100px)
const float g_speedX = (float)(dfSPEED_PLAYER_X * dfFRAME_FPS);
const float g_speedY = (float)(dfSPEED_PLAYER_Y * dfFRAME_FPS);

// 좌표는 [LEFT, RIGHT) x [TOP, BOTTOM) → 갈 수 있는 끝은 RIGHT - 1, BOTTOM - 1
const float g_minX = (float)dfRANGE_MOVE_LEFT;
const float g_maxX = (float)(dfRANGE_MOVE_RIGHT - 1);
const float g_minY = (float)dfRANGE_MOVE_TOP;
const float g_maxY = (float)(dfRANGE_MOVE_BOTTOM - 1);

//---------------------------------------------------------------
// 이번 이동량 중 맵 안에 머무를 수 있는 비율 (1 = 전부 이동 가능, 0 = 못 움직임)
//---------------------------------------------------------------
float limitMoveRatio(float ratio, float pos, float move, float minPos, float maxPos)
{
	float limit = 1.0f;
	if (move > 0.0f && pos + move > maxPos)
	{
		limit = (maxPos - pos) / move;
	}
	else if (move < 0.0f && pos + move < minPos)
	{
		limit = (minPos - pos) / move;
	}

	if (limit < 0.0f)
	{
		limit = 0.0f;
	}
	return limit < ratio ? limit : ratio;
}

float clampPosition(float pos, float minPos, float maxPos)
{
	if (pos < minPos)
	{
		return minPos;
	}

	if (pos > maxPos)
	{
		return maxPos;
	}

	return pos;
}

bool moveCharacter(st_CHARACTER* character, float seconds)
{
	const float moveX = g_moveDirX[character->_dwAction] * g_speedX * seconds;
	const float moveY = g_moveDirY[character->_dwAction] * g_speedY * seconds;

	float ratio = 1.0f;
	ratio = limitMoveRatio(ratio, character->_fX, moveX, g_minX, g_maxX);
	ratio = limitMoveRatio(ratio, character->_fY, moveY, g_minY, g_maxY);

	// 실수 계산 오차로 끝을 아주 조금 넘는 경우까지 막기 위해 한 번 더 맞춘다
	character->_fX = clampPosition(character->_fX + moveX * ratio, g_minX, g_maxX);
	character->_fY = clampPosition(character->_fY + moveY * ratio, g_minY, g_maxY);

	character->_shX = (short)character->_fX;
	character->_shY = (short)character->_fY;

	return true;
}

bool updateCharacter(unsigned int deltaTime)
{
	const float seconds = (float)deltaTime / 1000.0f;

	for (auto& pair : g_characterMap)
	{
		st_CHARACTER* character = pair.second;

		if (character->_dwAction > dfPACKET_MOVE_DIR_LD || character->_pSession->_bDisconnect)
		{
			continue;
		}

		moveCharacter(character, seconds);

		// 섹터가 바뀌었으면 새로 보이는 / 안 보이게 된 캐릭터들과 생성 / 삭제 패킷을 주고받는다
		if (sector_UpdateCharacter(character))
		{
			characterSectorUpdatePacket(character);
		}
	}

	return true;
}

//---------------------------------------------------------------
// 섹터가 바뀐 캐릭터의 생성 / 삭제 패킷
//
// 1. 안 보이게 된 섹터 (removeSector)
//    - 그 섹터 사람들에게 내 DELETE
//    - 나에게 그 섹터 사람들의 DELETE
// 2. 새로 보이는 섹터 (addSector)
//    - 그 섹터 사람들에게 내 CREATE_OTHER (이동 중이면 MOVE_START 도)
//    - 나에게 그 섹터 사람들의 CREATE_OTHER (이동 중이면 MOVE_START 도)
//
// 한 번에 여러 칸을 건너뛰는 경우(루프가 크게 밀린 델타 이동)에도
// 이전 / 현재 주변의 차이로 계산하므로 그대로 맞다.
//---------------------------------------------------------------
bool characterSectorUpdatePacket(st_CHARACTER* character)
{
	PRO_BEGIN(L"SectorUpdate");

	st_SECTOR_AROUND removeSector;
	st_SECTOR_AROUND addSector;
	getUpdateSectorAround(character, &removeSector, &addSector);

	st_SESSION* session = character->_pSession;
	SerializationBuffer packet;

	// 1-1. 안 보이게 된 섹터 사람들에게 내 삭제
	packet.clear();
	npfDeleteCharacter(&packet, character->_dwSessionID);
	for (int i = 0; i < removeSector._iCount; ++i)
	{
		sendPacket_SectorOne(removeSector._around[i]._iX, removeSector._around[i]._iY, &packet, session);
	}

	// 1-2. 나에게 그 섹터 사람들의 삭제
	for (int i = 0; i < removeSector._iCount; ++i)
	{
		for (st_CHARACTER* other : g_sector[removeSector._around[i]._iY][removeSector._around[i]._iX])
		{
			packet.clear();
			npfDeleteCharacter(&packet, other->_dwSessionID);
			sendPacket_Unicast(session, &packet);
		}
	}

	// 2-1. 새로 보이는 섹터 사람들에게 내 생성 (+ 이동 중이면 이동)
	packet.clear();
	npfCreateOtherCharacter(&packet, character->_dwSessionID, character->_byDirection,
		character->_shX, character->_shY, character->_chHP);
	for (int i = 0; i < addSector._iCount; ++i)
	{
		sendPacket_SectorOne(addSector._around[i]._iX, addSector._around[i]._iY, &packet, session);
	}

	if (character->_dwAction != dfACTION_STAND)
	{
		packet.clear();
		npfMoveStart(&packet, character->_dwSessionID, (unsigned char)character->_dwAction,
			character->_shX, character->_shY);
		for (int i = 0; i < addSector._iCount; ++i)
		{
			sendPacket_SectorOne(addSector._around[i]._iX, addSector._around[i]._iY, &packet, session);
		}
	}

	// 2-2. 나에게 그 섹터 사람들의 생성 (+ 이동 중이면 이동)
	for (int i = 0; i < addSector._iCount; ++i)
	{
		for (st_CHARACTER* other : g_sector[addSector._around[i]._iY][addSector._around[i]._iX])
		{
			if (other == character)
			{
				continue;
			}

			packet.clear();
			npfCreateOtherCharacter(&packet, other->_dwSessionID, other->_byDirection,
				other->_shX, other->_shY, other->_chHP);
			sendPacket_Unicast(session, &packet);

			if (other->_dwAction != dfACTION_STAND)
			{
				packet.clear();
				npfMoveStart(&packet, other->_dwSessionID, (unsigned char)other->_dwAction,
					other->_shX, other->_shY);
				sendPacket_Unicast(session, &packet);
			}
		}
	}

	PRO_END(L"SectorUpdate");
	return true;
}

//---------------------------------------------------------------
// 캐릭터 생성 (접속 직후, 네트워크부의 fcreateSession 에서 호출)
//
// 1. 본인에게 CREATE_MY_CHARACTER
// 2. 주변 사람들에게 내 CREATE_OTHER_CHARACTER
// 3. 나에게 주변 캐릭터들의 CREATE_OTHER_CHARACTER (이동 중이면 MOVE_START 도)
//---------------------------------------------------------------
bool createCharacter(st_SESSION* session)
{
	PRO_BEGIN(L"CreateCharacter");

	st_CHARACTER* character = new st_CHARACTER;
	character->_pSession = session;
	character->_dwSessionID = session->_dwSessionID;
	character->_dwAction = dfACTION_STAND;
	character->_byDirection = dfPACKET_MOVE_DIR_RR;
	character->_shX = (short)(dfRANGE_MOVE_LEFT + rand() % (dfRANGE_MOVE_RIGHT - dfRANGE_MOVE_LEFT));
	character->_shY = (short)(dfRANGE_MOVE_TOP + rand() % (dfRANGE_MOVE_BOTTOM - dfRANGE_MOVE_TOP));
	//character->_shX = (short)(1500);
	//character->_shY = (short)(1500);
	character->_fX = (float)character->_shX;
	character->_fY = (float)character->_shY;
	character->_chHP = dfPLAYER_HP_MAX;

	g_characterMap.insert(std::make_pair(character->_dwSessionID, character));
	g_serverMonitor._characterCount = (unsigned int)g_characterMap.size();
	sector_AddCharacter(character);

	SerializationBuffer packet;

	// 1. 본인에게 내 캐릭터
	packet.clear();
	npfCreateCharacter(&packet, character->_dwSessionID, character->_byDirection,
		character->_shX, character->_shY, character->_chHP);
	sendPacket_Unicast(session, &packet);

	// 2. 주변에 내 캐릭터
	packet.clear();
	npfCreateOtherCharacter(&packet, character->_dwSessionID, character->_byDirection,
		character->_shX, character->_shY, character->_chHP);
	sendPacket_Around(session, &packet);

	// 3. 나에게 주변 캐릭터들
	st_SECTOR_AROUND sectorAround;
	getSectorAround(character->_curSector._iX, character->_curSector._iY, &sectorAround);
	for (int i = 0; i < sectorAround._iCount; ++i)
	{
		for (auto* other : g_sector[sectorAround._around[i]._iY][sectorAround._around[i]._iX])
		{
			if (other == character)
			{
				continue;
			}

			packet.clear();
			npfCreateOtherCharacter(&packet, other->_dwSessionID, other->_byDirection,
				other->_shX, other->_shY, other->_chHP);
			sendPacket_Unicast(session, &packet);

			if (other->_dwAction != dfACTION_STAND)
			{
				packet.clear();
				npfMoveStart(&packet, other->_dwSessionID, (unsigned char)other->_dwAction,
					other->_shX, other->_shY);
				sendPacket_Unicast(session, &packet);
			}
		}
	}
		
	_LOG(dfLOG_LEVEL_DEBUG, L"Create character id %u (%d, %d)", character->_dwSessionID, character->_shX, character->_shY);

	PRO_END(L"CreateCharacter");

	return true;
}

//---------------------------------------------------------------
// 캐릭터 삭제 (세션 삭제 직전, 네트워크부의 releaseSessions 에서 호출)
//
// 주변에 DELETE 를 먼저 보내고 맵에서 지운다.
// (주변을 찾을 때 캐릭터의 섹터 정보가 필요하므로 순서 유지)
//---------------------------------------------------------------
bool deleteCharacter(st_SESSION* session)
{
	auto iter = g_characterMap.find(session->_dwSessionID);
	if (iter == g_characterMap.end())
	{
		return false;
	}
	st_CHARACTER* character = iter->second;

	PRO_BEGIN(L"DeleteCharacter");

	SerializationBuffer packet;
	packet.clear();
	npfDeleteCharacter(&packet, character->_dwSessionID);
	sendPacket_Around(session, &packet);

	sector_RemoveCharacter(character);
	g_characterMap.erase(iter);
	g_serverMonitor._characterCount = (unsigned int)g_characterMap.size();

	_LOG(dfLOG_LEVEL_DEBUG, L"Delete character id %u", character->_dwSessionID);
	delete character;

	PRO_END(L"DeleteCharacter");

	return true;
}

st_CHARACTER* findCharacter(unsigned int sessionID)
{
	auto iter = g_characterMap.find(sessionID);
	if (iter == g_characterMap.end())
	{
		return nullptr;
	}

	return iter->second;
}

//---------------------------------------------------------------
// 섹터 검증 (서버 제어 S 키)
//
// 1. 섹터에 들어 있는 캐릭터의 _curSector 가 그 섹터와 같은가
// 2. 캐릭터의 좌표로 계산한 섹터가 그 섹터와 같은가
// 3. 섹터의 캐릭터가 맵에도 있는가
// 4. 섹터 인원 합 == 캐릭터 수 (위 조건과 합쳐서 → 모든 캐릭터가 정확히 한 번씩)
//---------------------------------------------------------------
bool checkSectors()
{
	unsigned long long inSector = 0;
	unsigned long long maxInSector = 0;
	int error = 0;

	for (int y = 0; y < dfSECTOR_MAX_Y; ++y)
	{
		for (int x = 0; x < dfSECTOR_MAX_X; ++x)
		{
			const std::list<st_CHARACTER*>& sector = g_sector[y][x];
			inSector += sector.size();
			if (sector.size() > maxInSector)
			{
				maxInSector = sector.size();
			}

			for (st_CHARACTER* character : sector)
			{
				const st_SECTOR_POS sectorPos = getSectorPos(character->_shX, character->_shY);
				if (character->_curSector._iX != x || character->_curSector._iY != y ||
					sectorPos._iX != x || sectorPos._iY != y || findCharacter(character->_dwSessionID) != character)
				{
					++error;
					_LOG(dfLOG_LEVEL_SYSTEM, L"Sector error : id %u in sector (%d, %d), cur (%d, %d), pos (%d, %d)",
						character->_dwSessionID, x, y, character->_curSector._iX, character->_curSector._iY,
						character->_shX, character->_shY);
				}
			}
		}
	}

	if (inSector != g_characterMap.size())
	{
		++error;
	}

	_LOG(dfLOG_LEVEL_SYSTEM, L"Sector check %s : characters %llu, in sectors %llu, max per sector %llu, errors %d",
		error == 0 ? L"OK" : L"FAIL", (unsigned long long)g_characterMap.size(), inSector, maxInSector, error);

	return true;
}

bool sendPacket_SectorOne(int sectorX, int sectorY, SerializationBuffer* packet, st_SESSION* exceptSession)
{
	for (st_CHARACTER* character : g_sector[sectorY][sectorX])
	{
		if (character->_pSession == exceptSession)
		{
			continue;
		}
		sendPacket_Unicast(character->_pSession, packet);
	}

	return true;
}

bool sendPacket_Broadcast(st_SESSION* session, SerializationBuffer* packet)
{
	for (auto& pair : g_characterMap)
	{
		st_CHARACTER* character = pair.second;
		if (character->_pSession == session)
		{
			continue;
		}
		sendPacket_Unicast(character->_pSession, packet);
	}

	return true;
}

bool sendPacket_Around(st_SESSION* session, SerializationBuffer* packet, bool sendMe)
{
	st_CHARACTER* character = findCharacter(session->_dwSessionID);
	if (character == nullptr)
	{
		if (sendMe)
		{
			sendPacket_Unicast(session, packet);
		}
		return true;
	}

	// 본인도 자기 섹터에 들어 있으므로, sendMe 면 제외 없이 보내면 본인도 받는다
	st_SESSION* exceptSession = sendMe ? nullptr : session;

	st_SECTOR_AROUND sectorAround;
	getSectorAround(character->_curSector._iX, character->_curSector._iY, &sectorAround);
	for (int i = 0; i < sectorAround._iCount; ++i)
	{
		sendPacket_SectorOne(sectorAround._around[i]._iX, sectorAround._around[i]._iY, packet, exceptSession);
	}

	return true;
}

bool packetProc(st_SESSION* session, unsigned char packetType, SerializationBuffer* packet)
{
	switch (packetType)
	{
	case dfPACKET_CS_MOVE_START:
		return netPacketProc_MoveStart(session, packet);
	case dfPACKET_CS_MOVE_STOP:
		return netPacketProc_MoveStop(session, packet);
	case dfPACKET_CS_ATTACK1:
		return netPacketProc_Attack1(session, packet);
	case dfPACKET_CS_ATTACK2:
		return netPacketProc_Attack2(session, packet);
	case dfPACKET_CS_ATTACK3:
		return netPacketProc_Attack3(session, packet);
	case dfPACKET_CS_ECHO:
		return netPacketProc_Echo(session, packet);

	default:
		return false;
	}
}

// 8방향 → 바라보는 방향 (좌 / 우). 위 / 아래는 지금 방향 유지
unsigned char toFacingDirection(unsigned char direction, unsigned char current)
{
	switch (direction)
	{
	case dfPACKET_MOVE_DIR_LL:
	case dfPACKET_MOVE_DIR_LU:
	case dfPACKET_MOVE_DIR_LD:
		return dfPACKET_MOVE_DIR_LL;

	case dfPACKET_MOVE_DIR_RR:
	case dfPACKET_MOVE_DIR_RU:
	case dfPACKET_MOVE_DIR_RD:
		return dfPACKET_MOVE_DIR_RR;

	default:
		return current;
	}
}

//---------------------------------------------------------------
// 클라이언트가 보낸 좌표 확인
//
// - 서버 좌표와 dfERROR_RANGE 이하로 차이 나고 맵 안이면 → 클라이언트 좌표를 믿고 서버 좌표를 맞춘다
// - 그 외에는 → 서버 좌표를 그대로 쓰고, 주변(본인 포함)에 SYNC 를 보내 클라이언트를 맞춘다
//---------------------------------------------------------------
bool checkPosition(st_CHARACTER* character, short x, short y)
{
	const bool inMap = (x >= dfRANGE_MOVE_LEFT && x < dfRANGE_MOVE_RIGHT &&
		y >= dfRANGE_MOVE_TOP && y < dfRANGE_MOVE_BOTTOM);

	if (inMap && abs(character->_shX - x) <= dfERROR_RANGE && abs(character->_shY - y) <= dfERROR_RANGE)
	{
		character->_shX = x;
		character->_shY = y;
		character->_fX = (float)x;
		character->_fY = (float)y;
		return true;
	}

	_LOG(dfLOG_LEVEL_DEBUG, L"Sync id %u : client (%d, %d) server (%d, %d)",
		character->_dwSessionID, x, y, character->_shX, character->_shY);

	SerializationBuffer packet;
	packet.clear();
	npfSync(&packet, character->_dwSessionID, character->_shX, character->_shY);
	sendPacket_Around(character->_pSession, &packet, true);
	++g_serverMonitor._totalSync;

	return true;
}

bool netPacketProc_MoveStart(st_SESSION* session, SerializationBuffer* packet)
{
	if (packet->getDataSize() != sizeof(st_CS_MOVE_START))
	{
		return false;
	}

	unsigned char direction;
	short x;
	short y;
	*packet >> direction >> x >> y;

	if (direction > dfPACKET_MOVE_DIR_LD)
	{
		return false;
	}

	st_CHARACTER* character = findCharacter(session->_dwSessionID);
	if (character == nullptr)
	{
		_LOG(dfLOG_LEVEL_ERROR, L"MoveStart : no character id %u", session->_dwSessionID);
		return false;
	}

	checkPosition(character, x, y);

	character->_dwAction = direction;
	character->_byDirection = toFacingDirection(direction, character->_byDirection);

	// TODO : 섹터 갱신
	if (sector_UpdateCharacter(character))
	{
		characterSectorUpdatePacket(character);
	}
	
	SerializationBuffer sendPacket;
	sendPacket.clear();
	npfMoveStart(&sendPacket, character->_dwSessionID, direction, character->_shX, character->_shY);
	sendPacket_Around(session, &sendPacket);

	return true;
}

bool netPacketProc_MoveStop(st_SESSION* session, SerializationBuffer* packet)
{
	if (packet->getDataSize() != sizeof(st_CS_MOVE_STOP))
	{
		return false;
	}

	unsigned char direction;
	short x;
	short y;
	*packet >> direction >> x >> y;

	if (direction > dfPACKET_MOVE_DIR_LD)
	{
		return false;
	}

	st_CHARACTER* character = findCharacter(session->_dwSessionID);
	if (character == nullptr)
	{
		_LOG(dfLOG_LEVEL_ERROR, L"MoveStop : no character id %u", session->_dwSessionID);
		return false;
	}

	checkPosition(character, x, y);

	character->_dwAction = dfACTION_STAND;
	character->_byDirection = toFacingDirection(direction, character->_byDirection);

	// TODO : 섹터 갱신
	if (sector_UpdateCharacter(character))
	{
		characterSectorUpdatePacket(character);
	}

	SerializationBuffer sendPacket;
	sendPacket.clear();
	npfMoveStop(&sendPacket, character->_dwSessionID, character->_byDirection, character->_shX, character->_shY);
	sendPacket_Around(session, &sendPacket);

	return true;
}

int clampCoord(int value, int minValue, int maxValue)
{
	if (value < minValue)
	{
		return minValue;
	}
	if (value > maxValue)
	{
		return maxValue;
	}

	return value;
}

struct st_ATTACK_INFO
{
	int _rangeX;
	int _rangeY;
	char _damage;
	bool (*_makePacket)(SerializationBuffer* packet, unsigned int id, unsigned char direction, short x, short y);
};

const st_ATTACK_INFO g_attackInfo[3] =
{
	{ dfATTACK1_RANGE_X, dfATTACK1_RANGE_Y, dfATTACK1_DAMAGE, npfAttack1 },
	{ dfATTACK2_RANGE_X, dfATTACK2_RANGE_Y, dfATTACK2_DAMAGE, npfAttack2 },
	{ dfATTACK3_RANGE_X, dfATTACK3_RANGE_Y, dfATTACK3_DAMAGE, npfAttack3 },
};

bool attackProc(st_SESSION* session, SerializationBuffer* packet, const st_ATTACK_INFO& attackInfo)
{
	if (packet->getDataSize() != sizeof(st_CS_ATTACK1))
	{
		return false;
	}

	unsigned char direction;
	short x;
	short y;
	*packet >> direction >> x >> y;

	if (direction > dfPACKET_MOVE_DIR_LD)
	{
		return false;
	}

	st_CHARACTER* attacker = findCharacter(session->_dwSessionID);
	if (attacker == nullptr)
	{
		_LOG(dfLOG_LEVEL_ERROR, L"Attack : no character id %u", session->_dwSessionID);
		return false;
	}

	checkPosition(attacker, x, y);

	attacker->_dwAction = dfACTION_STAND;
	attacker->_byDirection = toFacingDirection(direction, attacker->_byDirection);

	if (sector_UpdateCharacter(attacker))
	{
		characterSectorUpdatePacket(attacker);
	}

	// 1. 주변에 공격 동작
	SerializationBuffer sendPacket;
	sendPacket.clear();
	attackInfo._makePacket(&sendPacket, attacker->_dwSessionID, attacker->_byDirection, attacker->_shX, attacker->_shY);
	sendPacket_Around(session, &sendPacket);

	// 2. 판정 : 서버 좌표 / 서버 방향 기준
	//    바라보는 쪽으로 _rangeX, 위아래로 _rangeY 안에 있는 캐릭터 전부
	int minX;
	int maxX;
	if (attacker->_byDirection == dfPACKET_MOVE_DIR_LL)
	{
		minX = attacker->_shX - attackInfo._rangeX;
		maxX = attacker->_shX;
	}
	else
	{
		minX = attacker->_shX;
		maxX = attacker->_shX + attackInfo._rangeX;
	}
	const int minY = attacker->_shY - attackInfo._rangeY;
	const int maxY = attacker->_shY + attackInfo._rangeY;

	const st_SECTOR_POS minSector = getSectorPos(
		(short)clampCoord(minX, dfRANGE_MOVE_LEFT, dfRANGE_MOVE_RIGHT - 1),
		(short)clampCoord(minY, dfRANGE_MOVE_TOP, dfRANGE_MOVE_BOTTOM - 1));
	const st_SECTOR_POS maxSector = getSectorPos(
		(short)clampCoord(maxX, dfRANGE_MOVE_LEFT, dfRANGE_MOVE_RIGHT - 1),
		(short)clampCoord(maxY, dfRANGE_MOVE_TOP, dfRANGE_MOVE_BOTTOM - 1));

	// 대상에게 데미지를 줘도 섹터 목록은 바뀌지 않는다 (사망해도 끊김 표시만, 삭제는 루프 끝) → 순회 안전
	for (int sectorY = minSector._iY; sectorY <= maxSector._iY; ++sectorY)
	{
		for (int sectorX = minSector._iX; sectorX <= maxSector._iX; ++sectorX)
		{
			for (st_CHARACTER* target : g_sector[sectorY][sectorX])
			{
				if (target == attacker || target->_pSession->_bDisconnect)
				{
					continue;
				}

				// 공격 범위 밖
				if (target->_shX < minX || target->_shX > maxX || target->_shY < minY || target->_shY > maxY)
				{
					continue;
				}

				if (target->_chHP <= attackInfo._damage)
				{
					target->_chHP = 0;
				}
				else
				{
					target->_chHP -= attackInfo._damage;
				}

				// 3. 피해자 기준 주변(피해자 포함)에 데미지
				//    공격자와 피해자의 섹터가 다를 수 있으므로 공격 패킷과 따로 보낸다
				sendPacket.clear();
				npfDamage(&sendPacket, attacker->_dwSessionID, target->_dwSessionID, target->_chHP);
				sendPacket_Around(target->_pSession, &sendPacket, true);

				// 4. 사망 → 끊김 표시. 실제 삭제(주변에 DELETE)는 루프 끝 releaseSessions 에서
				if (target->_chHP == 0)
				{
					_LOG(dfLOG_LEVEL_DEBUG, L"Dead id %u (attacker %u)", target->_dwSessionID, attacker->_dwSessionID);
					fdisconnect(target->_pSession, dfDISCONNECT_DEAD);
				}
			}
		}
	}

	return true;
}

bool netPacketProc_Attack1(st_SESSION* session, SerializationBuffer* packet)
{
	PRO_BEGIN(L"Attack");
	auto ret = attackProc(session, packet, g_attackInfo[0]);
	PRO_END(L"Attack");
	return ret;
}

bool netPacketProc_Attack2(st_SESSION* session, SerializationBuffer* packet)
{
	PRO_BEGIN(L"Attack");
	auto ret = attackProc(session, packet, g_attackInfo[1]);
	PRO_END(L"Attack");
	return ret;
}

bool netPacketProc_Attack3(st_SESSION* session, SerializationBuffer* packet)
{
	PRO_BEGIN(L"Attack");
	auto ret = attackProc(session, packet, g_attackInfo[2]);
	PRO_END(L"Attack");
	return ret;
}

bool netPacketProc_Echo(st_SESSION* session, SerializationBuffer* packet)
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