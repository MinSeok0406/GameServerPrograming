#pragma once
#include "LanServer.h"
#include <stdio.h>

class ChatServer : public LanServer
{
public:
    ChatServer() = default;
    ~ChatServer() = default;

    // LanServer을(를) 통해 상속됨
    bool OnConnectionRequest(const wchar_t* ip, uint16_t port) override
    {

        return true;
    }

    void OnAccept(uint64_t sessionID, const wchar_t* ip, uint16_t port) override
    {
        InterlockedIncrement(&connectCount);
        SerializationBuffer* packet = allocPacket();

        int64_t data = 0x7fffffffffffffff;
        *packet << data;

        sendPacket(sessionID, packet);
    }

    void OnRelease(uint64_t sessionID) override
    {
        InterlockedDecrement(&connectCount);
    }

    void OnRecv(uint64_t sessionID, SerializationBuffer* packet) override
    {
        SerializationBuffer* echo = allocPacket();
        echo->putData(packet->getBufferPtr(), packet->getDataSize());
        sendPacket(sessionID, echo);

        if (packet->getDataSize() < 2)
        {
            printf("데이터가 타입보다 적어서 실패\n");
            return;
        }

        uint16_t type = 0;
        *packet >> type;

        if (type == (uint16_t)PROTOCOL::CS_LOGIN)
        {
            int64_t accountNo = 0;
            wchar_t nickname[ce_NicknameLen];
            if (!readLoginReq(*packet, accountNo, nickname))
            {
                printf("로그인 실패\n");
                return;
            }
            wprintf(L"%ws\n", nickname);
        }
        else if (type == (uint16_t)PROTOCOL::CS_CHAT)
        {
            wchar_t text[ce_MaxChatBytes];
            uint16_t bytes = 0;
            if (!readChatReq(*packet, (char*)text, bytes))
            {
                printf("채팅 실패\n");
                return;
            }
            text[bytes / 2] = '\0';
            wprintf(L"%ws\n", text);
        }
        else
        {
            printf("모르는 타입 Recv\n");
        }
    }

    long connectCount = 0;

private:

};