#pragma once
#include "LanServer.h"
#include "Profile.h"
#include <stdio.h>
#include <vector>
#include <unordered_map>

struct Player
{
    uint64_t    sessionID;
    int64_t     accountNo;
    wchar_t     nickname[20];
};

class ChatServer : public LanServer
{
public:
    ChatServer()
    {
        InitializeSRWLock(&playersLock);
    }

    ~ChatServer()
    {

    }

    // LanServer을(를) 통해 상속됨
    bool OnConnectionRequest(const wchar_t* ip, uint16_t port) override
    {

        return true;
    }

    void OnAccept(uint64_t sessionID, const wchar_t* ip, uint16_t port) override
    {
        InterlockedIncrement(&connectCount);
    }

    void OnRelease(uint64_t sessionID) override
    {
        InterlockedDecrement(&connectCount);
        AcquireSRWLockExclusive(&playersLock);
        auto iter = players.find(sessionID);
        Player* player = (iter == players.end()) ? nullptr : iter->second;
        if (player != nullptr)
        {
            players.erase(sessionID);
        }
        ReleaseSRWLockExclusive(&playersLock);
        
        if (player != nullptr)
        {
            playerPool.Free(player);
        }
    }

    void OnRecv(uint64_t sessionID, SerializationBuffer* packet) override
    {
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
            
            Player* player = playerPool.Alloc();
            player->sessionID = sessionID;
            player->accountNo = accountNo;
            memcpy(player->nickname, nickname, sizeof(player->nickname));

            AcquireSRWLockExclusive(&playersLock);
            auto result = players.insert({ sessionID, player });
            ReleaseSRWLockExclusive(&playersLock);

            if (!result.second)
            {
                playerPool.Free(player);
                disconnect(sessionID);
                return;
            }
            
            SerializationBuffer* sendpacket = allocPacket();
            writeLoginRes(*sendpacket, 1, player->accountNo);
            sendPacket(sessionID, sendpacket);
        }
        else if (type == (uint16_t)PROTOCOL::CS_CHAT)
        {
            AcquireSRWLockShared(&playersLock);
            auto iter = players.find(sessionID);
            Player* player = (iter == players.end()) ? nullptr : iter->second;
            ReleaseSRWLockShared(&playersLock);

            if (player == nullptr)
            {
                disconnect(sessionID);
                return;
            }

            wchar_t text[ce_MaxChatBytes];
            uint16_t bytes = 0;
            if (!readChatReq(*packet, (char*)text, bytes))
            {
                printf("채팅 실패\n");
                return;
            }
            text[bytes / 2] = '\0';

            std::vector<uint64_t> playerids;
            playerids.reserve(players.size());

            PRO_BEGIN(L"ChatCopy");
            AcquireSRWLockShared(&playersLock);
            for (auto& p : players)
            {
                playerids.push_back(p.first);
            }
            ReleaseSRWLockShared(&playersLock);
            PRO_END(L"ChatCopy");

            InterlockedIncrement64(&chatCount);
            InterlockedAdd64(&chatSendCount, playerids.size());
            
            PRO_BEGIN(L"ChatSend");
            for (auto i = 0; i < playerids.size(); ++i)
            {
                SerializationBuffer* sendpacket = allocPacket();
                writeChatRes(*sendpacket, player->accountNo, player->nickname, (char*)text, bytes);
                sendPacket(playerids[i], sendpacket);
            }
            PRO_END(L"ChatSend");
        }
        else
        {
            printf("모르는 타입 Recv\n");
        }
    }

    inline int getPlayerCount() 
    { 
        AcquireSRWLockShared(&playersLock);
        int size = (int)players.size();
        ReleaseSRWLockShared(&playersLock);
        return size;
    }

    long connectCount = 0;
    int64_t chatCount = 0;
    int64_t chatSendCount = 0;

private:
    std::unordered_map<uint64_t, Player*>   players;
    SRWLOCK                                 playersLock;
    TlsObjectFreeList<Player>               playerPool;
};