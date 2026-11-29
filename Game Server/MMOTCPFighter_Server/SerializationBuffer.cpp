#include "SerializationBuffer.h"
#include <cstdlib>
#include <cstring>

SerializationBuffer::SerializationBuffer() : SerializationBuffer(BUFFER_DEFAULT)
{}

SerializationBuffer::SerializationBuffer(int buffersize)
	: _buffer((char*)malloc(buffersize))
	, _bufferSize(buffersize)
	, _readPos(0)
	, _writePos(0)
	, _headerSize(0)
	, _headerLength(0)
	, _resetSize(0)
	, _bError(false)
{}

SerializationBuffer::~SerializationBuffer()
{
	free(_buffer);
}

void SerializationBuffer::clear()
{
	_readPos = 0;
	_writePos = 0;
	_headerSize = 0;
	_headerLength = 0;
	_resetSize = 0;
	_bError = false;
}

bool SerializationBuffer::reserve(int size)
{
	if (size <= getFreeSize())
	{
		return true;
	}

	int newSize = _bufferSize > 0 ? _bufferSize : 16;	// 크기 0 으로 만든 버퍼는 0 * 2 = 0 → 무한 루프 방지
	while (newSize - _readPos < size)
	{
		newSize *= 2;
	}

	// realloc 결과를 반드시 다시 받는다. 실패하면 기존 _buffer 는 그대로 유효
	char* newBuffer = (char*)realloc(_buffer, newSize);
	if (newBuffer == nullptr)
	{
		return false;
	}

	_buffer = newBuffer;
	_bufferSize = newSize;
	return true;
}

int SerializationBuffer::moveReadPos(int size)
{
	if (size < 0 || size > getFreeSize())
	{
		_bError = true;
		return 0;
	}

	_readPos += size;
	return size;
}

int SerializationBuffer::moveWritePos(int size)
{
	if (size < 0 || size > getDataSize())
	{
		_bError = true;
		return 0;
	}

	_writePos += size;
	return size;
}

int SerializationBuffer::putData(const char* src, int size)
{
	if (size < 0)
	{
		_bError = true;
		return 0;
	}
	if (size == 0)
	{
		return 0;
	}

	if (!reserve(size))
	{
		_bError = true;
		return 0;
	}

	memcpy(_buffer + _readPos, src, size);
	_readPos += size;
	return size;
}

bool SerializationBuffer::setHeaderSize(int size)
{
	if (size <= 0 || !reserve(size))
	{
		_bError = true;
		return false;
	}

	_headerSize = _readPos;			// 헤더가 들어갈 자리의 시작
	_headerLength = size;
	_readPos += size;				// 헤더 크기만큼 비워두고 넣는 위치를 뒤로
	return true;
}

bool SerializationBuffer::headerWritePos()
{
	_resetSize = _readPos;			// 지금까지 쓴 끝 위치 기억
	_readPos = _headerSize;			// 넣는 위치를 헤더 자리로
	return true;
}

bool SerializationBuffer::posReset()
{
	// 헤더를 확보한 크기보다 많이 썼으면 페이로드를 덮어쓴 것
	if (_readPos > _headerSize + _headerLength)
	{
		_bError = true;
	}

	_readPos = _resetSize;			// 넣는 위치를 끝으로 복귀
	return !_bError;
}

int SerializationBuffer::getData(char* dest, int size)
{
	if (size == 0)
	{
		return 0;
	}
	if (size < 0 || size > getDataSize())
	{
		_bError = true;
		return 0;
	}

	memcpy(dest, _buffer + _writePos, size);
	_writePos += size;
	return size;
}
