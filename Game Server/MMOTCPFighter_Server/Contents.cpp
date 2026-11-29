#include "Contents.h"
#include "GameDefine.h"
#include "Log.h"
#include "Monitor.h"

#pragma comment(lib, "Winmm.lib")

static unsigned int g_frameTick;	// 마지막으로 실행한 프레임의 기준 시각

static void updateFrame();

void contentsInit()
{
	g_frameTick = timeGetTime();
}

//---------------------------------------------------------------
// 게임 로직 업데이트 (25fps)
//
// 메인 루프는 Sleep 없이 최대한 빨리 돌면서 네트워크를 처리하고,
// 로직은 클라이언트 프레임과 같은 25fps 로만 실행한다.
//
// - g_frameTick 을 now 로 덮지 않고 40ms 씩 더한다
//   → 프레임이 조금 늦게 실행돼도 기준이 밀리지 않아 1초에 정확히 25번.
// - 밀린 프레임은 이번 호출에서 전부 실행한다 (while)
//   → 메인 루프 한 바퀴가 40ms 보다 오래 걸려도 (접속자가 많을 때)
//     서버 캐릭터가 클라이언트보다 느리게 움직이지 않는다.
// - 단, 1초 이상 밀리면 (디버거 정지 등) 따라잡지 않고 버린다.
//---------------------------------------------------------------
void Update()
{
	const unsigned int now = timeGetTime();
	const unsigned int elapsed = now - g_frameTick;
	if (elapsed < dfFRAME_MS)
	{
		return;
	}

	if (elapsed >= dfFRAME_SKIP_LIMIT_MS)
	{
		const unsigned int skip = elapsed / dfFRAME_MS - 1;
		g_monitor._totalFrameSkip += skip;
		_LOG(dfLOG_LEVEL_ERROR, L"Update delayed %u ms, skip %u frames", elapsed, skip);
		g_frameTick = now - dfFRAME_MS;		// 아래 while 에서 지금 1프레임만 실행
	}

	while (now - g_frameTick >= dfFRAME_MS)
	{
		g_frameTick += dfFRAME_MS;
		updateFrame();
		++g_monitor._frameCount;
	}
}

//---------------------------------------------------------------
// 1프레임 처리
//---------------------------------------------------------------
static void updateFrame()
{
	// TODO 3~5단계: 캐릭터 순회 → 사망 / 타임아웃 처리, 이동, 섹터 갱신
}
