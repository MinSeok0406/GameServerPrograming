#pragma once
#include <WinSock2.h>
#include <Windows.h>

struct st_SESSION;
class SerializationBuffer;

//---------------------------------------------------------------
// 컨텐츠부 (게임 로직)
//
// 2단계: 델타 타임 Update 뼈대, packetProc (Echo)
// 3단계 이후: 캐릭터 관리, 이동 / 공격 / 섹터
//---------------------------------------------------------------
void contentsInit();
void Update();			// 메인 루프에서 매번 호출. 지난 Update 이후 흐른 시간(델타)만큼 로직 진행

//---------------------------------------------------------------
// 패킷 처리
//
// 각 프로시저는 페이로드 크기가 프로토콜 구조체 크기와 같은지 먼저 확인한다.
// → 깨지거나 조작된 패킷에서 >> 가 데이터 밖을 읽지 않게
//---------------------------------------------------------------
bool packetProc(st_SESSION* session, unsigned char packetType, SerializationBuffer* packet);