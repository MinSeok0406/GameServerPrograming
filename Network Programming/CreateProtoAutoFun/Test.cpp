#define dfNETWORK_PACKET_CODE 0x89
#define dfPACKET_SC_Echo	253
bool npfEcho(SerializationBuffer* packet, unsigned int time)
{
	st_HEADER header;
	header._byCode = dfNETWORK_PACKET_CODE;
	header._byType = dfPACKET_SC_Echo;

	packet->setHeaderSize(sizeof(st_HEADER));
	*packet << time;

	header._bySize = (unsigned char)(packet->getDataSize() - sizeof(st_HEADER));
	packet->headerWritePos();
	packet->putData((char*)&header, sizeof(header));
	packet->posReset();
	return true;
}

