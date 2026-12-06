#pragma once
#include <WinSock2.h>
#include <Windows.h>

struct st_SESSION;
class SerializationBuffer;

//---------------------------------------------------------------
// 컨텐츠부 (게임 로직)
//
// 3단계: 캐릭터 생성 / 삭제, 송신 함수 (Around 는 섹터 전까지 전체 전송)
// 4단계: 패킷 프로시저 (이동 / 공격)
// 5단계: 델타 이동, 사망 처리
// 6단계: 섹터
//---------------------------------------------------------------

//---------------------------------------------------------------
// 캐릭터
//
// 좌표는 두 가지로 가진다.
//   _fX, _fY   : 실제 좌표 (델타 이동량을 누적. 1회 이동량이 1px 미만이어도 사라지지 않음)
//   _shX, _shY : 정수 좌표 (패킷, 공격 판정, 섹터 계산용). 항상 _fX, _fY 를 정수로 바꾼 값
//---------------------------------------------------------------
struct st_CHARACTER
{
    st_SESSION*     _pSession;
    unsigned int    _dwSessionID;
    unsigned int    _dwAction;
    unsigned char   _byDirection;
    float           _fX;
    float           _fY;
    short           _shX;
    short           _shY;
    char            _chHP;
};

bool contentsInit();
bool Update();			// 메인 루프에서 매번 호출. 지난 Update 이후 흐른 시간(델타)만큼 로직 진행

//---------------------------------------------------------------
// 패킷 처리
//
// 각 프로시저는 페이로드 크기가 프로토콜 구조체 크기와 같은지 먼저 확인한다.
// → 깨지거나 조작된 패킷에서 >> 가 데이터 밖을 읽지 않게
//---------------------------------------------------------------
bool packetProc(st_SESSION* session, unsigned char packetType, SerializationBuffer* packet);

// 네트워크 라이브러리 호출
bool createCharacter(st_SESSION* session);      // 접속 직후 : 캐릭터 생성 + 생성 패킷 송수신
bool deleteCharacter(st_SESSION* session);      // 세션 삭제 직전 : 주변에 삭제 패킷 + 캐릭터 삭제

st_CHARACTER* findCharacter(unsigned int sessionID);

//---------------------------------------------------------------
// 송신 (sendPacket_Unicast 는 네트워크부)
//
// sendPacket_Broadcast : session 을 뺀 전체. session 이 nullptr 이면 전원
// sendPacket_Around    : session 캐릭터의 주변. sendMe 가 true 면 본인 포함
//---------------------------------------------------------------
bool sendPacket_Broadcast(st_SESSION* session, SerializationBuffer* packet);
bool sendPacket_Around(st_SESSION* session, SerializationBuffer* packet, bool sendMe = false);