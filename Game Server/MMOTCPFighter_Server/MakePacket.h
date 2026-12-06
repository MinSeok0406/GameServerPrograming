#pragma once
#include "Protocol.h"

bool npfCreateCharacter(SerializationBuffer* packet, unsigned int id,
	unsigned char direction, short x, short y, char hp);
bool npfCreateOtherCharacter(SerializationBuffer* packet, unsigned int id,
	unsigned char direction, short x, short y, char hp);
bool npfDeleteCharacter(SerializationBuffer* packet, unsigned int id);
bool npfMoveStart(SerializationBuffer* packet, unsigned int id, unsigned char direction,
	short x, short y);
bool npfMoveStop(SerializationBuffer* packet, unsigned int id, unsigned char direction,
	short x, short y);
bool npfAttack1(SerializationBuffer* packet, unsigned int id, unsigned char direction,
	short x, short y);
bool npfAttack2(SerializationBuffer* packet, unsigned int id, unsigned char direction,
	short x, short y);
bool npfAttack3(SerializationBuffer* packet, unsigned int id, unsigned char direction,
	short x, short y);
bool npfDamage(SerializationBuffer* packet, unsigned int attackID, unsigned int damageID,
	char damageHP);
bool npfSync(SerializationBuffer* packet, unsigned int id, short x, short y);
bool npfEcho(SerializationBuffer* packet, unsigned int time);