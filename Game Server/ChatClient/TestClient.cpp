// ==================================================================
//  TestClient.cpp : 채팅 서버 프로토콜 테스트 클라이언트 (Windows x64 콘솔)
//
//  메시지 형식 : [길이 2][타입 2][본문]      길이 = 타입 + 본문의 바이트 수
//
//  서버의 ChatProtocol.h 와 SerializationBuffer 를 일부러 include 하지 않는다.
//   - 같은 함수로 쓰고 읽으면, 쓰기와 읽기가 똑같이 틀렸을 때 서로 맞아 보인다.
//   - 그래서 여기서는 바이트를 직접 만든다. 맞춰야 하는 것은 아래 "프로토콜" 의 숫자뿐이다.
//
//  사용법
//   TestClient.exe                              메뉴
//   TestClient.exe 127.0.0.1 6000               접속할 주소를 정해서 메뉴
//   TestClient.exe 127.0.0.1 6000 a             1 ~ 7 번 테스트를 차례로 실행하고 종료
//   TestClient.exe 127.0.0.1 6000 5 1234        5 번 테스트를 시드 1234 로 실행하고 종료
// ==================================================================
#define NOMINMAX
#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>
#include <process.h>
#include <conio.h>
#include <fcntl.h>
#include <io.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#pragma comment(lib, "Ws2_32.lib")

// ------------------------------------------------------------------
//  프로토콜 : 서버의 ChatProtocol.h 와 값이 같아야 한다
// ------------------------------------------------------------------
constexpr uint16_t CS_LOGIN = 1;        // 계정 번호 8, 닉네임 40
constexpr uint16_t SC_LOGIN = 2;        // 결과 1, 계정 번호 8
constexpr uint16_t CS_CHAT = 3;        // 채팅 바이트 수 2, 채팅 내용
constexpr uint16_t SC_CHAT = 4;        // 계정 번호 8, 닉네임 40, 채팅 바이트 수 2, 채팅 내용

constexpr int ce_LenSize = 2;
constexpr int ce_MaxPayload = 1000;
constexpr int ce_NicknameLen = 20;     // 글자 수
constexpr int ce_MaxChatBytes = 400;    // 200 글자

// 지금 서버가 OnAccept 에서 보내는 접속 패킷의 값 (길이 8 + 이 값). 타입이 없는 메시지라 따로 처리한다.
constexpr int64_t ce_HelloValue = 0x7fffffffffffffff;

constexpr DWORD ce_EchoWaitMs = 3000;  // 에코를 기다리는 최대 시간
constexpr DWORD ce_ReactWaitMs = 300;   // 잘못된 메시지를 보낸 뒤 서버의 반응을 보는 시간

// 보내고 받는 데이터는 1바이트 단위로 자르고 비교해야 해서 char 를 쓴다. (문자열은 모두 WCHAR)
using Bytes = std::vector<char>;

WCHAR    g_ip[64] = L"127.0.0.1";
uint16_t g_port = 6000;
uint32_t g_seed = 0;                    // 0 이면 실행할 때마다 새로 정한다

// ------------------------------------------------------------------
//  메시지 만들기
// ------------------------------------------------------------------
void Put(Bytes& out, const void* src, size_t size)
{
    const char* p = static_cast<const char*>(src);
    out.insert(out.end(), p, p + size);
}

void PutU16(Bytes& out, uint16_t value)
{
    Put(out, &value, sizeof(value));
}

Bytes MakeLogin(int64_t accountNo, const WCHAR* nickname)
{
    WCHAR fixedName[ce_NicknameLen] = {};       // 남는 칸은 0 으로 채운다
    wcsncpy_s(fixedName, nickname, _TRUNCATE);

    Bytes payload;
    PutU16(payload, CS_LOGIN);
    Put(payload, &accountNo, sizeof(accountNo));
    Put(payload, fixedName, sizeof(fixedName));
    return payload;
}

// chatBytes 에 적을 값을 따로 받는다. 정상 메시지는 실제 크기와 같고, 거짓 길이 테스트에서만 다르게 준다.
Bytes MakeChatRaw(const std::wstring& text, uint16_t chatBytes)
{
    Bytes payload;
    PutU16(payload, CS_CHAT);
    PutU16(payload, chatBytes);
    Put(payload, text.data(), text.size() * sizeof(WCHAR));
    return payload;
}

