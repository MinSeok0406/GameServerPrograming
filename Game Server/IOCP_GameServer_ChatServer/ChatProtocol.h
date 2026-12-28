#pragma once
#include "protocol.h"

// header 구조체도 별도로 준비

// Payload 프로토콜
enum class PROTOCOL : uint16_t
{
    CS_LOGIN    = 1,
    SC_LOGIN    = 2,
    CS_CHAT     = 3,
    SC_CHAT     = 4
};

constexpr uint16_t ce_NicknameLen   = 20;
constexpr uint16_t ce_MaxChatBytes  = 400;

inline bool writeChatReq(SerializationBuffer& packet, char* text, uint16_t chatBytes)
{
    packet << (uint16_t)PROTOCOL::CS_CHAT;
    packet << (uint16_t)chatBytes;
    packet.putData(text, chatBytes);

    return true;
}

inline bool readChatReq(SerializationBuffer& packet, char* text, uint16_t& chatBytes)
{
    if (packet.getDataSize() < 2)
    {
        return false;
    }

    packet >> chatBytes;

    if (chatBytes > 400)
    {
        return false;
    }

    if (chatBytes % 2 != 0)
    {
        return false;
    }

    if (chatBytes != packet.getDataSize())
    {
        return false;
    }

    packet.getData(text, chatBytes);
    return true;
}

inline bool readLoginReq(SerializationBuffer& packet, int64_t& accountNo, wchar_t* nickname)
{
    if (packet.getDataSize() != 8 + 40)
    {
        return false;
    }

    packet >> accountNo;
    packet.getData((char*)nickname, 40);
    nickname[ce_NicknameLen - 1] = '\0';
    return true;
}