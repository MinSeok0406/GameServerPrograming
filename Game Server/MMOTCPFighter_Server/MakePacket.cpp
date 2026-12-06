#include "MakePacket.h"

bool npfCreateCharacter(SerializationBuffer* packet, unsigned int id, unsigned char direction, short x, short y, char hp)
{
	st_HEADER header;
	header._byCode = dfNETWORK_PACKET_CODE;
	header._byType = dfPACKET_SC_CREATE_MY_CHARACTER;

	packet->setHeaderSize(sizeof(st_HEADER));
	*packet << id;
	*packet << direction;
	*packet << x;
	*packet << y;
	*packet << hp;

	header._bySize = (unsigned char)(packet->getDataSize() - sizeof(st_HEADER));
	packet->headerWritePos();
	packet->putData((char*)&header, sizeof(header));
	packet->posReset();
	return true;
}

bool npfCreateOtherCharacter(SerializationBuffer* packet, unsigned int id, unsigned char direction, short x, short y, char hp)
{
	st_HEADER header;
	header._byCode = dfNETWORK_PACKET_CODE;
	header._byType = dfPACKET_SC_CREATE_OTHER_CHARACTER;

	packet->setHeaderSize(sizeof(st_HEADER));
	*packet << id;
	*packet << direction;
	*packet << x;
	*packet << y;
	*packet << hp;

	header._bySize = (unsigned char)(packet->getDataSize() - sizeof(st_HEADER));
	packet->headerWritePos();
	packet->putData((char*)&header, sizeof(header));
	packet->posReset();
	return true;
}

bool npfDeleteCharacter(SerializationBuffer* packet, unsigned int id)
{
	st_HEADER header;
	header._byCode = dfNETWORK_PACKET_CODE;
	header._byType = dfPACKET_SC_DELETE_CHARACTER;

	packet->setHeaderSize(sizeof(st_HEADER));
	*packet << id;

	header._bySize = (unsigned char)(packet->getDataSize() - sizeof(st_HEADER));
	packet->headerWritePos();
	packet->putData((char*)&header, sizeof(header));
	packet->posReset();
	return true;
}

bool npfMoveStart(SerializationBuffer* packet, unsigned int id, unsigned char direction, short x, short y)
{
	st_HEADER header;
	header._byCode = dfNETWORK_PACKET_CODE;
	header._byType = dfPACKET_SC_MOVE_START;

	packet->setHeaderSize(sizeof(st_HEADER));
	*packet << id;
	*packet << direction;
	*packet << x;
	*packet << y;

	header._bySize = (unsigned char)(packet->getDataSize() - sizeof(st_HEADER));
	packet->headerWritePos();
	packet->putData((char*)&header, sizeof(header));
	packet->posReset();
	return true;
}

bool npfMoveStop(SerializationBuffer* packet, unsigned int id, unsigned char direction, short x, short y)
{
	st_HEADER header;
	header._byCode = dfNETWORK_PACKET_CODE;
	header._byType = dfPACKET_SC_MOVE_STOP;

	packet->setHeaderSize(sizeof(st_HEADER));
	*packet << id;
	*packet << direction;
	*packet << x;
	*packet << y;

	header._bySize = (unsigned char)(packet->getDataSize() - sizeof(st_HEADER));
	packet->headerWritePos();
	packet->putData((char*)&header, sizeof(header));
	packet->posReset();
	return true;
}

bool npfAttack1(SerializationBuffer* packet, unsigned int id, unsigned char direction, short x, short y)
{
	st_HEADER header;
	header._byCode = dfNETWORK_PACKET_CODE;
	header._byType = dfPACKET_SC_ATTACK1;

	packet->setHeaderSize(sizeof(st_HEADER));
	*packet << id;
	*packet << direction;
	*packet << x;
	*packet << y;

	header._bySize = (unsigned char)(packet->getDataSize() - sizeof(st_HEADER));
	packet->headerWritePos();
	packet->putData((char*)&header, sizeof(header));
	packet->posReset();
	return true;
}

bool npfAttack2(SerializationBuffer* packet, unsigned int id, unsigned char direction, short x, short y)
{
	st_HEADER header;
	header._byCode = dfNETWORK_PACKET_CODE;
	header._byType = dfPACKET_SC_ATTACK2;

	packet->setHeaderSize(sizeof(st_HEADER));
	*packet << id;
	*packet << direction;
	*packet << x;
	*packet << y;

	header._bySize = (unsigned char)(packet->getDataSize() - sizeof(st_HEADER));
	packet->headerWritePos();
	packet->putData((char*)&header, sizeof(header));
	packet->posReset();
	return true;
}

bool npfAttack3(SerializationBuffer* packet, unsigned int id, unsigned char direction, short x, short y)
{
	st_HEADER header;
	header._byCode = dfNETWORK_PACKET_CODE;
	header._byType = dfPACKET_SC_ATTACK3;

	packet->setHeaderSize(sizeof(st_HEADER));
	*packet << id;
	*packet << direction;
	*packet << x;
	*packet << y;

	header._bySize = (unsigned char)(packet->getDataSize() - sizeof(st_HEADER));
	packet->headerWritePos();
	packet->putData((char*)&header, sizeof(header));
	packet->posReset();
	return true;
}

bool npfDamage(SerializationBuffer* packet, unsigned int attackID, unsigned int damageID, char damageHP)
{
	st_HEADER header;
	header._byCode = dfNETWORK_PACKET_CODE;
	header._byType = dfPACKET_SC_DAMAGE;

	packet->setHeaderSize(sizeof(st_HEADER));
	*packet << attackID;
	*packet << damageID;
	*packet << damageHP;

	header._bySize = (unsigned char)(packet->getDataSize() - sizeof(st_HEADER));
	packet->headerWritePos();
	packet->putData((char*)&header, sizeof(header));
	packet->posReset();
	return true;
}

bool npfSync(SerializationBuffer* packet, unsigned int id, short x, short y)
{
	st_HEADER header;
	header._byCode = dfNETWORK_PACKET_CODE;
	header._byType = dfPACKET_SC_SYNC;

	packet->setHeaderSize(sizeof(st_HEADER));
	*packet << id;
	*packet << x;
	*packet << y;

	header._bySize = (unsigned char)(packet->getDataSize() - sizeof(st_HEADER));
	packet->headerWritePos();
	packet->putData((char*)&header, sizeof(header));
	packet->posReset();
	return true;
}

bool npfEcho(SerializationBuffer* packet, unsigned int time)
{
	st_HEADER header;
	header._byCode = dfNETWORK_PACKET_CODE;
	header._byType = dfPACKET_SC_ECHO;

	packet->setHeaderSize(sizeof(st_HEADER));
	*packet << time;

	header._bySize = (unsigned char)(packet->getDataSize() - sizeof(st_HEADER));
	packet->headerWritePos();
	packet->putData((char*)&header, sizeof(header));
	packet->posReset();
	return true;
}