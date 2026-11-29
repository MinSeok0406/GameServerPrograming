#pragma once

class RingBuffer
{
public:
	enum { DEFAULT_SIZE = 10000 };

	RingBuffer();
	explicit RingBuffer(int pBufferSize);
	~RingBuffer();

	// 원시 버퍼를 소유하므로 복사/이동 금지 (얕은 복사 → double free 방지)
	RingBuffer(const RingBuffer&) = delete;
	RingBuffer& operator=(const RingBuffer&) = delete;
	RingBuffer(RingBuffer&&) = delete;
	RingBuffer& operator=(RingBuffer&&) = delete;

	int		GetBufferSize() const { return totalSize; }
	int		GetUseSize() const { return size; }					// 현재 사용중인 용량 얻기.
	int		GetFreeSize() const { return totalSize - size; }	// 현재 버퍼에 남은 용량 얻기.

	int		Enqueue(const char* chpData, int pSize);	// readPos 에 데이터 넣음. readPos 이동.
	int		Dequeue(char* chpDest, int pSize);			// writePos 에서 데이터 꺼냄. writePos 이동.
	int		Peek(char* chpDest, int pSize) const;		// writePos 에서 데이터 읽어옴. writePos 고정.
	void	ClearBuffer();								// 버퍼의 모든 데이터 삭제.

	int		DirectEnqueueSize() const;					// readPos 에서 끊기지 않고 넣을 수 있는 길이.
	int		DirectDequeueSize() const;					// writePos 에서 끊기지 않고 꺼낼 수 있는 길이.
	int		MoveRear(int pSize);						// readPos 이동 (데이터 추가 확정).
	int		MoveFront(int pSize);						// writePos 이동 (데이터 삭제).

	char* GetFrontBufferPtr() { return writePos; }	// writePos 포인터 (데이터를 꺼내는 위치).
	char* GetRearBufferPtr() { return readPos; }		// readPos 포인터 (데이터를 넣는 위치).

private:
	char* buf;
	int		totalSize;
	int		size;
	char* writePos;	// Front : 데이터를 꺼내는 위치
	char* readPos;	// Rear  : 데이터를 넣는 위치
};