Bytes MakeChat(const std::wstring& text)
{
    return MakeChatRaw(text, static_cast<uint16_t>(text.size() * sizeof(WCHAR)));
}

// payload 앞에 길이 2바이트를 붙여 보낼 바이트 열 뒤에 이어 붙인다
void AppendFrame(Bytes& stream, const Bytes& payload)
{
    PutU16(stream, static_cast<uint16_t>(payload.size()));
    Put(stream, payload.data(), payload.size());
}

// ------------------------------------------------------------------
//  출력
// ------------------------------------------------------------------
void PrintHex(const WCHAR* title, const Bytes& data)
{
    constexpr size_t showMax = 64;

    wprintf(L"  %ls (%d바이트) :", title, static_cast<int>(data.size()));
    for (size_t i = 0; i < data.size() && i < showMax; ++i)
    {
        wprintf(L" %02X", static_cast<unsigned char>(data[i]));
    }
    wprintf(data.size() > showMax ? L" ...\n" : L"\n");
}

uint16_t GetType(const Bytes& payload)
{
    uint16_t type = 0;
    if (payload.size() >= sizeof(type))
    {
        memcpy(&type, payload.data(), sizeof(type));
    }
    return type;
}

// 받은 메시지를 사람이 읽을 수 있게 출력한다. (서버가 보낸 길이도 믿지 않고 확인한다)
void PrintMessage(const Bytes& payload)
{
    constexpr size_t nameBytes = ce_NicknameLen * sizeof(WCHAR);
    const char* p = payload.data();
    const size_t size = payload.size();

    if (GetType(payload) == CS_CHAT && size >= 4)
    {
        const std::wstring text(reinterpret_cast<const WCHAR*>(p + 4), (size - 4) / sizeof(WCHAR));
        wprintf(L"  [에코] %ls\n", text.c_str());
    }
    else if (GetType(payload) == CS_LOGIN)
    {
        wprintf(L"  [에코] 로그인 메시지\n");
    }
    else if (GetType(payload) == SC_LOGIN && size == 2 + 1 + 8)
    {
        int64_t accountNo;
        memcpy(&accountNo, p + 3, sizeof(accountNo));
        wprintf(L"  [로그인 응답] 결과:%d 계정:%lld\n", p[2], static_cast<long long>(accountNo));
    }
    else if (GetType(payload) == SC_CHAT && size >= 2 + 8 + nameBytes + 2)
    {
        WCHAR name[ce_NicknameLen + 1] = {};
        uint16_t chatBytes;
        memcpy(name, p + 10, nameBytes);
        memcpy(&chatBytes, p + 10 + nameBytes, sizeof(chatBytes));

        const size_t textPos = 2 + 8 + nameBytes + 2;
        if (chatBytes != size - textPos)
        {
            wprintf(L"  [이상한 SC_CHAT] 적힌 채팅 길이 %d, 실제로 남은 크기 %d\n",
                chatBytes, static_cast<int>(size - textPos));
            return;
        }
        std::wstring text(chatBytes / sizeof(WCHAR), L'\0');
        if (!text.empty())
        {
            memcpy(&text[0], p + textPos, chatBytes / sizeof(WCHAR) * sizeof(WCHAR));
        }
        wprintf(L"  [%ls] %ls\n", name, text.c_str());
    }
    else
    {
        PrintHex(L"모르는 메시지", payload);
    }
}

// ------------------------------------------------------------------
//  연결 하나
// ------------------------------------------------------------------
enum class RECV
{
    OK,
    TIMEOUT,
    CLOSED
};

class Connection
{
public:
    Connection() = default;
    ~Connection() { Close(); }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    bool Connect()
    {
        Close();
        _sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (_sock == INVALID_SOCKET)
        {
            wprintf(L"  socket : %d\n", WSAGetLastError());
            return false;
        }

        // 네이글을 끈다. 켜져 있으면 1바이트씩 보내도 커널이 합쳐서 내보낸다.
        int noDelay = 1;
        setsockopt(_sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));

