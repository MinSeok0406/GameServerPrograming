#pragma once
class SerializationBuffer
{
public:
	enum class PACKET
	{
		BUFFER_DEFAULT = 5000,									// 패킷의 기본 버퍼 사이즈.
		BUFFER_MAX = 64 * 1024
	};

	SerializationBuffer();
	SerializationBuffer(int buffersize);
	virtual ~SerializationBuffer();

	void clear();													// 패킷 청소.
	int getBufferSize() { return _buffersize; }						// 버퍼 사이즈 얻기.
	int getDataSize() { return _usesize; }							// 현재 사용중인 사이즈 얻기.
	int getFreeSize() { return _buffersize - _readpos - _usesize; }	

	char* getBufferPtr() { return _buffer; }					// 버퍼 포인터 얻기.
	char* getDataPtr() { return _buffer + _readpos; }			// [GROW] 데이터가 시작되는 위치 (WSASend, 에코 복사에 사용)
	char* getFreePtr() { return _buffer + _readpos + _usesize; }// [GROW] 데이터가 끝나는 위치 = 다음에 쓸 위치 (외부에서 직접 쓸 때)

	// [GROW] 외부에서 getFreePtr() 로 직접 쓰기 "전에" 공간을 확보한다.
	//  늘리다 실패하거나 BUFFER_MAX 를 넘으면 false
	bool reserve(int size);

	int moveWritePos(int size);									// 버퍼 Pos 감소.
	int moveReadPos(int size);									// 버퍼 Pos 증가.

	int getData(char* dest, int size);							// 데이타 얻기.
	int putData(char* src, int size);							// 데이타 삽입. (배열, 구조체등 넣기위한 용도)

	bool setHeaderSize(int size);
	bool headerWritePos();
	bool posReset();

	// 데이터 넣기.
	SerializationBuffer& operator<<(unsigned char value);
	SerializationBuffer& operator<<(char value);
	SerializationBuffer& operator<<(unsigned short value);
	SerializationBuffer& operator<<(short value);
	SerializationBuffer& operator<<(unsigned int value);
	SerializationBuffer& operator<<(int value);
	SerializationBuffer& operator<<(unsigned long value);
	SerializationBuffer& operator<<(long value);
	SerializationBuffer& operator<<(unsigned long long value);
	SerializationBuffer& operator<<(long long value);
	SerializationBuffer& operator<<(float value);
	SerializationBuffer& operator<<(double value);

	// 데이터 빼기.
	SerializationBuffer& operator>>(unsigned char& value);
	SerializationBuffer& operator>>(char& value);
	SerializationBuffer& operator>>(unsigned short& value);
	SerializationBuffer& operator>>(short& value);
	SerializationBuffer& operator>>(unsigned int& value);
	SerializationBuffer& operator>>(int& value);
	SerializationBuffer& operator>>(unsigned long& value);
	SerializationBuffer& operator>>(long& value);
	SerializationBuffer& operator>>(unsigned long long& value);
	SerializationBuffer& operator>>(long long& value);
	SerializationBuffer& operator>>(float& value);
	SerializationBuffer& operator>>(double& value);

private:
	SerializationBuffer(const SerializationBuffer&) = delete;
	SerializationBuffer& operator=(const SerializationBuffer&) = delete;

	unsigned int	_buffersize;
	unsigned int	_usesize;
	unsigned int	_readpos;
	unsigned int	_headersize;
	unsigned int	_resetsize;
	char* _buffer;
};