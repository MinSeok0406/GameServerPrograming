/*//---------------------------------------------------------------
// 0단계 장시간 검증: RingBuffer / SerializationBuffer
//
// 실행: test_buffers.exe [초] [시드]
//   - 인자 없음   : 3600초(1시간) 동안 라운드를 계속 반복
//   - [초]        : 원하는 시간만큼 반복 (예: test_buffers.exe 60)
//   - [초] [시드] : 그 시드의 라운드 하나만 실행 → 실패 재현용
//
// 라운드 안의 모든 무작위 값은 라운드 시드 하나로만 결정된다.
// 실패하면 시드를 출력하므로 "test_buffers.exe 0 <시드>" 로 똑같이 재현된다.
// 디버거가 붙어 있으면 실패 지점에서 바로 멈춘다.
//
// 한 라운드 구성
//   1) RingBuffer 모델 테스트       : 정답 모델(std::deque)과 매 연산 비교
//   2) SerializationBuffer 모델 테스트: 정답 모델(std::vector)과 매 연산 비교
//   3) 송수신 시뮬레이션            : 공식 Protocol.h 패킷 전 종류를
//                                     세션 쌍(SendQ → RecvQ) 여러 개로 주고받으며
//                                     서버 수신부와 같은 순서로 파싱, 필드 값까지 비교.
//                                     패킷 코드 바이트를 일부러 망가뜨려 끊김 처리도 확인
//
// 빌드: 콘솔 프로젝트(플랫폼 x64), 아래 파일 추가
//       test_buffers.cpp, RingBuffer.cpp, SerializationBuffer.cpp (+ 공식 Protocol.h)
//
// 권장: 두 구성으로 각각 1시간씩
//   A) Debug + Address Sanitizer(/fsanitize=address) : 버퍼 밖 접근, 해제 후 사용 검출
//   B) Debug (ASan 끔)                                : 라운드마다 메모리 누수 검사 (CRT 디버그 힙)
//---------------------------------------------------------------
#include "Protocol.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <deque>
#include <vector>
#include <memory>
#include <random>

#if defined(_DEBUG) && !defined(__SANITIZE_ADDRESS__)
#define USE_CRT_LEAK_CHECK
#include <crtdbg.h>
#endif

typedef std::mt19937_64 Rng;

static int Rand(Rng& rng, int lo, int hi)		// [lo, hi]
{
	return lo + (int)(rng() % (unsigned long long)(hi - lo + 1));
}

static bool Chance(Rng& rng, int percent)
{
	return (int)(rng() % 100) < percent;
}

//---------------------------------------------------------------
// 통계 / 실패 보고
//---------------------------------------------------------------
struct st_STATS
{
	unsigned long long rounds;
	unsigned long long ringOps;
	unsigned long long serialOps;
	unsigned long long packets;
	unsigned long long bytes;
	unsigned long long disconnects;
};
static st_STATS g_stats;

struct st_FAIL_CONTEXT
{
	const char* test;
	unsigned long long	seed;
	unsigned long long	step;
};
static st_FAIL_CONTEXT g_ctx;

static void ReportFail(const char* expr, const char* file, int line)
{
	printf("\n\n!!!!!!!!!! FAIL !!!!!!!!!!\n");
	printf("  test  : %s\n", g_ctx.test);
	printf("  seed  : %llu\n", g_ctx.seed);
	printf("  step  : %llu\n", g_ctx.step);
	printf("  where : %s(%d)\n", file, line);
	printf("  expr  : %s\n", expr);
	printf("  repro : test_buffers.exe 0 %llu\n", g_ctx.seed);

	if (IsDebuggerPresent())
	{
		__debugbreak();
	}
}

#define CHECK(cond)                                         \
	do {                                                    \
		if (!(cond)) {                                      \
			ReportFail(#cond, __FILE__, __LINE__);          \
			return false;                                   \
		}                                                   \
	} while (0)


//===============================================================
// 1) RingBuffer 모델 테스트
//===============================================================
static bool RunRingBufferModel(Rng& rng)
{
	g_ctx.test = "RingBuffer model";

	// 용량: 0, 1 같은 극단값과 무작위 값을 섞음
	static const int capTable[] = { 0, 1, 2, 3, 7, 13, 16, 97, 256, 1000, 4096, 10007 };
	const int cap = Chance(rng, 30) ? Rand(rng, 1, 20000) : capTable[rng() % _countof(capTable)];

	RingBuffer rb(cap);
	std::deque<char> ref;							// 정답 모델
	std::vector<char> tmp((size_t)cap + 64);
	BYTE seq = (BYTE)rng();

	// 넣기 비율. 높으면 주로 가득 찬 상태, 낮으면 주로 빈 상태에서 동작
	const int produceBias = Rand(rng, 5, 95);
	const int STEPS = 20000;

	// 경계값 위주로 크기 선택 (avail = 지금 넣거나 꺼낼 수 있는 양)
	auto pickSize = [&](int avail) -> int
		{
			switch (rng() % 10)
			{
			case 0:		return 0;
			case 1:		return -Rand(rng, 1, 5);
			case 2:		return avail;					// 정확히 경계
			case 3:		return avail + 1;				// 경계 + 1
			case 4:		return cap;
			case 5:		return cap + Rand(rng, 1, 10);
			default:	return avail > 0 ? Rand(rng, 1, avail) : Rand(rng, 0, 3);
			}
		};

	for (int step = 0; step < STEPS; ++step)
	{
		g_ctx.step = step;
		const int useSize = (int)ref.size();
		const int freeSize = cap - useSize;
		const int kind = Rand(rng, 0, 99);

		if (Chance(rng, produceBias))
		{
			if (kind < 50)
			{
				// Enqueue
				int size = pickSize(freeSize);
				for (int i = 0; i < size; ++i) tmp[i] = (char)seq++;
				int ret = rb.Enqueue(tmp.data(), size);
				if (size > 0 && size <= freeSize)
				{
					CHECK(ret == size);
					ref.insert(ref.end(), tmp.begin(), tmp.begin() + size);
				}
				else
				{
					CHECK(ret == 0);
				}
			}
			else
			{
				// recv 흉내: readPos 에 직접 쓰고 MoveRear
				int direct = rb.DirectEnqueueSize();
				CHECK(direct >= 0 && direct <= freeSize);

				// 쓸 수 있다고 한 영역 전체에 써 본다 → 크기가 틀렸으면 ASan 이 잡음
				char* p = rb.GetRearBufferPtr();
				for (int i = 0; i < direct; ++i) p[i] = (char)(seq + i);

				int n = Chance(rng, 50) ? direct : (direct > 0 ? Rand(rng, 0, direct) : 0);
				for (int i = 0; i < n; ++i) ref.push_back((char)(seq + i));
				seq = (BYTE)(seq + n);
				CHECK(rb.MoveRear(n) == n);
			}
		}
		else
		{
			if (kind < 35)
			{
				// Dequeue
				int size = pickSize(useSize);
				int ret = rb.Dequeue(tmp.data(), size);
				if (size > 0 && size <= useSize)
				{
					CHECK(ret == size);
					for (int i = 0; i < size; ++i)
					{
						CHECK(tmp[i] == ref.front());
						ref.pop_front();
					}
				}
				else
				{
					CHECK(ret == 0);
				}
			}
			else if (kind < 55)
			{
				// Peek (지워지면 안 됨)
				int size = pickSize(useSize);
				int ret = rb.Peek(tmp.data(), size);
				if (size > 0 && size <= useSize)
				{
					CHECK(ret == size);
					for (int i = 0; i < size; ++i) CHECK(tmp[i] == ref[i]);
				}
				else
				{
					CHECK(ret == 0);
				}
			}
			else if (kind < 93)
			{
				// send 흉내: writePos 에서 직접 읽고 MoveFront
				int direct = rb.DirectDequeueSize();
				CHECK(direct >= 0 && direct <= useSize);

				// 읽을 수 있다고 한 영역 전체를 읽어 본다
				const char* p = rb.GetFrontBufferPtr();
				for (int i = 0; i < direct; ++i) CHECK(p[i] == ref[i]);

				int n = Chance(rng, 50) ? direct : (direct > 0 ? Rand(rng, 0, direct) : 0);
				CHECK(rb.MoveFront(n) == n);
				ref.erase(ref.begin(), ref.begin() + n);
			}
			else if (kind < 95)
			{
				rb.ClearBuffer();
				ref.clear();
			}
			else
			{
				// 범위 밖 이동은 거부되고 상태도 그대로여야 함
				CHECK(rb.MoveRear(freeSize + 1) == 0);
				CHECK(rb.MoveFront(useSize + 1) == 0);
				CHECK(rb.MoveRear(-1) == 0);
				CHECK(rb.MoveFront(-1) == 0);
			}
		}

		//--------------------------------------------------
		// 매 연산 후 불변식
		//--------------------------------------------------
		const int use = (int)ref.size();
		CHECK(rb.GetBufferSize() == cap);
		CHECK(rb.GetUseSize() == use);
		CHECK(rb.GetFreeSize() == cap - use);

		const int de = rb.DirectEnqueueSize();
		const int dd = rb.DirectDequeueSize();
		CHECK(de >= 0 && de <= rb.GetFreeSize());
		CHECK(dd >= 0 && dd <= rb.GetUseSize());
		CHECK(rb.GetFreeSize() == 0 || de > 0);		// 빈 공간이 있는데 0 이면 recv(len 0) → 끊김 오판
		CHECK(rb.GetUseSize() == 0 || dd > 0);		// 데이터가 있는데 0 이면 send 가 멈춤
		if (use == 0)
		{
			CHECK(de == cap);						// 비면 처음으로 돌아가므로 한 번에 전부 받을 수 있어야 함
		}
		else
		{
			CHECK(*rb.GetFrontBufferPtr() == ref.front());
		}

		// 주기적으로 전체 내용 비교
		if ((step & 255) == 0 && use > 0)
		{
			CHECK(rb.Peek(tmp.data(), use) == use);
			for (int i = 0; i < use; ++i) CHECK(tmp[i] == ref[i]);
		}

		++g_stats.ringOps;
	}

	return true;
}


//===============================================================
// 2) SerializationBuffer 모델 테스트
//===============================================================

// 실수형은 무작위 비트가 NaN 이 될 수 있으므로 정상 값으로 바꿈
static void FixNan(float& v) { if (v != v) v = 1.5f; }
static void FixNan(double& v) { if (v != v) v = 1.5; }
template <typename T> static void FixNan(T&) {}

template <typename T>
static bool PutTyped(SerializationBuffer& p, std::vector<char>& model, Rng& rng)
{
	unsigned long long bits = rng();
	T v;
	memcpy(&v, &bits, sizeof(T));
	FixNan(v);

	p << v;

	const char* b = reinterpret_cast<const char*>(&v);
	model.insert(model.end(), b, b + sizeof(T));
	return true;
}

template <typename T>
static bool GetTyped(SerializationBuffer& p, std::vector<char>& model, size_t& rd, bool& modelErr)
{
	T v;
	memset(&v, 0xCD, sizeof(T));
	p >> v;

	if (model.size() - rd >= sizeof(T))
	{
		CHECK(memcmp(&v, model.data() + rd, sizeof(T)) == 0);
		rd += sizeof(T);
	}
	else
	{
		// 모자라면: 실패 플래그 + 값은 0, 모델은 그대로
		modelErr = true;
		T zero {};
		CHECK(memcmp(&v, &zero, sizeof(T)) == 0);
	}
	return true;
}

static bool PutRandomTyped(SerializationBuffer& p, std::vector<char>& m, Rng& rng)
{
	switch (rng() % 10)
	{
	case 0:	return PutTyped<char>(p, m, rng);
	case 1:	return PutTyped<BYTE>(p, m, rng);
	case 2:	return PutTyped<short>(p, m, rng);
	case 3:	return PutTyped<WORD>(p, m, rng);
	case 4:	return PutTyped<int>(p, m, rng);
	case 5:	return PutTyped<DWORD>(p, m, rng);
	case 6:	return PutTyped<__int64>(p, m, rng);
	case 7:	return PutTyped<unsigned __int64>(p, m, rng);
	case 8:	return PutTyped<float>(p, m, rng);
	default:return PutTyped<double>(p, m, rng);
	}
}

static bool GetRandomTyped(SerializationBuffer& p, std::vector<char>& m, size_t& rd, bool& err, Rng& rng)
{
	switch (rng() % 10)
	{
	case 0:	return GetTyped<char>(p, m, rd, err);
	case 1:	return GetTyped<BYTE>(p, m, rd, err);
	case 2:	return GetTyped<short>(p, m, rd, err);
	case 3:	return GetTyped<WORD>(p, m, rd, err);
	case 4:	return GetTyped<int>(p, m, rd, err);
	case 5:	return GetTyped<DWORD>(p, m, rd, err);
	case 6:	return GetTyped<__int64>(p, m, rd, err);
	case 7:	return GetTyped<unsigned __int64>(p, m, rd, err);
	case 8:	return GetTyped<float>(p, m, rd, err);
	default:return GetTyped<double>(p, m, rd, err);
	}
}

static bool RunSerializationModel(Rng& rng)
{
	g_ctx.test = "SerializationBuffer model";

	// 초기 크기: 0, 1 같은 극단값 포함 → realloc 확장 경로를 계속 지나가게 함
	static const int sizeTable[] = { 0, 1, 2, 3, 8, 64, SerializationBuffer::BUFFER_DEFAULT };
	const int initSize = Chance(rng, 30) ? Rand(rng, 1, 4096) : sizeTable[rng() % _countof(sizeTable)];

	SerializationBuffer p(initSize);
	std::vector<char> model;		// 넣은 데이터 전체
	size_t rd = 0;					// 모델에서 꺼낸 위치
	bool modelErr = false;			// 기대하는 실패 플래그
	std::vector<char> tmp(8192);

	const int STEPS = 20000;
	for (int step = 0; step < STEPS; ++step)
	{
		g_ctx.step = step;
		const int dataSize = (int)(model.size() - rd);
		const int kind = Rand(rng, 0, 99);

		if (kind < 28)
		{
			// operator<< (10가지 타입)
			if (!PutRandomTyped(p, model, rng)) return false;
		}
		else if (kind < 52)
		{
			// operator>> (모자라는 경우 포함)
			if (!GetRandomTyped(p, model, rd, modelErr, rng)) return false;
		}
		else if (kind < 59)
		{
			// putData
			int size = Rand(rng, -3, 300);
			for (int i = 0; i < size; ++i) tmp[i] = (char)rng();
			int ret = p.putData(tmp.data(), size);
			if (size < 0)
			{
				CHECK(ret == 0);
				modelErr = true;
			}
			else
			{
				CHECK(ret == size);
				model.insert(model.end(), tmp.begin(), tmp.begin() + size);
			}
		}
		else if (kind < 66)
		{
			// getData (경계값 위주)
			int size;
			switch (rng() % 4)
			{
			case 0:		size = Rand(rng, -3, 0); break;
			case 1:		size = dataSize; break;
			case 2:		size = dataSize + 1; break;
			default:	size = dataSize > 0 ? Rand(rng, 1, dataSize) : 1; break;
			}
			if (size > (int)tmp.size()) size = (int)tmp.size();

			int ret = p.getData(tmp.data(), size);
			if (size == 0)
			{
				CHECK(ret == 0);
			}
			else if (size < 0 || size > dataSize)
			{
				CHECK(ret == 0);
				modelErr = true;
			}
			else
			{
				CHECK(ret == size);
				CHECK(memcmp(tmp.data(), model.data() + rd, size) == 0);
				rd += size;
			}
		}
		else if (kind < 73)
		{
			// 외부에서 직접 채우기: getReadPtr 에 쓰고 moveReadPos
			const int freeSize = p.getFreeSize();
			CHECK(freeSize >= 0);

			int n;
			switch (rng() % 4)
			{
			case 0:		n = freeSize; break;
			case 1:		n = freeSize + 1; break;
			case 2:		n = -1; break;
			default:	n = freeSize > 0 ? Rand(rng, 0, freeSize < 512 ? freeSize : 512) : 0; break;
			}

			if (n >= 0 && n <= freeSize)
			{
				char* w = p.getReadPtr();
				if (freeSize > 0)
				{
					w[freeSize - 1] = 0x5A;		// 남은 공간 끝 바이트를 건드려 봄 → 크기가 틀렸으면 ASan 이 잡음
				}
				for (int i = 0; i < n; ++i)
				{
					w[i] = (char)rng();
					model.push_back(w[i]);
				}
				CHECK(p.moveReadPos(n) == n);
			}
			else
			{
				CHECK(p.moveReadPos(n) == 0);
				modelErr = true;
			}
		}
		else if (kind < 79)
		{
			// 건너뛰기: moveWritePos
			int n;
			switch (rng() % 4)
			{
			case 0:		n = dataSize; break;
			case 1:		n = dataSize + 1; break;
			case 2:		n = -1; break;
			default:	n = dataSize > 0 ? Rand(rng, 0, dataSize) : 0; break;
			}

			if (n >= 0 && n <= dataSize)
			{
				CHECK(p.moveWritePos(n) == n);
				rd += n;
			}
			else
			{
				CHECK(p.moveWritePos(n) == 0);
				modelErr = true;
			}
		}
		else if (kind < 91)
		{
			// 헤더 자리 미리 잡기
			const int hs = Chance(rng, 5) ? Rand(rng, -2, 0) : Rand(rng, 1, 8);
			if (hs <= 0)
			{
				CHECK(!p.setHeaderSize(hs));
				modelErr = true;
			}
			else
			{
				CHECK(p.setHeaderSize(hs));
				const size_t headerAt = model.size();
				model.insert(model.end(), (size_t)hs, 0);		// 자리만 (곧 채움)

				// 페이로드
				const int payload = Rand(rng, 0, 40);
				for (int i = 0; i < payload; ++i)
				{
					BYTE b = (BYTE)rng();
					p << b;
					model.push_back((char)b);
				}

				CHECK(p.headerWritePos());

				const bool overflow = Chance(rng, 10);			// 헤더 자리보다 많이 쓰는 경우
				const int headerBytes = overflow ? hs + Rand(rng, 1, 3) : hs;
				for (int i = 0; i < headerBytes; ++i)
				{
					BYTE b = (BYTE)rng();
					p << b;
					if (i < hs) model[headerAt + i] = (char)b;
				}

				const bool ok = p.posReset();
				if (!overflow)
				{
					CHECK(ok == !modelErr);			// 반환값 = 지금까지 실패가 없었는가
				}
				else
				{
					CHECK(!ok);
					CHECK(p.isError());
					// 페이로드를 덮어쓴 상태이므로 처음부터 다시
					p.clear();
					model.clear();
					rd = 0;
					modelErr = false;
				}
			}
		}
		else if (kind < 93)
		{
			p.clear();
			model.clear();
			rd = 0;
			modelErr = false;
		}
		// 나머지: 아무것도 안 함 (상태 유지 확인)

		//--------------------------------------------------
		// 매 연산 후 불변식
		//--------------------------------------------------
		const int expectSize = (int)(model.size() - rd);
		CHECK(p.getDataSize() == expectSize);
		CHECK(p.isError() == modelErr);
		CHECK(p.getFreeSize() >= 0);
		CHECK(p.getBufferSize() >= p.getDataSize());

		if ((step & 63) == 0 && expectSize > 0)
		{
			CHECK(memcmp(p.getWritePtr(), model.data() + rd, expectSize) == 0);
		}

		// 모델이 너무 커지지 않게
		if (model.size() > 60000)
		{
			p.clear();
			model.clear();
			rd = 0;
			modelErr = false;
		}

		++g_stats.serialOps;
	}

	return true;
}


//===============================================================
// 3) 송수신 시뮬레이션
//===============================================================

// 공식 Protocol.h 의 패킷별 필드 구성 (바이트 크기)
struct st_PACKET_DEF
{
	BYTE	type;
	int		fieldCount;
	BYTE	fieldSize[5];
};

static const st_PACKET_DEF g_packetDefs[] =
{
	{ dfPACKET_SC_CREATE_MY_CHARACTER,		5, { 4, 1, 2, 2, 1 } },
	{ dfPACKET_SC_CREATE_OTHER_CHARACTER,	5, { 4, 1, 2, 2, 1 } },
	{ dfPACKET_SC_DELETE_CHARACTER,			1, { 4 } },
	{ dfPACKET_CS_MOVE_START,				3, { 1, 2, 2 } },
	{ dfPACKET_SC_MOVE_START,				4, { 4, 1, 2, 2 } },
	{ dfPACKET_CS_MOVE_STOP,				3, { 1, 2, 2 } },
	{ dfPACKET_SC_MOVE_STOP,				4, { 4, 1, 2, 2 } },
	{ dfPACKET_CS_ATTACK1,					3, { 1, 2, 2 } },
	{ dfPACKET_SC_ATTACK1,					4, { 4, 1, 2, 2 } },
	{ dfPACKET_CS_ATTACK2,					3, { 1, 2, 2 } },
	{ dfPACKET_SC_ATTACK2,					4, { 4, 1, 2, 2 } },
	{ dfPACKET_CS_ATTACK3,					3, { 1, 2, 2 } },
	{ dfPACKET_SC_ATTACK3,					4, { 4, 1, 2, 2 } },
	{ dfPACKET_SC_DAMAGE,					3, { 4, 4, 1 } },
	{ dfPACKET_SC_SYNC,						3, { 4, 2, 2 } },
	{ dfPACKET_CS_ECHO,						1, { 4 } },
	{ dfPACKET_SC_ECHO,						1, { 4 } },
};

static const int dfMAX_PACKET_SIZE = (int)sizeof(st_HEADER) + 10;	// CREATE 계열 13바이트

static const st_PACKET_DEF* FindDef(BYTE type)
{
	for (const st_PACKET_DEF& def : g_packetDefs)
	{
		if (def.type == type) return &def;
	}
	return nullptr;
}

struct st_EXPECTED_PACKET
{
	BYTE				type;
	BYTE				size;
	unsigned long long	field[5];
};

struct st_SESSION_PAIR
{
	std::unique_ptr<RingBuffer>		sendQ;		// 보내는 쪽
	std::unique_ptr<RingBuffer>		recvQ;		// 받는 쪽
	std::deque<st_EXPECTED_PACKET>	expected;	// 보낸 순서대로 받아야 할 패킷
	bool							corrupted;	// 코드 바이트를 일부러 망가뜨렸는가
};

static void WriteField(SerializationBuffer& p, int size, unsigned long long v)
{
	switch (size)
	{
	case 1:	p << (BYTE)v; break;
	case 2:	p << (short)v; break;
	case 4:	p << (DWORD)v; break;
	}
}

static unsigned long long ReadField(SerializationBuffer& p, int size)
{
	switch (size)
	{
	case 1: { BYTE v; p >> v; return v; }
	case 2: { short v; p >> v; return (unsigned short)v; }
	case 4: { DWORD v; p >> v; return v; }
	}
	return 0xFFFFFFFFFFFFFFFFULL;
}

// 패킷 생성: 헤더를 먼저 쓰는 방식 / 헤더 자리를 미리 잡는 방식을 섞음
static bool MakePacket(SerializationBuffer& p, const st_PACKET_DEF& def, st_EXPECTED_PACKET& e, Rng& rng)
{
	e.type = def.type;
	e.size = 0;
	for (int i = 0; i < def.fieldCount; ++i)
	{
		const unsigned long long mask = (def.fieldSize[i] == 4) ? 0xFFFFFFFFULL : ((1ULL << (def.fieldSize[i] * 8)) - 1);
		e.field[i] = rng() & mask;
		e.size = (BYTE)(e.size + def.fieldSize[i]);
	}

	p.clear();
	if (Chance(rng, 50))
	{
		st_HEADER h { dfNETWORK_PACKET_CODE, e.size, def.type };
		p.putData((const char*)&h, sizeof(h));
		for (int i = 0; i < def.fieldCount; ++i) WriteField(p, def.fieldSize[i], e.field[i]);
	}
	else
	{
		CHECK(p.setHeaderSize(sizeof(st_HEADER)));
		for (int i = 0; i < def.fieldCount; ++i) WriteField(p, def.fieldSize[i], e.field[i]);
		BYTE payloadSize = (BYTE)(p.getDataSize() - sizeof(st_HEADER));
		CHECK(p.headerWritePos());
		p << (BYTE)dfNETWORK_PACKET_CODE << payloadSize << def.type;
		CHECK(p.posReset());
	}

	CHECK(!p.isError());
	CHECK(p.getDataSize() == (int)sizeof(st_HEADER) + e.size);
	return true;
}

// SendQ → RecvQ 로 일부 옮김 (네트워크 대신)
static bool Transfer(st_SESSION_PAIR& pr, Rng& rng, bool drainAll)
{
	RingBuffer& s = *pr.sendQ;
	RingBuffer& r = *pr.recvQ;

	int dd = s.DirectDequeueSize();
	int de = r.DirectEnqueueSize();
	int n = dd < de ? dd : de;
	if (n <= 0) return true;

	if (drainAll || Chance(rng, 70))
	{
		// Direct 포인터 경로 (실제 send / recv 와 같은 방식)
		if (!drainAll)
		{
			switch (rng() % 3)
			{
			case 0:		break;						// 가능한 만큼 한 번에
			case 1:		n = 1; break;				// 1바이트씩
			default:	n = Rand(rng, 1, n); break;
			}
		}
		memcpy(r.GetRearBufferPtr(), s.GetFrontBufferPtr(), n);
		CHECK(r.MoveRear(n) == n);
		CHECK(s.MoveFront(n) == n);
	}
	else
	{
		// Dequeue → Enqueue 경로 (버퍼 끝에서 끊기는 위치를 넘어서 옮김)
		char tmp[8192];
		int m = s.GetUseSize() < r.GetFreeSize() ? s.GetUseSize() : r.GetFreeSize();
		if (m > (int)sizeof(tmp)) m = (int)sizeof(tmp);
		m = Rand(rng, 1, m);
		CHECK(s.Dequeue(tmp, m) == m);
		CHECK(r.Enqueue(tmp, m) == m);
		n = m;
	}

	g_stats.bytes += n;
	return true;
}

// 서버 수신부와 같은 순서: 헤더 Peek → 코드 확인 → 전부 왔는지 확인 → 꺼내기 → 필드 파싱
static bool ParseAll(st_SESSION_PAIR& pr, SerializationBuffer& recvPacket)
{
	RingBuffer& r = *pr.recvQ;

	while (true)
	{
		st_HEADER h;
		if (r.GetUseSize() < (int)sizeof(h)) break;
		CHECK(r.Peek((char*)&h, sizeof(h)) == (int)sizeof(h));

		if (h._byCode != dfNETWORK_PACKET_CODE)
		{
			// 일부러 망가뜨린 경우에만 나와야 함 → 연결 끊기 흉내
			CHECK(pr.corrupted);
			pr.sendQ->ClearBuffer();
			r.ClearBuffer();
			pr.expected.clear();
			pr.corrupted = false;
			++g_stats.disconnects;
			return true;
		}

		CHECK(!pr.expected.empty());
		const st_EXPECTED_PACKET& e = pr.expected.front();
		CHECK(h._byType == e.type);
		CHECK(h._bySize == e.size);

		if (r.GetUseSize() < (int)sizeof(h) + h._bySize) break;

		CHECK(r.MoveFront(sizeof(h)) == (int)sizeof(h));
		recvPacket.clear();
		CHECK(r.Dequeue(recvPacket.getReadPtr(), h._bySize) == h._bySize);
		CHECK(recvPacket.moveReadPos(h._bySize) == h._bySize);

		const st_PACKET_DEF* def = FindDef(h._byType);
		CHECK(def != nullptr);
		for (int i = 0; i < def->fieldCount; ++i)
		{
			CHECK(ReadField(recvPacket, def->fieldSize[i]) == e.field[i]);
		}
		CHECK(!recvPacket.isError());
		CHECK(recvPacket.getDataSize() == 0);

		pr.expected.pop_front();
		++g_stats.packets;
	}

	return true;
}

static bool RunNetworkSim(Rng& rng)
{
	g_ctx.test = "Network simulation";

	// 큐 용량: 최대 패킷 하나는 들어가야 함. 딱 그 크기인 경우도 섞음
	auto pickCap = [&]() -> int
		{
			return Chance(rng, 10) ? dfMAX_PACKET_SIZE : Rand(rng, dfMAX_PACKET_SIZE, 4096);
		};

	const int pairCount = Rand(rng, 1, 32);
	std::vector<st_SESSION_PAIR> pairs(pairCount);
	for (st_SESSION_PAIR& pr : pairs)
	{
		pr.sendQ.reset(new RingBuffer(pickCap()));
		pr.recvQ.reset(new RingBuffer(pickCap()));
		pr.corrupted = false;
	}

	SerializationBuffer packet;			// 기본 크기 생성자 사용
	SerializationBuffer recvPacket;
	const int TICKS = 3000;

	for (int tick = 0; tick < TICKS; ++tick)
	{
		g_ctx.step = tick;
		for (st_SESSION_PAIR& pr : pairs)
		{
			// 1) 패킷 생성 → SendQ
			const int gen = Rand(rng, 0, 4);
			for (int g = 0; g < gen; ++g)
			{
				const st_PACKET_DEF& def = g_packetDefs[rng() % _countof(g_packetDefs)];
				st_EXPECTED_PACKET e;
				if (!MakePacket(packet, def, e, rng)) return false;

				const int before = pr.sendQ->GetUseSize();
				const int ret = pr.sendQ->Enqueue(packet.getWritePtr(), packet.getDataSize());
				if (ret == 0)
				{
					// 자리 부족 → 아무것도 안 들어가야 함
					CHECK(pr.sendQ->GetFreeSize() < packet.getDataSize());
					CHECK(pr.sendQ->GetUseSize() == before);
					break;
				}
				CHECK(ret == packet.getDataSize());
				pr.expected.push_back(e);
			}

			// 2) 전송
			if (!Transfer(pr, rng, false)) return false;

			// 3) 수신 파싱
			if (!ParseAll(pr, recvPacket)) return false;

			// 4) 드물게 코드 바이트를 망가뜨림 (파싱 직후라 front 는 항상 헤더 시작)
			if (!pr.corrupted && pr.recvQ->GetUseSize() > 0 && rng() % 2000 == 0)
			{
				pr.recvQ->GetFrontBufferPtr()[0] ^= (char)0xFF;
				pr.corrupted = true;
			}
		}
	}

	// 남은 것 전부 받아서 확인
	for (st_SESSION_PAIR& pr : pairs)
	{
		for (int guard = 0; pr.sendQ->GetUseSize() > 0 || pr.recvQ->GetUseSize() > 0; ++guard)
		{
			CHECK(guard < 100000);
			if (!Transfer(pr, rng, true)) return false;
			if (!ParseAll(pr, recvPacket)) return false;
		}
		CHECK(pr.expected.empty());
		CHECK(!pr.corrupted);
	}

	return true;
}


//===============================================================
// 라운드 / 메인
//===============================================================
static bool RunRound(unsigned long long seed)
{
	g_ctx.seed = seed;
	g_ctx.step = 0;
	Rng rng(seed);

#ifdef USE_CRT_LEAK_CHECK
	_CrtMemState before, after, diff;
	_CrtMemCheckpoint(&before);
#endif

	bool ok = RunRingBufferModel(rng)
		&& RunSerializationModel(rng)
		&& RunNetworkSim(rng);

#ifdef USE_CRT_LEAK_CHECK
	_CrtMemCheckpoint(&after);
	if (ok && _CrtMemDifference(&diff, &before, &after)
		&& (diff.lCounts[_NORMAL_BLOCK] != 0 || diff.lSizes[_NORMAL_BLOCK] != 0))
	{
		g_ctx.test = "Memory leak check";
		ReportFail("no leaked _NORMAL_BLOCK in round", __FILE__, __LINE__);
		_CrtMemDumpStatistics(&diff);
		ok = false;
	}
#endif

	return ok;
}

static void PrintTime(unsigned long long ms)
{
	unsigned long long s = ms / 1000;
	printf("%02llu:%02llu:%02llu", s / 3600, (s / 60) % 60, s % 60);
}

static void PrintProgress(unsigned long long elapsedMs, unsigned long long totalMs, unsigned long long seed)
{
	printf("[");
	PrintTime(elapsedMs);
	printf(" / ");
	PrintTime(totalMs);
	printf("] rounds %llu | ring %.1fM ops | serial %.1fM ops | packets %.1fM | %.1f MB | disconnect %llu | seed %llu\n",
		g_stats.rounds,
		g_stats.ringOps / 1e6,
		g_stats.serialOps / 1e6,
		g_stats.packets / 1e6,
		g_stats.bytes / (1024.0 * 1024.0),
		g_stats.disconnects,
		seed);
}

int wmain(int argc, wchar_t* argv[])
{
	unsigned long long seconds = 3600;
	if (argc >= 2)
	{
		seconds = wcstoull(argv[1], nullptr, 10);
	}

	const bool singleRound = (argc >= 3);
	unsigned long long baseSeed;
	if (singleRound)
	{
		baseSeed = wcstoull(argv[2], nullptr, 10);
	}
	else
	{
		std::random_device rd;
		baseSeed = ((unsigned long long)rd() << 32) | rd();
	}

	printf("==== RingBuffer / SerializationBuffer soak test ====\n");
	if (singleRound)
	{
		printf("mode      : single round (seed %llu)\n", baseSeed);
	}
	else
	{
		printf("mode      : %llu sec, base seed %llu\n", seconds, baseSeed);
	}
#ifdef __SANITIZE_ADDRESS__
	printf("ASan      : ON\n");
#else
	printf("ASan      : OFF\n");
#endif
#ifdef USE_CRT_LEAK_CHECK
	printf("leak check: ON (CRT debug heap)\n");
#else
	printf("leak check: OFF\n");
#endif
	printf("\n");

	const unsigned long long totalMs = seconds * 1000;
	const ULONGLONG start = GetTickCount64();
	ULONGLONG lastReport = start;
	unsigned long long seed = baseSeed;

	for (unsigned long long round = 0; ; ++round)
	{
		seed = baseSeed + round;
		if (!RunRound(seed))
		{
			return 1;
		}
		++g_stats.rounds;

		const ULONGLONG now = GetTickCount64();
		if (singleRound)
		{
			break;
		}
		if (now - lastReport >= 10000)
		{
			PrintProgress(now - start, totalMs, seed);
			lastReport = now;
		}
		if (now - start >= totalMs)
		{
			break;
		}
	}

	PrintProgress(GetTickCount64() - start, totalMs, seed);
	printf("\nALL PASSED\n");
	return 0;
}*/