        SOCKADDR_IN addr = {};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(g_port);
        if (InetPtonW(AF_INET, g_ip, &addr.sin_addr) != 1)
        {
            wprintf(L"  IP 주소가 잘못됐습니다 : %ls\n", g_ip);
            return false;
        }
        if (connect(_sock, reinterpret_cast<SOCKADDR*>(&addr), sizeof(addr)) == SOCKET_ERROR)
        {
            wprintf(L"  connect : %d (서버가 켜져 있는지 확인하세요)\n", WSAGetLastError());
            return false;
        }

        // 접속 패킷을 받는다. 서버에서 이 패킷을 없앴다면 잠깐 기다리고 그냥 넘어간다.
        Bytes first;
        if (RecvMessage(first, ce_ReactWaitMs) == RECV::OK)
        {
            int64_t value = 0;
            if (first.size() == sizeof(value))
            {
                memcpy(&value, first.data(), sizeof(value));
            }
            if (value != ce_HelloValue)
            {
                PrintHex(L"접속하자마자 받은 메시지", first);
            }
        }
        return true;
    }

    void Close()
    {
        if (_sock != INVALID_SOCKET)
        {
            closesocket(_sock);
            _sock = INVALID_SOCKET;
        }
        _recvBuf.clear();
    }

    // 다른 스레드가 RecvMessage 로 기다리는 중일 때 깨운다
    void Shutdown()
    {
        shutdown(_sock, SD_BOTH);
    }

    bool Send(const char* data, int size)
    {
        while (size > 0)
        {
            const int sent = send(_sock, data, size, 0);
            if (sent <= 0)
            {
                return false;
            }
            data += sent;
            size -= sent;
        }
        return true;
    }

    bool Send(const Bytes& data)
    {
        return Send(data.data(), static_cast<int>(data.size()));
    }

    // 메시지 하나가 다 모일 때까지 받는다. (3단계에서 서버가 할 일과 같다)
    RECV RecvMessage(Bytes& payload, DWORD waitMs)
    {
        const ULONGLONG endTime = GetTickCount64() + waitMs;
        for (;;)
        {
            if (_recvBuf.size() >= ce_LenSize)
            {
                uint16_t len;
                memcpy(&len, _recvBuf.data(), sizeof(len));
                if (_recvBuf.size() >= static_cast<size_t>(ce_LenSize) + len)
                {
                    payload.assign(_recvBuf.begin() + ce_LenSize, _recvBuf.begin() + ce_LenSize + len);
                    _recvBuf.erase(_recvBuf.begin(), _recvBuf.begin() + ce_LenSize + len);
                    return RECV::OK;
                }
            }

            const RECV ret = RecvSome(endTime);
            if (ret != RECV::OK)
            {
                return ret;
            }
        }
    }

    // 메시지로 자르지 않고, 데이터가 오는지 끊기는지만 본다
    RECV RecvSome(ULONGLONG endTime)
    {
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG remain = endTime > now ? endTime - now : 0;
        timeval tv;
        tv.tv_sec = static_cast<long>(remain / 1000);
        tv.tv_usec = static_cast<long>(remain % 1000 * 1000);

        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(_sock, &readSet);
        const int ready = select(0, &readSet, nullptr, nullptr, &tv);
        if (ready == 0)
        {
            return RECV::TIMEOUT;
        }

        char temp[4096];
        const int received = ready > 0 ? recv(_sock, temp, sizeof(temp), 0) : SOCKET_ERROR;
        if (received <= 0)
        {
            return RECV::CLOSED;
        }
        _recvBuf.insert(_recvBuf.end(), temp, temp + received);
        return RECV::OK;
    }

private:
    SOCKET _sock = INVALID_SOCKET;
    Bytes  _recvBuf;                    // 받았지만 아직 메시지로 자르지 않은 데이터
};

