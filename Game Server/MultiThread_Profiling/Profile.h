#pragma once
#include <Windows.h>

// ------------------------------------------------------------------
//  PROFILE_USE_DYNAMIC_TLS
//    1 (기본) : TlsAlloc / TlsGetValue / TlsSetValue  (동적 TLS)
//    0        : thread_local                          (정적 TLS)
// ------------------------------------------------------------------

#ifndef PROFILE_USE_DYNAMIC_TLS
	#define PROFILE_USE_DYNAMIC_TLS 1
#endif

#define PROFILE_MAX_SAMPLE		50
#define PROFILE_NAME_LEN		64
#define PROFILE_MAX_THREAD		64

struct PROFILE_SAMPLE
{
	bool			bUse;						// 슬롯 사용 여부
	WCHAR			szName[PROFILE_NAME_LEN];	// 샘플 이름

	LARGE_INTEGER	lStartTime;					// Begin 시점 QPC 값. 0이면 "열려있지 않음"

	__int64			iTotalTime;					// 누적 시간 (틱)
	__int64			iMin[2];					// [0] 최소, [1] 두 번째 최소 (틱)
	__int64			iMax[2];					// [0] 최대, [1] 두 번째 최대 (틱)

	__int64			iCall;						// End까지 정상 완료된 호출 횟수
};

// 스레드 하나가 독점하는 테이블
struct alignas(64) THREAD_PROFILE
{
	unsigned long dwThreadId;
	PROFILE_SAMPLE samples[PROFILE_MAX_SAMPLE];
};

// 하나의 함수 Profiling 시작, 끝 함수.
void ProfileBegin(const WCHAR* szName);
void ProfileEnd(const WCHAR* szName);

// 서버가 돌고 있는 중에 아무 스레드에서나 호출해도 된다. (워커는 멈추지 않는다)
// 스레드별 데이터만 출력한다.
void ProfileDataOutText(const WCHAR* szFileName);

// 프로파일링 된 데이터를 모두 초기화 한다.
void ProfileReset(void);

#ifdef PROFILE
#define PRO_BEGIN(TagName)	ProfileBegin(TagName)
#define PRO_END(TagName)	ProfileEnd(TagName)
#else
#define PRO_BEGIN(TagName)
#define PRO_END(TagName)
#endif