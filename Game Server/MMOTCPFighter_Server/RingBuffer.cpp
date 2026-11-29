#include "RingBuffer.h"
#include <cstdlib>
#include <cstring>

RingBuffer::RingBuffer() : RingBuffer(DEFAULT_SIZE)
{}

RingBuffer::RingBuffer(int pBufferSize)
{
	buf = (char*)malloc(pBufferSize);
	totalSize = pBufferSize;
	size = 0;
	writePos = buf;
	readPos = buf;
}

RingBuffer::~RingBuffer()
{
	free(buf);
	writePos = nullptr;
	readPos = nullptr;
}

int RingBuffer::Enqueue(const char* chpData, int pSize)
{
	if (pSize <= 0 || pSize > GetFreeSize())
	{
		return 0;
	}

	int toEnd = (int)(buf + totalSize - readPos);		// readPos ~ 버퍼 끝
	if (pSize <= toEnd)
	{
		memcpy(readPos, chpData, pSize);
	}
	else
	{
		memcpy(readPos, chpData, toEnd);					// 끝까지
		memcpy(buf, chpData + toEnd, pSize - toEnd);		// 나머지는 처음부터
	}

	MoveRear(pSize);
	return pSize;
}

int RingBuffer::Peek(char* chpDest, int pSize) const
{
	if (pSize <= 0 || pSize > size)
	{
		return 0;
	}

	int toEnd = (int)(buf + totalSize - writePos);		// writePos ~ 버퍼 끝
	if (pSize <= toEnd)
	{
		memcpy(chpDest, writePos, pSize);
	}
	else
	{
		memcpy(chpDest, writePos, toEnd);
		memcpy(chpDest + toEnd, buf, pSize - toEnd);
	}

	return pSize;
}

int RingBuffer::Dequeue(char* chpDest, int pSize)
{
	if (Peek(chpDest, pSize) == 0)
	{
		return 0;
	}

	MoveFront(pSize);
	return pSize;
}

void RingBuffer::ClearBuffer()
{
	size = 0;
	writePos = buf;
	readPos = buf;
}

int RingBuffer::DirectEnqueueSize() const
{
	int toEnd = (int)(buf + totalSize - readPos);
	int freeSize = GetFreeSize();
	return freeSize < toEnd ? freeSize : toEnd;
}

int RingBuffer::DirectDequeueSize() const
{
	int toEnd = (int)(buf + totalSize - writePos);
	return size < toEnd ? size : toEnd;
}

int RingBuffer::MoveRear(int pSize)
{
	if (pSize < 0 || pSize > GetFreeSize())
	{
		return 0;
	}

	// 포인터를 버퍼 끝 너머로 먼저 옮기지 않도록 오프셋으로 계산
	int offset = (int)(readPos - buf) + pSize;
	if (offset >= totalSize)
	{
		offset -= totalSize;
	}
	readPos = buf + offset;
	size += pSize;

	return pSize;
}

int RingBuffer::MoveFront(int pSize)
{
	if (pSize < 0 || pSize > size)
	{
		return 0;
	}

	int offset = (int)(writePos - buf) + pSize;
	if (offset >= totalSize)
	{
		offset -= totalSize;
	}
	writePos = buf + offset;
	size -= pSize;

	// 비었으면 위치를 처음으로 → 다음 recv 의 DirectEnqueueSize 가 최대가 됨 (단일 스레드라 안전)
	if (size == 0)
	{
		writePos = buf;
		readPos = buf;
	}

	return pSize;
}