// ------------------------------------------------------------------
//  에코 확인 : 보낸 메시지가 순서대로 똑같이 돌아오는지 본다
// ------------------------------------------------------------------
bool CheckEcho(Connection& conn, const std::vector<Bytes>& sent, bool print)
{
    for (size_t i = 0; i < sent.size(); ++i)
    {
        Bytes payload;
        const RECV ret = conn.RecvMessage(payload, ce_EchoWaitMs);
        if (ret != RECV::OK)
        {
            wprintf(L"  %d개 중 %d번째 에코를 받지 못했습니다. (%ls)\n", static_cast<int>(sent.size()),
                static_cast<int>(i + 1), ret == RECV::CLOSED ? L"서버가 끊음" : L"3초 동안 안 옴");
            return false;
        }

        if (print)
        {
            PrintHex(L"받음", payload);
            PrintMessage(payload);
        }

        if (payload != sent[i])
        {
            wprintf(L"  %d번째 메시지가 보낸 것과 다릅니다.\n", static_cast<int>(i + 1));
            PrintHex(L"보낸 것", sent[i]);
            PrintHex(L"받은 것", payload);
            return false;
        }
    }
    return true;
}

// ------------------------------------------------------------------
//  1, 2 : 정상 메시지 하나
// ------------------------------------------------------------------
bool TestOne(const Bytes& payload)
{
    Connection conn;
    if (!conn.Connect())
    {
        return false;
    }

    Bytes stream;
    AppendFrame(stream, payload);
    PrintHex(L"보냄 (길이 포함)", stream);

    return conn.Send(stream) && CheckEcho(conn, { payload }, true);
}

// ------------------------------------------------------------------
//  3 : 메시지 2개를 1바이트씩 나눠 보내기
// ------------------------------------------------------------------
bool TestOneByte()
{
    Connection conn;
    if (!conn.Connect())
    {
        return false;
    }

    const std::vector<Bytes> messages = { MakeChat(L"한 바이트씩"), MakeChat(L"보냅니다") };
    Bytes stream;
    for (const Bytes& m : messages)
    {
        AppendFrame(stream, m);
    }

    for (char c : stream)
    {
        if (!conn.Send(&c, 1))
        {
            wprintf(L"  보내는 도중 서버가 끊었습니다.\n");
            return false;
        }
        Sleep(2);       // 서버의 recv 가 1바이트씩 완료되도록 쉬어 준다
    }
    return CheckEcho(conn, messages, true);
}

// ------------------------------------------------------------------
//  4 : 메시지 10개를 한 번에 붙여 보내기
// ------------------------------------------------------------------
bool TestMerged()
{
    Connection conn;
    if (!conn.Connect())
    {
        return false;
    }

    std::vector<Bytes> messages;
    Bytes stream;
    for (int i = 1; i <= 10; ++i)
    {
        messages.push_back(MakeChat(L"붙여 보내기 " + std::to_wstring(i)));
        AppendFrame(stream, messages.back());
    }

    wprintf(L"  메시지 10개, %d바이트를 send 한 번으로 보냅니다.\n", static_cast<int>(stream.size()));
    return conn.Send(stream) && CheckEcho(conn, messages, true);
}

// ------------------------------------------------------------------
//  5 : 1000개를 무작위 크기로 붙이고 잘라 보내기
// ------------------------------------------------------------------
bool TestRandom()
{
    constexpr int total = 1000;

    const uint32_t seed = g_seed != 0 ? g_seed : static_cast<uint32_t>(GetTickCount64() | 1);
    std::mt19937 rng(seed);
    auto pick = [&rng](int low, int high) { return std::uniform_int_distribution<int>(low, high)(rng); };
    wprintf(L"  시드 : %u (실패하면 이 값으로 똑같이 다시 실행할 수 있습니다)\n", seed);

    Connection conn;
    if (!conn.Connect())
    {
        return false;
    }

    int done = 0;
    while (done < total)
    {
        // 메시지 1 ~ 20개를 이어 붙인다. 채팅은 0 ~ 200 글자
        std::vector<Bytes> messages;
        Bytes stream;
        for (int n = pick(1, 20); n > 0 && done < total; --n, ++done)
        {
            std::wstring text(pick(0, ce_MaxChatBytes / static_cast<int>(sizeof(WCHAR))), L'\0');
            for (WCHAR& c : text)
            {
                c = static_cast<WCHAR>(pick(0xAC00, 0xD7A3));       // 가 ~ 힣
            }
            messages.push_back(MakeChat(text));
            AppendFrame(stream, messages.back());
        }

        // 메시지 경계와 상관없이 1 ~ 700바이트씩 잘라 보낸다
        for (size_t pos = 0; pos < stream.size();)
        {
            const int size = std::min(pick(1, 700), static_cast<int>(stream.size() - pos));
            if (!conn.Send(stream.data() + pos, size))
            {
                wprintf(L"  %d개째에서 서버가 끊었습니다.\n", done);
                return false;
            }
            pos += size;
            if (pick(0, 3) == 0)
            {
                Sleep(1);
            }
        }

        if (!CheckEcho(conn, messages, false))
        {
            wprintf(L"  %d개째 근처에서 실패했습니다.\n", done);
            return false;
        }
    }
    wprintf(L"  메시지 %d개가 모두 그대로 돌아왔습니다.\n", done);
    return true;
}

