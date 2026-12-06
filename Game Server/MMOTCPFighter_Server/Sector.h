#pragma once
#include <WinSock2.h>
#include <Windows.h>
#include <list>
#include "GameDefine.h"

struct st_CHARACTER;

//---------------------------------------------------------------
// 섹터
//
// 맵을 dfSECTOR_SIZE 크기의 칸으로 나누고, 캐릭터는 자기 좌표가 속한 칸에 들어간다.
// 패킷은 자기 칸과 주변 8칸(최대 9칸)의 캐릭터에게만 보낸다.
//---------------------------------------------------------------
struct st_SECTOR_POS
{
    int _iX;
    int _iY;
};

struct st_SECTOR_AROUND
{
    int             _iCount;
    st_SECTOR_POS   _around[9];
};

// [Y][X]. 섹터 안의 캐릭터 목록
extern std::list<st_CHARACTER*> g_sector[dfSECTOR_MAX_Y][dfSECTOR_MAX_X];

// 좌표 → 섹터 위치
st_SECTOR_POS getSectorPos(short x, short y);

// 캐릭터의 현재 좌표(_shX, _shY) 섹터에 추가하고 _curSector / _oldSector 를 그 섹터로
bool sector_AddCharacter(st_CHARACTER* character);

// 캐릭터를 _curSector 에서 제거
bool sector_RemoveCharacter(st_CHARACTER* character);

// 좌표가 다른 섹터로 바뀌었으면 옮기고 true (_oldSector = 이전, _curSector = 새 섹터)
bool sector_UpdateCharacter(st_CHARACTER* character);

// 섹터 (sectorX, sectorY) 와 주변 8칸 중 맵 안에 있는 것 (맵 가장자리에서는 9칸보다 적음)
bool getSectorAround(int sectorX, int sectorY, st_SECTOR_AROUND* sectorAround);

// 섹터가 바뀐 캐릭터 기준으로
//   removeSector : 이전에는 보였지만 이제 안 보이는 섹터 (_oldSector 주변 - _curSector 주변)
//   addSector    : 이전에는 안 보였지만 이제 보이는 섹터 (_curSector 주변 - _oldSector 주변)
bool getUpdateSectorAround(st_CHARACTER* character, st_SECTOR_AROUND* removeSector, st_SECTOR_AROUND* addSector);