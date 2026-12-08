#include "Sector.h"
#include "Contents.h"

std::list<st_CHARACTER*> g_sector[dfSECTOR_MAX_Y][dfSECTOR_MAX_X];

st_SECTOR_POS getSectorPos(short x, short y)
{
    st_SECTOR_POS sectorPos;
    sectorPos._iX = (x - dfRANGE_MOVE_LEFT) / dfSECTOR_SIZE;
    sectorPos._iY = (y - dfRANGE_MOVE_TOP) / dfSECTOR_SIZE;
    return sectorPos;
}

bool sector_AddCharacter(st_CHARACTER* character)
{
    st_SECTOR_POS sectorPos = getSectorPos(character->_shX, character->_shY);

    g_sector[sectorPos._iY][sectorPos._iX].push_back(character);
    character->_curSector = sectorPos;
    character->_oldSector = sectorPos;

    return true;
}

bool sector_RemoveCharacter(st_CHARACTER* character)
{
    g_sector[character->_curSector._iY][character->_curSector._iX].remove(character);
    return true;
}

bool sector_UpdateCharacter(st_CHARACTER* character)
{
    st_SECTOR_POS sectorPos = getSectorPos(character->_shX, character->_shY);

    if (sectorPos._iX == character->_curSector._iX && sectorPos._iY == character->_curSector._iY)
    {
        return false;
    }

    sector_RemoveCharacter(character);
    g_sector[sectorPos._iY][sectorPos._iX].push_back(character);

    character->_oldSector = character->_curSector;
    character->_curSector = sectorPos;

    return true;
}

bool getSectorAround(int sectorX, int sectorY, st_SECTOR_AROUND* sectorAround)
{
    sectorAround->_iCount = 0;

    for (int y = sectorY - 1; y <= sectorY + 1; ++y)
    {
        if (y < 0 || y >= dfSECTOR_MAX_Y)
        {
            continue;
        }

        for (int x = sectorX - 1; x <= sectorX + 1; ++x)
        {
            if (x < 0 || x >= dfSECTOR_MAX_X)
            {
                continue;
            }

            sectorAround->_around[sectorAround->_iCount]._iX = x;
            sectorAround->_around[sectorAround->_iCount]._iY = y;
            ++sectorAround->_iCount;
        }
    }

    return true;
}

static bool containsSector(const st_SECTOR_AROUND* sectorAround, int sectorX, int sectorY)
{
    for (int i = 0; i < sectorAround->_iCount; ++i)
    {
        if (sectorAround->_around[i]._iX == sectorX && sectorAround->_around[i]._iY == sectorY)
        {
            return true;
        }
    }

    return false;
}

bool getUpdateSectorAround(st_CHARACTER* character, st_SECTOR_AROUND* removeSector, st_SECTOR_AROUND* addSector)
{
    st_SECTOR_AROUND oldSectorAround;
    st_SECTOR_AROUND curSectorAround;
    getSectorAround(character->_oldSector._iX, character->_oldSector._iY, &oldSectorAround);
    getSectorAround(character->_curSector._iX, character->_curSector._iY, &curSectorAround);

    // 이전 주변에는 있었지만 지금 주변에는 없는 섹터
    removeSector->_iCount = 0;
    for (int i = 0; i < oldSectorAround._iCount; ++i)
    {
        const st_SECTOR_POS& sectorPos = oldSectorAround._around[i];
        if (!containsSector(&curSectorAround, sectorPos._iX, sectorPos._iY))
        {
            removeSector->_around[removeSector->_iCount++] = sectorPos;
        }
    }

    // 지금 주변에는 있지만 이전 주변에는 없던 섹터
    addSector->_iCount = 0;
    for (int i = 0; i < curSectorAround._iCount; ++i)
    {
        const st_SECTOR_POS& sectorPos = curSectorAround._around[i];
        if (!containsSector(&oldSectorAround, sectorPos._iX, sectorPos._iY))
        {
            addSector->_around[addSector->_iCount++] = sectorPos;
        }
    }

    return true;
}