// ------------------------------------------------------------------
//  6, 7, 8 : 잘못된 메시지를 새 연결로 하나씩 보내고 서버의 반응을 본다
// ------------------------------------------------------------------
struct BadCase
{
    std::wstring name;
    Bytes        stream;
};

// 이상한 메시지를 받은 뒤에도 서버가 살아 있는지, 새 연결로 정상 메시지를 보내 확인한다
bool IsServerAlive()
{
    Connection conn;
    if (!conn.Connect())
    {
        return false;
    }
    const Bytes payload = MakeChat(L"살아 있나요");
    Bytes stream;
    AppendFrame(stream, payload);
    Bytes reply;
    return conn.Send(stream) && conn.RecvMessage(reply, ce_EchoWaitMs) == RECV::OK;
}

bool RunBadCases(const std::vector<BadCase>& cases)
{
    for (const BadCase& c : cases)
    {
        Connection conn;
        if (!conn.Connect())
        {
            wprintf(L"  서버가 죽었을 수 있습니다.\n");
            return false;
        }

        conn.Send(c.stream);

        // 끊길 때까지, 또는 ce_ReactWaitMs 동안 본다
        const ULONGLONG endTime = GetTickCount64() + ce_ReactWaitMs;
        bool received = false;
        RECV ret;
        while ((ret = conn.RecvSome(endTime)) == RECV::OK)
        {
            received = true;
        }

        const WCHAR* reaction = ret == RECV::CLOSED ? L"서버가 끊음" : (received ? L"데이터가 돌아옴" : L"반응 없음");
        wprintf(L"  %ls → %ls\n", c.name.c_str(), reaction);
    }

    if (!IsServerAlive())
    {
        wprintf(L"  그 뒤에 보낸 정상 메시지에 서버가 응답하지 않습니다.\n");
        return false;
    }
    wprintf(L"  그 뒤에 보낸 정상 메시지에는 서버가 응답했습니다.\n");
    return true;
}

// 길이 헤더는 자른 크기에 맞게 적는다. 그래서 자르기(LanServer)는 통과하고, 읽기 함수(ChatServer)가 걸러야 한다.
void AddCut(std::vector<BadCase>& cases, const WCHAR* name, const Bytes& payload, size_t cutSize)
{
    BadCase c;
    c.name = std::wstring(name) + L" " + std::to_wstring(payload.size()) + L" 중 " + std::to_wstring(cutSize) + L"바이트만";
    AppendFrame(c.stream, Bytes(payload.begin(), payload.begin() + cutSize));
    cases.push_back(c);
}

bool TestTruncated()
{
    std::vector<BadCase> cases;

    const Bytes chat = MakeChat(L"안녕");
    for (size_t cut = 1; cut < chat.size(); ++cut)
    {
        AddCut(cases, L"CS_CHAT", chat, cut);
    }

    const Bytes login = MakeLogin(1001, L"tester");
    for (size_t cut : { 2, 4, 9, 10, 30, 49 })
    {
        AddCut(cases, L"CS_LOGIN", login, cut);
    }

    wprintf(L"  서버 콘솔에 읽기 실패 %d번, 성공 1번(마지막에 보내는 확인용 채팅)이 나와야 합니다.\n",
        static_cast<int>(cases.size()));
    return RunBadCases(cases);
}

