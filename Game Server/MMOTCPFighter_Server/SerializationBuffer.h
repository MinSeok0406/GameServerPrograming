#pragma once
#include <type_traits>

//---------------------------------------------------------------
// SerializationBuffer (직렬화 버퍼)
//
// [ 꺼낸 영역 | 데이터 | 빈 공간 ]
// 0       _writePos   _readPos     _bufferSize
//
// - _readPos  : 데이터를 넣는 위치   (operator<<, putData, moveReadPos)
// - _writePos : 데이터를 꺼내는 위치 (operator>>, getData, moveWritePos)
// - 꺼낼 데이터가 모자라면 실패 플래그(isError)가 켜짐 → 패킷 처리 후 확인
//---------------------------------------------------------------
class SerializationBuffer
{
public:
	enum { BUFFER_DEFAULT = 1400 };								// 패킷의 기본 버퍼 사이즈.

	SerializationBuffer();
	explicit SerializationBuffer(int buffersize);
	~SerializationBuffer();

	// 원시 버퍼를 소유하므로 복사/이동 금지
	SerializationBuffer(const SerializationBuffer&) = delete;
	SerializationBuffer& operator=(const SerializationBuffer&) = delete;
	SerializationBuffer(SerializationBuffer&&) = delete;
	SerializationBuffer& operator=(SerializationBuffer&&) = delete;

	void	clear();											// 패킷 청소.

	int		getBufferSize() const { return _bufferSize; }		// 버퍼 사이즈 얻기.
	int		getDataSize() const { return _readPos - _writePos; }	// 현재 사용중인 사이즈 얻기.
	int		getFreeSize() const { return _bufferSize - _readPos; }	// 뒤쪽 남은 공간.
	bool	isError() const { return _bError; }

	char*	getBufferPtr() { return _buffer; }					// 버퍼 시작 포인터.
	char*	getReadPtr() { return _buffer + _readPos; }			// 데이터를 넣을 위치 (외부에서 직접 채울 때)
	char*	getWritePtr() { return _buffer + _writePos; }		// 데이터를 꺼낼 위치 (송신 시 Enqueue 대상)

	int		moveReadPos(int size);								// 버퍼 Pos 증가. (getReadPtr 에 직접 넣은 뒤 확정)
	int		moveWritePos(int size);								// 버퍼 Pos 감소. (꺼낸 것으로 처리)

	int		putData(const char* src, int size);					// 데이터 삽입. 성공: size, 실패: 0
	int		getData(char* dest, int size);						// 데이터 얻기. 성공: size, 실패: 0 (+ 실패 플래그)

	//-----------------------------------------------------------
	// 헤더 자리 미리 잡기 (페이로드를 먼저 쓰고 크기를 구한 뒤 헤더를 채울 때)
	//
	//   setHeaderSize(sizeof(st_PACKET_HEADER));	// 헤더 자리 확보
	//   *this << ... ;								// 페이로드 쓰기
	//   headerWritePos();							// 넣는 위치를 헤더 자리로
	//   *this << byCode << bySize << byType;		// 헤더 쓰기
	//   posReset();								// 넣는 위치를 끝으로 복귀
	//
	// headerWritePos ~ posReset 사이에는 getDataSize() 값이 임시로 달라짐.
	//-----------------------------------------------------------
	bool	setHeaderSize(int size);
	bool	headerWritePos();
	bool	posReset();

	// 데이터 넣기. 산술 타입(정수, 실수)만 허용. sizeof(T) 그대로 들어감.
	template <typename T>
	SerializationBuffer& operator<<(T value)
	{
		static_assert(std::is_arithmetic<T>::value, "arithmetic type only");
		putData(reinterpret_cast<const char*>(&value), sizeof(T));
		return *this;
	}

	// 데이터 빼기. 모자라면 0 이 들어가고 실패 플래그가 켜짐.
	template <typename T>
	SerializationBuffer& operator>>(T& value)
	{
		static_assert(std::is_arithmetic<T>::value, "arithmetic type only");
		if (getData(reinterpret_cast<char*>(&value), sizeof(T)) == 0)
		{
			value = T {};
		}
		return *this;
	}

private:
	bool	reserve(int size);		// 뒤쪽 남은 공간이 size 이상이 되도록 확장

	char*	_buffer;
	int		_bufferSize;
	int		_readPos;				// 데이터를 넣는 위치
	int		_writePos;				// 데이터를 꺼내는 위치
	int		_headerSize;			// 헤더 자리의 시작 위치 (setHeaderSize 시점의 _readPos)
	int		_headerLength;			// 확보한 헤더 크기
	int		_resetSize;				// headerWritePos 직전의 _readPos (posReset 으로 복귀할 위치)
	bool	_bError;
};
