#include "SerializationBuffer.h"
#include <cstdlib>
#include <cstring>
#include "CrashDump.h"

extern CrashDump g_crashDump;

SerializationBuffer::SerializationBuffer()
{
	_buffersize = (unsigned int)PACKET::BUFFER_DEFAULT;
	_usesize = 0;
	_readpos = 0;
	_headersize = 0;
	_resetsize = 0;
	_buffer = (char*)malloc(_buffersize);
	if (_buffer == nullptr)
	{
		g_crashDump.Crash();	// [FIX] 할당 실패 확인
	}
}

SerializationBuffer::SerializationBuffer(int buffersize)
{
	_buffersize = buffersize;
	_usesize = 0;
	_readpos = 0;
	_headersize = 0;
	_resetsize = 0;
	_buffer = (char*)malloc(_buffersize);
	if (_buffer == nullptr)
	{
		g_crashDump.Crash();	// [FIX] 할당 실패 확인
	}
}

SerializationBuffer::~SerializationBuffer()
{
	free(_buffer);
}

void SerializationBuffer::clear()
{
	_usesize = 0;
	_readpos = 0;
	_headersize = 0;
	_resetsize = 0;

	// [GROW] 풀에서 재사용되는 패킷이 큰 버퍼를 계속 들고 있지 않도록 기본 크기로 되돌린다.
	//  큰 패킷이 자주 오는 컨텐츠라면 이 부분을 빼서 재할당을 줄이는 것도 방법.
	if (_buffersize > (unsigned int)PACKET::BUFFER_DEFAULT)
	{
		char* p = (char*)realloc(_buffer, (size_t)PACKET::BUFFER_DEFAULT);
		if (p != nullptr)	// 줄이기 실패는 큰 버퍼를 그대로 쓰면 되므로 무시
		{
			_buffer = p;
			_buffersize = (unsigned int)PACKET::BUFFER_DEFAULT;
		}
	}
}

// ----------------------------------------------------------------------
// [GROW] 데이터 뒤쪽에 size 바이트를 쓸 공간을 확보한다.
//  ① 이미 충분하면 끝
//  ② 앞쪽에 읽고 지나간 공간(_readpos)이 있어서 당기면 들어가면 memmove 로 해결 (realloc 없음)
//  ③ 그래도 모자라면 2배씩 늘린 크기로 realloc. 결과는 반드시 _buffer 에 대입
// ----------------------------------------------------------------------
bool SerializationBuffer::reserve(int size)
{
	if (size <= 0)
	{
		return true;
	}

	unsigned long long need = (unsigned long long)_readpos + _usesize + (unsigned int)size;

	// ①
	if (need <= _buffersize)
	{
		return true;
	}

	// ② 헤더 위치(_headersize, _resetsize)는 _readpos 기준 상대값이라 당겨도 그대로 유효하다.
	if (_readpos > 0 && (unsigned long long)_usesize + (unsigned int)size <= _buffersize)
	{
		memmove(_buffer, _buffer + _readpos, _usesize);
		_readpos = 0;
		return true;
	}

	// ③
	unsigned long long dataNeed = (unsigned long long)_usesize + (unsigned int)size;
	unsigned long long newSize = _buffersize;
	while (newSize < dataNeed)
	{
		newSize *= 2;
	}

	if (newSize > (unsigned long long)PACKET::BUFFER_MAX)
	{
		return false;
	}

	// 읽고 지나간 앞부분은 버리고 데이터만 앞으로 당긴 뒤 늘린다 (옮길 양 최소화)
	if (_readpos > 0)
	{
		memmove(_buffer, _buffer + _readpos, _usesize);
		_readpos = 0;
	}

	char* p = (char*)realloc(_buffer, (size_t)newSize);
	if (p == nullptr)
	{
		return false;	// 실패해도 기존 _buffer 는 그대로 유효
	}

	_buffer = p;					// [GROW] 기존 코드는 이 대입이 없었다
	_buffersize = (unsigned int)newSize;
	return true;
}

int SerializationBuffer::moveWritePos(int size)
{
	if (getDataSize() < size)
	{
		return 0;
	}

	int decommitSize = size;
	_readpos += size;
	_usesize -= size;

	// [GROW] 다 읽었으면 처음으로 되돌려서 다음 쓰기 공간을 최대로
	if (_usesize == 0)
	{
		_readpos = 0;
	}

	return decommitSize;
}

int SerializationBuffer::moveReadPos(int size)
{
	if (size < 0 || (unsigned int)size >(unsigned int)getFreeSize())
	{
		g_crashDump.Crash();
		return 0;
	}

	int commitSize = size;
	_usesize += size;

	return commitSize;
}

int SerializationBuffer::getData(char* dest, int size)
{
	if (getDataSize() < size)
	{
		return 0;
	}

	memcpy(dest, _buffer + _readpos, size);
	moveWritePos(size);

	return size;
}

int SerializationBuffer::putData(char* src, int size)
{
	if (!reserve(size))
	{
		g_crashDump.Crash();	// BUFFER_MAX 초과 또는 메모리 부족
		return 0;
	}

	memcpy(getFreePtr(), src, size);
	moveReadPos(size);

	return 0;
}

bool SerializationBuffer::setHeaderSize(int size)
{
	if (!reserve(size))
	{
		g_crashDump.Crash();
		return false;
	}

	_headersize = _usesize;
	_usesize += size;

	return true;
}

bool SerializationBuffer::headerWritePos()
{
	_resetsize = _usesize;
	_usesize = _headersize;

	return true;
}

bool SerializationBuffer::posReset()
{
	_usesize = _resetsize;

	return true;
}

SerializationBuffer& SerializationBuffer::operator<<(unsigned char value)
{
	this->putData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator<<(char value)
{
	this->putData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator<<(unsigned short value)
{
	this->putData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator<<(short value)
{
	this->putData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator<<(unsigned int value)
{
	this->putData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator<<(int value)
{
	this->putData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator<<(unsigned long value)
{
	this->putData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator<<(long value)
{
	this->putData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator<<(unsigned long long value)
{
	this->putData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator<<(long long value)
{
	this->putData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator<<(float value)
{
	this->putData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator<<(double value)
{
	this->putData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator>>(unsigned char& value)
{
	this->getData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator>>(char& value)
{
	this->getData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator>>(unsigned short& value)
{
	this->getData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator>>(short& value)
{
	this->getData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator>>(unsigned int& value)
{
	this->getData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator>>(int& value)
{
	this->getData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator>>(unsigned long& value)
{
	this->getData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator>>(long& value)
{
	this->getData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator>>(unsigned long long& value)
{
	this->getData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator>>(long long& value)
{
	this->getData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator>>(float& value)
{
	this->getData((char*)&value, sizeof(value));
	return *this;
}

SerializationBuffer& SerializationBuffer::operator>>(double& value)
{
	this->getData((char*)&value, sizeof(value));
	return *this;
}