bool TestFakeChatBytes()
{
    std::vector<BadCase> cases;
    auto add = [&cases](const WCHAR* name, const Bytes& payload)
        {
            BadCase c;
            c.name = name;
            AppendFrame(c.stream, payload);
            cases.push_back(c);
        };

    // 실제 내용은 모두 "안녕" 4바이트
    add(L"채팅 길이 65535", MakeChatRaw(L"안녕", 0xFFFF));
    add(L"채팅 길이 402 (최대 400 초과)", MakeChatRaw(L"안녕", 402));
    add(L"채팅 길이 3 (홀수)", MakeChatRaw(L"안녕", 3));
    add(L"채팅 길이 6 (실제보다 큼)", MakeChatRaw(L"안녕", 6));
    add(L"채팅 길이 2 (실제보다 작음)", MakeChatRaw(L"안녕", 2));

    // 실제로 402바이트를 보내는 경우. 길이는 맞지만 최대 크기를 넘는다.
    add(L"실제로 201글자를 보냄", MakeChat(std::wstring(201, L'가')));

    // 닉네임 20칸을 0 없이 꽉 채운 경우. 길이는 정상이라 읽기는 성공해야 하고, 이름은 19글자로 끝나야 한다.
    Bytes fullName = MakeLogin(1001, L"");
    const std::wstring name(ce_NicknameLen, L'나');
    memcpy(fullName.data() + 2 + 8, name.data(), ce_NicknameLen * sizeof(WCHAR));
    add(L"닉네임 20칸이 꽉 참 (읽기 성공)", fullName);

    wprintf(L"  서버 콘솔에 읽기 실패 6번, 성공 2번(꽉 찬 닉네임, 마지막 확인용 채팅)이 나와야 합니다.\n");
    return RunBadCases(cases);
}

bool TestFakeLength()
{
    std::vector<BadCase> cases;
    auto add = [&cases](const WCHAR* name, uint16_t len, int bodySize)
        {
            BadCase c;
            c.name = name;
            PutU16(c.stream, len);
            c.stream.insert(c.stream.end(), bodySize, 'A');
            cases.push_back(c);
        };

    add(L"길이 0", 0, 0);
    add(L"길이 1001 (최대 1000 초과)", ce_MaxPayload + 1, ce_MaxPayload + 1);
    add(L"길이 65535", 0xFFFF, 100);
    add(L"길이 100, 10바이트만 보냄", 100, 10);

    wprintf(L"  3단계를 마친 서버라면 앞의 3개는 끊고, 마지막은 나머지를 기다려야 합니다. (반응 없음)\n");
    return RunBadCases(cases);
}

// ------------------------------------------------------------------
//  9 : 직접 채팅
// ------------------------------------------------------------------
unsigned __stdcall ChatRecvThread(void* arg)
{
    Connection* conn = static_cast<Connection*>(arg);
    Bytes payload;
    for (;;)
    {
        const RECV ret = conn->RecvMessage(payload, 1000);
        if (ret == RECV::OK)
        {
            PrintMessage(payload);
        }
        else if (ret == RECV::CLOSED)
        {
            wprintf(L"  연결이 끊겼습니다.\n");
            return 0;
        }
    }
}

// 줄 하나를 읽는다. 줄 끝의 \r\n 은 뺀다.
std::wstring ReadLine()
{
    WCHAR line[512] = {};
    DWORD read = 0;
    if (!ReadConsoleW(GetStdHandle(STD_INPUT_HANDLE), line, _countof(line) - 1, &read, nullptr))
    {
        return L"/q";
    }
    std::wstring text(line, read);
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n'))
    {
        text.pop_back();
    }
    return text;
}

void ChatMode()
{
    wprintf(L"  닉네임 : ");
    const std::wstring nickname = ReadLine();

    Connection conn;
    if (!conn.Connect())
    {
        return;
    }

    HANDLE hThread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, ChatRecvThread, &conn, 0, nullptr));
    if (hThread == nullptr)
    {
        return;
    }

    wprintf(L"  채팅을 입력하세요. 끝내려면 /q (서버의 수신 타임아웃 때문에 30초 동안 안 보내면 끊깁니다)\n");

    Bytes stream;
    AppendFrame(stream, MakeLogin(static_cast<int64_t>(GetCurrentProcessId()), nickname.c_str()));
    bool connected = conn.Send(stream);

    while (connected)
    {
        std::wstring text = ReadLine();
        if (text == L"/q")
        {
            break;
        }
        if (text.empty())
        {
            continue;
        }
        if (text.size() > ce_MaxChatBytes / sizeof(WCHAR))
        {
            text.resize(ce_MaxChatBytes / sizeof(WCHAR));
            wprintf(L"  200글자까지만 보냅니다.\n");
        }

        stream.clear();
        AppendFrame(stream, MakeChat(text));
        connected = conn.Send(stream);
    }

    conn.Shutdown();
    WaitForSingleObject(hThread, INFINITE);
    CloseHandle(hThread);
}

// ------------------------------------------------------------------
//  메뉴
// ------------------------------------------------------------------
bool RunTest(WCHAR key)
{
    static const WCHAR* names[] =
    {
        L"", L"로그인 1개", L"채팅 1개 (안녕)", L"1바이트씩 쪼개기", L"10개 붙이기", L"무작위 1000개",
        L"잘린 메시지", L"거짓 채팅 길이", L"거짓 헤더 길이"
    };
    wprintf(L"\n[%lc] %ls\n", key, names[key - L'0']);

    bool ok = false;
    switch (key)
    {
    case L'1': ok = TestOne(MakeLogin(1001, L"tester")); break;
    case L'2': ok = TestOne(MakeChat(L"안녕")); break;
    case L'3': ok = TestOneByte(); break;
    case L'4': ok = TestMerged(); break;
    case L'5': ok = TestRandom(); break;
    case L'6': ok = TestTruncated(); break;
    case L'7': ok = TestFakeChatBytes(); break;
    case L'8': ok = TestFakeLength(); break;
    }
    if (!ok)
    {
        wprintf(L"  => 실패\n");
    }
    else if (key <= L'5')
    {
        wprintf(L"  => 통과\n");
    }
    else
    {
        // 6 ~ 8 번은 서버가 죽지 않았다는 것까지만 여기서 알 수 있다
        wprintf(L"  => 서버는 살아 있음. 읽기 결과는 서버 콘솔에서 확인하세요.\n");
    }
    return ok;
}

// 실패한 테스트 수를 반환한다
int RunAll()
{
    int fail = 0;
    for (WCHAR key = L'1'; key <= L'7'; ++key)
    {
        fail += RunTest(key) ? 0 : 1;
    }
    wprintf(L"\n7개 중 실패 %d개 (6, 7번의 읽기 결과는 서버 콘솔에서 확인)\n", fail);
    return fail;
}

int wmain(int argc, wchar_t* argv[])
{
    // 한글 출력. 이 뒤로는 wprintf 만 쓴다. (printf 를 섞으면 CRT 가 멈춘다)
    (void)_setmode(_fileno(stdout), _O_U16TEXT);

    if (argc > 1) { wcsncpy_s(g_ip, argv[1], _TRUNCATE); }
    if (argc > 2) { g_port = static_cast<uint16_t>(_wtoi(argv[2])); }
    if (argc > 4) { g_seed = static_cast<uint32_t>(wcstoul(argv[4], nullptr, 10)); }

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        return 1;
    }

    int ret = 0;
    if (argc > 3)
    {
        const WCHAR key = argv[3][0];
        if (key >= L'1' && key <= L'8')
        {
            ret = RunTest(key) ? 0 : 1;
        }
        else
        {
            ret = RunAll();
        }
        WSACleanup();
        return ret;
    }

    for (;;)
    {
        wprintf(L"\n===== 테스트 클라이언트 (%ls:%d) =====\n", g_ip, g_port);
        wprintf(L" 1 로그인 1개        2 채팅 1개 (안녕)\n");
        wprintf(L" 3 1바이트씩 쪼개기  4 10개 붙이기       5 무작위 1000개\n");
        wprintf(L" 6 잘린 메시지       7 거짓 채팅 길이    8 거짓 헤더 길이 (3단계 뒤에)\n");
        wprintf(L" 9 직접 채팅         a 1~7 모두 실행     q 종료\n> ");

        const WCHAR key = static_cast<WCHAR>(_getwch());
        wprintf(L"%lc\n", key >= L' ' ? key : L' ');
        if (key == L'q')
        {
            break;
        }
        else if (key >= L'1' && key <= L'8')
        {
            RunTest(key);
        }
        else if (key == L'9')
        {
            ChatMode();
        }
        else if (key == L'a')
        {
            RunAll();
        }
    }

    WSACleanup();
    return ret;
}
