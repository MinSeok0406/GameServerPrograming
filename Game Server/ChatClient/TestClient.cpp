/*// ==================================================================
//  TestClient.cpp : 채팅 서버 프로토콜 테스트 클라이언트 (Windows x64 콘솔)
//
//  [6단계] 채팅이 로그인한 모두에게 가는 것을 확인한다.
//   - 로그인  : CS_LOGIN 을 보내면 SC_LOGIN (결과 1, 같은 계정 번호) 이 온다
//   - 채팅    : 로그인한 뒤 CS_CHAT 을 보내면 나를 포함해 로그인한 모두에게 SC_CHAT (말한 사람의 계정, 닉네임, 내용) 이 온다
//   - 규칙 위반 (로그인 없이 채팅, 로그인 두 번) 은 서버가 끊는다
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
//   TestClient.exe 127.0.0.1 6000 a             1 ~ 8, b ~ f 테스트를 차례로 실행하고 종료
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

// 에코 서버의 OnAccept 가 더미에게 보내던 접속 패킷의 값. 5단계부터는 오면 안 된다.
constexpr int64_t ce_HelloValue = 0x7fffffffffffffff;

constexpr DWORD ce_ReplyWaitMs = 3000;  // 응답을 기다리는 최대 시간
constexpr DWORD ce_ReactWaitMs = 300;   // 잘못된 메시지를 보낸 뒤 서버의 반응을 보는 시간

constexpr int ce_RepeatThread = 20;     // d 번 : 스레드 수
constexpr int ce_RepeatCount = 100;    // d 번 : 스레드마다 접속하는 횟수

constexpr int ce_AllClient = 20;     // e 번 : 채팅하는 사람 수
constexpr int ce_AllChat = 50;     // e 번 : 한 사람이 보내는 채팅 수
constexpr int ce_BusyChatter = 10;     // f 번 : 계속 채팅하는 사람 수
constexpr int ce_BusyChurn = 20;     // f 번 : 접속과 끊기를 반복하는 스레드 수
constexpr DWORD ce_BusyMs = 10000;  // f 번 : 실행 시간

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

// 서버가 보내야 하는 응답. 바이트까지 똑같은지 비교한다.
Bytes MakeLoginRes(int64_t accountNo)
{
    Bytes payload;
    PutU16(payload, SC_LOGIN);
    payload.push_back(1);                       // 결과 1 : 성공
    Put(payload, &accountNo, sizeof(accountNo));
    return payload;
}

Bytes MakeChatRes(int64_t accountNo, const WCHAR* nickname, const std::wstring& text)
{
    WCHAR fixedName[ce_NicknameLen] = {};
    wcsncpy_s(fixedName, nickname, _TRUNCATE);

    Bytes payload;
    PutU16(payload, SC_CHAT);
    Put(payload, &accountNo, sizeof(accountNo));
    Put(payload, fixedName, sizeof(fixedName));
    PutU16(payload, static_cast<uint16_t>(text.size() * sizeof(WCHAR)));
    Put(payload, text.data(), text.size() * sizeof(WCHAR));
    return payload;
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

    if (GetType(payload) == CS_CHAT || GetType(payload) == CS_LOGIN)
    {
        wprintf(L"  [에코] 보낸 메시지가 그대로 돌아왔습니다. 서버에 에코 코드가 남아 있습니다.\n");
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

        return true;
    }

    // 정상 종료(FIN) 대신 RST 로 끊는다
    void CloseReset()
    {
        linger opt = { 1, 0 };
        setsockopt(_sock, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&opt), sizeof(opt));
        Close();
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

    // 메시지 하나가 다 모일 때까지 받는다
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
//  응답 확인 : 기대한 응답이 순서대로 똑같이 오는지 본다
// ------------------------------------------------------------------
void PrintDifference(const Bytes& expected, const Bytes& payload)
{
    PrintHex(L"와야 하는 것", expected);
    PrintHex(L"실제로 온 것", payload);

    int64_t hello = 0;
    if (payload.size() == sizeof(hello))
    {
        memcpy(&hello, payload.data(), sizeof(hello));
    }
    if (hello == ce_HelloValue)
    {
        wprintf(L"  → 더미용 접속 패킷입니다. OnAccept 에서 보내는 코드가 남아 있는지 확인하세요.\n");
        return;
    }
    if (GetType(payload) == CS_LOGIN || GetType(payload) == CS_CHAT)
    {
        wprintf(L"  → 보낸 메시지가 그대로 돌아왔습니다. OnRecv 에 에코 코드가 남아 있는지 확인하세요.\n");
        return;
    }

    // 닉네임 40바이트에서 글자가 끝난 뒤의 남는 칸만 다른 경우
    constexpr size_t namePos = 2 + 8;
    constexpr size_t nameBytes = ce_NicknameLen * sizeof(WCHAR);
    if (GetType(payload) == SC_CHAT && payload.size() == expected.size() && payload.size() >= namePos + nameBytes)
    {
        Bytes fixed = payload;
        WCHAR name[ce_NicknameLen];
        memcpy(name, fixed.data() + namePos, nameBytes);
        name[ce_NicknameLen - 1] = L'\0';
        const size_t len = wcslen(name);
        memset(name + len, 0, (ce_NicknameLen - len) * sizeof(WCHAR));
        memcpy(fixed.data() + namePos, name, nameBytes);
        if (fixed == expected)
        {
            wprintf(L"  → 닉네임 뒤의 남는 칸에 다른 값이 있습니다. 재사용한 Player 의 예전 닉네임이 새어 나갔을 수 있습니다.\n");
            wprintf(L"     닉네임을 Player 에 넣을 때 40바이트를 모두 복사하는지 확인하세요.\n");
        }
    }
}

// SC_LOGIN, SC_CHAT 에 들어 있는 계정 번호
int64_t GetAccount(const Bytes& payload)
{
    const size_t pos = GetType(payload) == SC_LOGIN ? 3 : 2;
    int64_t accountNo = 0;
    if (payload.size() >= pos + sizeof(accountNo))
    {
        memcpy(&accountNo, payload.data() + pos, sizeof(accountNo));
    }
    return accountNo;
}

volatile long g_earlyChat = 0;      // 로그인 응답보다 먼저 온 다른 사람의 채팅 수

// 다른 사람의 채팅은 건너뛰고 나에게 온 응답 하나를 받는다
RECV RecvReply(Connection& conn, Bytes& payload, DWORD waitMs, int64_t myAccount, bool waitLogin = false)
{
    const ULONGLONG endTime = GetTickCount64() + waitMs;
    for (;;)
    {
        const ULONGLONG now = GetTickCount64();
        const RECV ret = conn.RecvMessage(payload, endTime > now ? static_cast<DWORD>(endTime - now) : 0);
        if (ret != RECV::OK || GetType(payload) != SC_CHAT || GetAccount(payload) == myAccount)
        {
            return ret;
        }
        if (waitLogin)
        {
            InterlockedIncrement(&g_earlyChat);
        }
        if (GetTickCount64() >= endTime)
        {
            return RECV::TIMEOUT;
        }
    }
}

bool CheckReply(Connection& conn, const std::vector<Bytes>& expected, bool print)
{
    for (size_t i = 0; i < expected.size(); ++i)
    {
        Bytes payload;
        const RECV ret = RecvReply(conn, payload, ce_ReplyWaitMs, GetAccount(expected[i]), GetType(expected[i]) == SC_LOGIN);
        if (ret != RECV::OK)
        {
            wprintf(L"  %d개 중 %d번째 응답을 받지 못했습니다. (%ls)\n", static_cast<int>(expected.size()),
                static_cast<int>(i + 1), ret == RECV::CLOSED ? L"서버가 끊음" : L"3초 동안 안 옴");
            return false;
        }

        if (print)
        {
            PrintMessage(payload);
        }

        if (payload != expected[i])
        {
            wprintf(L"  %d번째 응답이 다릅니다.\n", static_cast<int>(i + 1));
            PrintDifference(expected[i], payload);
            return false;
        }
    }
    return true;
}

bool Login(Connection& conn, int64_t accountNo, const WCHAR* nickname, bool print)
{
    Bytes stream;
    AppendFrame(stream, MakeLogin(accountNo, nickname));
    return conn.Send(stream) && CheckReply(conn, { MakeLoginRes(accountNo) }, print);
}

// ------------------------------------------------------------------
//  1, 2 : 로그인 하나, 채팅 하나
// ------------------------------------------------------------------
constexpr int64_t ce_TestAccount = 1001;
const WCHAR* const g_testName = L"tester";

bool TestLogin()
{
    Connection conn;
    return conn.Connect() && Login(conn, ce_TestAccount, g_testName, true);
}

bool TestChat()
{
    Connection conn;
    if (!conn.Connect() || !Login(conn, ce_TestAccount, g_testName, true))
    {
        return false;
    }

    Bytes stream;
    AppendFrame(stream, MakeChat(L"안녕"));
    PrintHex(L"보냄 (길이 포함)", stream);
    return conn.Send(stream) && CheckReply(conn, { MakeChatRes(ce_TestAccount, g_testName, L"안녕") }, true);
}

// ------------------------------------------------------------------
//  3 : 로그인 1개와 채팅 2개를 1바이트씩 나눠 보내기
// ------------------------------------------------------------------
bool TestOneByte()
{
    Connection conn;
    if (!conn.Connect())
    {
        return false;
    }

    Bytes stream;
    AppendFrame(stream, MakeLogin(ce_TestAccount, g_testName));
    AppendFrame(stream, MakeChat(L"한 바이트씩"));
    AppendFrame(stream, MakeChat(L"보냅니다"));

    for (char c : stream)
    {
        if (!conn.Send(&c, 1))
        {
            wprintf(L"  보내는 도중 서버가 끊었습니다.\n");
            return false;
        }
        Sleep(2);       // 서버의 recv 가 1바이트씩 완료되도록 쉬어 준다
    }
    return CheckReply(conn, { MakeLoginRes(ce_TestAccount), MakeChatRes(ce_TestAccount, g_testName, L"한 바이트씩"),
        MakeChatRes(ce_TestAccount, g_testName, L"보냅니다") }, true);
}

// ------------------------------------------------------------------
//  4 : 로그인 1개와 채팅 10개를 한 번에 붙여 보내기
//      로그인 응답을 기다리지 않고 채팅을 보내도, 서버가 순서대로 처리하면 모두 응답이 온다
// ------------------------------------------------------------------
bool TestMerged()
{
    Connection conn;
    if (!conn.Connect())
    {
        return false;
    }

    Bytes stream;
    std::vector<Bytes> expected;
    AppendFrame(stream, MakeLogin(ce_TestAccount, g_testName));
    expected.push_back(MakeLoginRes(ce_TestAccount));
    for (int i = 1; i <= 10; ++i)
    {
        const std::wstring text = L"붙여 보내기 " + std::to_wstring(i);
        AppendFrame(stream, MakeChat(text));
        expected.push_back(MakeChatRes(ce_TestAccount, g_testName, text));
    }

    wprintf(L"  로그인 1개와 채팅 10개, %d바이트를 send 한 번으로 보냅니다.\n", static_cast<int>(stream.size()));
    return conn.Send(stream) && CheckReply(conn, expected, true);
}

// ------------------------------------------------------------------
//  5 : 채팅 1000개를 무작위 크기로 붙이고 잘라 보내기
// ------------------------------------------------------------------
bool TestRandom()
{
    constexpr int total = 1000;

    const uint32_t seed = g_seed != 0 ? g_seed : static_cast<uint32_t>(GetTickCount64() | 1);
    std::mt19937 rng(seed);
    auto pick = [&rng](int low, int high) { return std::uniform_int_distribution<int>(low, high)(rng); };
    wprintf(L"  시드 : %u (실패하면 이 값으로 똑같이 다시 실행할 수 있습니다)\n", seed);

    Connection conn;
    if (!conn.Connect() || !Login(conn, ce_TestAccount, g_testName, false))
    {
        return false;
    }

    int done = 0;
    while (done < total)
    {
        // 메시지 1 ~ 20개를 이어 붙인다. 채팅은 0 ~ 200 글자
        std::vector<Bytes> expected;
        Bytes stream;
        for (int n = pick(1, 20); n > 0 && done < total; --n, ++done)
        {
            std::wstring text(pick(0, ce_MaxChatBytes / static_cast<int>(sizeof(WCHAR))), L'\0');
            for (WCHAR& c : text)
            {
                c = static_cast<WCHAR>(pick(0xAC00, 0xD7A3));       // 가 ~ 힣
            }
            AppendFrame(stream, MakeChat(text));
            expected.push_back(MakeChatRes(ce_TestAccount, g_testName, text));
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

        if (!CheckReply(conn, expected, false))
        {
            wprintf(L"  %d개째 근처에서 실패했습니다.\n", done);
            return false;
        }
    }
    wprintf(L"  채팅 %d개의 응답이 모두 맞습니다.\n", done);
    return true;
}

// ------------------------------------------------------------------
//  6, 7 : 읽을 수 없는 메시지를 새 연결로 하나씩 보낸 뒤, 같은 연결로 정상 메시지를 보낸다
//         무시하거나 끊으면 통과. 잘못된 메시지에 응답이 오면 실패
// ------------------------------------------------------------------
struct BadCase
{
    std::wstring name;
    Bytes        stream;
    bool         needLogin;         // true 면 로그인한 뒤에 보낸다
};

bool RunBadCases(const std::vector<BadCase>& cases)
{
    bool ok = true;
    for (const BadCase& c : cases)
    {
        Connection conn;
        if (!conn.Connect())
        {
            wprintf(L"  서버가 죽었을 수 있습니다.\n");
            return false;
        }
        if (c.needLogin && !Login(conn, ce_TestAccount, g_testName, false))
        {
            return false;
        }

        Bytes stream = c.stream;
        AppendFrame(stream, c.needLogin ? MakeChat(L"확인") : MakeLogin(ce_TestAccount, g_testName));
        const Bytes expected = c.needLogin ? MakeChatRes(ce_TestAccount, g_testName, L"확인") : MakeLoginRes(ce_TestAccount);
        conn.Send(stream);

        Bytes payload;
        const RECV ret = RecvReply(conn, payload, ce_ReplyWaitMs, ce_TestAccount);
        if (ret == RECV::OK && payload == expected)
        {
            wprintf(L"  %ls → 무시함 (다음 정상 메시지에는 응답)\n", c.name.c_str());
        }
        else if (ret == RECV::CLOSED)
        {
            wprintf(L"  %ls → 서버가 끊음\n", c.name.c_str());
        }
        else if (ret == RECV::TIMEOUT)
        {
            wprintf(L"  %ls → [실패] 다음 정상 메시지에도 응답이 없음\n", c.name.c_str());
            ok = false;
        }
        else
        {
            wprintf(L"  %ls → [실패] 잘못된 메시지에 응답이 옴\n", c.name.c_str());
            PrintDifference(expected, payload);
            ok = false;
        }
    }
    return ok;
}

// 길이 헤더는 자른 크기에 맞게 적는다. 그래서 자르기(LanServer)는 통과하고, 읽기 함수(ChatServer)가 걸러야 한다.
void AddCut(std::vector<BadCase>& cases, const WCHAR* name, const Bytes& payload, size_t cutSize, bool needLogin)
{
    BadCase c;
    c.name = std::wstring(name) + L" " + std::to_wstring(payload.size()) + L" 중 " + std::to_wstring(cutSize) + L"바이트만";
    AppendFrame(c.stream, Bytes(payload.begin(), payload.begin() + cutSize));
    c.needLogin = needLogin;
    cases.push_back(c);
}

bool TestTruncated()
{
    std::vector<BadCase> cases;

    const Bytes chat = MakeChat(L"안녕");
    for (size_t cut = 1; cut < chat.size(); ++cut)
    {
        AddCut(cases, L"CS_CHAT", chat, cut, true);
    }

    const Bytes login = MakeLogin(ce_TestAccount, g_testName);
    for (size_t cut : { 2, 4, 9, 10, 30, 49 })
    {
        AddCut(cases, L"CS_LOGIN", login, cut, false);
    }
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
            c.needLogin = true;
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

    Bytes unknown;
    PutU16(unknown, 99);
    add(L"모르는 타입 99", unknown);

    if (!RunBadCases(cases))
    {
        return false;
    }

    // 닉네임 20칸을 0 없이 꽉 채운 로그인. 로그인은 성공하고, 이름은 19글자로 끝나야 한다.
    Connection conn;
    if (!conn.Connect())
    {
        return false;
    }
    Bytes fullName = MakeLogin(ce_TestAccount, L"");
    const std::wstring name(ce_NicknameLen, L'나');
    memcpy(fullName.data() + 2 + 8, name.data(), ce_NicknameLen * sizeof(WCHAR));

    Bytes stream;
    AppendFrame(stream, fullName);
    AppendFrame(stream, MakeChat(L"이름 확인"));
    wprintf(L"  닉네임 20칸이 꽉 찬 로그인\n");
    return conn.Send(stream) && CheckReply(conn, { MakeLoginRes(ce_TestAccount),
        MakeChatRes(ce_TestAccount, std::wstring(ce_NicknameLen - 1, L'나').c_str(), L"이름 확인") }, true);
}

// ------------------------------------------------------------------
//  8 : 길이 헤더를 속이기. 앞의 3개는 서버가 끊고, 마지막은 나머지를 기다려야 한다
// ------------------------------------------------------------------
bool TestFakeLength()
{
    struct { const WCHAR* name; uint16_t len; int bodySize; bool mustClose; } cases[] =
    {
        { L"길이 0", 0, 0, true },
        { L"길이 1001 (최대 1000 초과)", ce_MaxPayload + 1, ce_MaxPayload + 1, true },
        { L"길이 65535", 0xFFFF, 100, true },
        { L"길이 100, 10바이트만 보냄", 100, 10, false }
    };

    bool ok = true;
    for (const auto& c : cases)
    {
        Connection conn;
        if (!conn.Connect())
        {
            return false;
        }

        Bytes stream;
        PutU16(stream, c.len);
        stream.insert(stream.end(), c.bodySize, 'A');
        conn.Send(stream);

        const RECV ret = conn.RecvSome(GetTickCount64() + (c.mustClose ? ce_ReplyWaitMs : ce_ReactWaitMs));
        const bool pass = ret == (c.mustClose ? RECV::CLOSED : RECV::TIMEOUT);
        wprintf(L"  %ls → %ls%ls\n", c.name, pass ? L"" : L"[실패] ",
            ret == RECV::CLOSED ? L"서버가 끊음" : (ret == RECV::OK ? L"응답이 옴" : L"반응 없음"));
        ok = ok && pass;
    }
    return ok;
}

// ------------------------------------------------------------------
//  b, c : 로그인 규칙을 어기면 서버가 끊는지 본다
// ------------------------------------------------------------------
bool MustClose(Connection& conn)
{
    Bytes payload;
    const RECV ret = RecvReply(conn, payload, ce_ReplyWaitMs, ce_TestAccount);
    if (ret == RECV::CLOSED)
    {
        wprintf(L"  서버가 끊었습니다.\n");
        return true;
    }
    if (ret == RECV::TIMEOUT)
    {
        wprintf(L"  3초가 지나도 서버가 끊지 않았습니다.\n");
        return false;
    }
    wprintf(L"  끊지 않고 응답을 보냈습니다.\n");
    PrintMessage(payload);
    return false;
}

bool TestChatWithoutLogin()
{
    Connection conn;
    if (!conn.Connect())
    {
        return false;
    }
    Bytes stream;
    AppendFrame(stream, MakeChat(L"로그인 안 했어요"));
    return conn.Send(stream) && MustClose(conn);
}

bool TestLoginTwice()
{
    Connection conn;
    if (!conn.Connect() || !Login(conn, ce_TestAccount, g_testName, true))
    {
        return false;
    }
    wprintf(L"  같은 연결로 한 번 더 로그인합니다.\n");
    Bytes stream;
    AppendFrame(stream, MakeLogin(ce_TestAccount + 1, L"tester2"));
    return conn.Send(stream) && MustClose(conn);
}

// ------------------------------------------------------------------
//  d : 여러 스레드가 접속, 로그인, 채팅, 끊기를 반복한다
//      Player 를 담는 자료구조에 여러 워커가 동시에 들어가게 만들고, 남의 닉네임이 오지 않는지 본다
// ------------------------------------------------------------------
volatile long g_repeatFail = 0;
volatile long g_repeatLogin = 0;

unsigned __stdcall RepeatThread(void* arg)
{
    const int index = static_cast<int>(reinterpret_cast<intptr_t>(arg));
    std::mt19937 rng(static_cast<uint32_t>(GetTickCount64()) + index * 7919);
    auto pick = [&rng](int low, int high) { return std::uniform_int_distribution<int>(low, high)(rng); };

    for (int i = 0; i < ce_RepeatCount && g_repeatFail == 0; ++i)
    {
        Connection conn;
        if (!conn.Connect())
        {
            InterlockedIncrement(&g_repeatFail);
            return 0;
        }

        const int kind = pick(0, 3);        // 0 : 접속만 하고 끊기
        if (kind != 0)
        {
            const int64_t accountNo = static_cast<int64_t>(index + 1) * 100000 + i;
            const std::wstring name = L"user" + std::to_wstring(accountNo);
            if (!Login(conn, accountNo, name.c_str(), false))
            {
                InterlockedIncrement(&g_repeatFail);
                return 0;
            }
            InterlockedIncrement(&g_repeatLogin);

            Bytes stream;
            std::vector<Bytes> expected;
            for (int n = pick(1, 20); n > 0; --n)
            {
                const std::wstring text = name + L" : " + std::to_wstring(n);
                AppendFrame(stream, MakeChat(text));
                expected.push_back(MakeChatRes(accountNo, name.c_str(), text));
            }
            conn.Send(stream);

            // 1 : 응답을 안 읽고 끊기, 2 와 3 : 응답을 모두 확인하고 끊기
            if (kind != 1 && !CheckReply(conn, expected, false))
            {
                InterlockedIncrement(&g_repeatFail);
                return 0;
            }
        }

        if (pick(0, 1) == 0)
        {
            conn.CloseReset();
        }
    }
    return 0;
}

bool TestRepeat()
{
    wprintf(L"  스레드 %d개가 각각 %d번씩 접속, 로그인, 채팅, 끊기를 반복합니다.\n", ce_RepeatThread, ce_RepeatCount);
    g_repeatFail = 0;
    g_repeatLogin = 0;

    HANDLE threads[ce_RepeatThread];
    int count = 0;
    for (int i = 0; i < ce_RepeatThread; ++i)
    {
        const uintptr_t handle = _beginthreadex(nullptr, 0, RepeatThread, reinterpret_cast<void*>(static_cast<intptr_t>(i)), 0, nullptr);
        if (handle != 0)
        {
            threads[count++] = reinterpret_cast<HANDLE>(handle);
        }
    }
    WaitForMultipleObjects(count, threads, TRUE, INFINITE);
    for (int i = 0; i < count; ++i)
    {
        CloseHandle(threads[i]);
    }

    wprintf(L"  로그인 %d번, 실패 %d번\n", static_cast<int>(g_repeatLogin), static_cast<int>(g_repeatFail));
    wprintf(L"  1 ~ 2초 뒤 서버 콘솔에서 접속 수와 플레이어 수가 모두 0인지 확인하세요.\n");
    return count == ce_RepeatThread && g_repeatFail == 0;
}

// ------------------------------------------------------------------
//  e : 여러 명이 동시에 채팅하고, 모두가 모든 채팅을 한 번씩 받았는지 본다
//      말한 사람마다 보낸 순서대로 와야 한다. 서로 다른 사람의 채팅 순서는 받는 사람마다 달라도 된다. (9, 10단계에서 맞춘다)
// ------------------------------------------------------------------
constexpr int64_t ce_AllAccount = 5000001;      // e 번이 쓰는 첫 계정 번호

struct AllClient
{
    Connection       conn;
    int              index = 0;
    std::vector<int> order;                     // 받은 순서대로, 말한 사람의 번호
    int              next[ce_AllClient] = {};   // 말한 사람마다 지금까지 받은 수
    bool             ok = false;
    std::wstring     error;
};

std::wstring AllName(int index)
{
    return L"chat" + std::to_wstring(index + 1);
}

Bytes MakeAllChat(int index, int number)
{
    const std::wstring name = AllName(index);
    return MakeChatRes(ce_AllAccount + index, name.c_str(), name + L"의 " + std::to_wstring(number) + L"번째 채팅");
}

// 메시지 하나를 받아 확인한다. 실패하면 error 에 이유를 남긴다
bool AllRecvOne(AllClient& client)
{
    Bytes payload;
    const RECV ret = client.conn.RecvMessage(payload, ce_ReplyWaitMs);
    if (ret != RECV::OK)
    {
        client.error = (ret == RECV::CLOSED ? L"서버가 끊음" : L"3초 동안 아무것도 안 옴");
        return false;
    }

    const int64_t sender = GetAccount(payload) - ce_AllAccount;
    if (GetType(payload) != SC_CHAT || sender < 0 || sender >= ce_AllClient)
    {
        return true;                            // 이 테스트와 상관없는 사람의 채팅
    }

    const int number = client.next[sender] + 1;
    if (number > ce_AllChat || payload != MakeAllChat(static_cast<int>(sender), number))
    {
        client.error = AllName(static_cast<int>(sender)) + L"의 " + std::to_wstring(number) + L"번째 채팅이 와야 하는데 다른 것이 옴 (빠짐, 중복 또는 순서 바뀜)";
        return false;
    }
    client.next[sender] = number;
    client.order.push_back(static_cast<int>(sender));
    return true;
}

unsigned __stdcall AllThread(void* arg)
{
    AllClient& client = *static_cast<AllClient*>(arg);
    const std::wstring name = AllName(client.index);

    for (int number = 1; number <= ce_AllChat; ++number)
    {
        Bytes stream;
        AppendFrame(stream, MakeChat(name + L"의 " + std::to_wstring(number) + L"번째 채팅"));
        if (!client.conn.Send(stream))
        {
            client.error = L"보내는 도중 서버가 끊음";
            return 0;
        }
        while (client.next[client.index] < number)      // 내 채팅이 돌아오면 다음 것을 보낸다
        {
            if (!AllRecvOne(client))
            {
                return 0;
            }
        }
    }
    while (client.order.size() < static_cast<size_t>(ce_AllClient) * ce_AllChat)
    {
        if (!AllRecvOne(client))
        {
            return 0;
        }
    }
    client.ok = true;
    return 0;
}

bool TestAllChat()
{
    constexpr int total = ce_AllClient * ce_AllChat;
    wprintf(L"  %d명이 채팅을 %d개씩 보냅니다. 모두가 %d개를 받아야 합니다.\n", ce_AllClient, ce_AllChat, total);

    Connection outsider;                        // 접속만 하고 로그인하지 않은 사람
    if (!outsider.Connect())
    {
        return false;
    }

    std::vector<AllClient> clients(ce_AllClient);
    for (int i = 0; i < ce_AllClient; ++i)
    {
        clients[i].index = i;
        if (!clients[i].conn.Connect() || !Login(clients[i].conn, ce_AllAccount + i, AllName(i).c_str(), false))
        {
            return false;
        }
    }

    std::vector<HANDLE> threads;
    for (AllClient& client : clients)
    {
        const uintptr_t handle = _beginthreadex(nullptr, 0, AllThread, &client, 0, nullptr);
        if (handle != 0)
        {
            threads.push_back(reinterpret_cast<HANDLE>(handle));
        }
    }
    WaitForMultipleObjects(static_cast<DWORD>(threads.size()), threads.data(), TRUE, INFINITE);
    for (HANDLE handle : threads)
    {
        CloseHandle(handle);
    }

    bool ok = true;
    int differentOrder = 0;
    for (const AllClient& client : clients)
    {
        if (!client.ok)
        {
            wprintf(L"  [실패] %ls : %d개를 받고 멈춤. %ls\n", AllName(client.index).c_str(),
                static_cast<int>(client.order.size()), client.error.c_str());
            ok = false;
        }
        differentOrder += client.order != clients[0].order ? 1 : 0;
    }

    if (outsider.RecvSome(GetTickCount64() + ce_ReactWaitMs) == RECV::OK)
    {
        wprintf(L"  [실패] 로그인하지 않은 접속에도 채팅이 갔습니다.\n");
        ok = false;
    }

    if (ok)
    {
        wprintf(L"  모두 %d개를 받았고, 로그인하지 않은 접속에는 가지 않았습니다.\n", total);
        wprintf(L"  %ls과 받은 순서가 다른 사람 : %d명 (지금은 달라도 정상)\n", AllName(0).c_str(), differentOrder);
    }
    return ok;
}

// ------------------------------------------------------------------
//  f : 채팅이 계속 오가는 동안 다른 사람들이 접속, 로그인, 끊기를 반복한다
//      서버가 데드락에 걸리면 채팅하는 사람이 자기 채팅을 돌려받지 못한다
// ------------------------------------------------------------------
volatile long g_busyStop = 0;
volatile long g_busyFail = 0;
volatile long g_busyChat = 0;
volatile long g_busyLogin = 0;

void BusyFail(const WCHAR* reason)
{
    if (InterlockedIncrement(&g_busyFail) == 1)     // 첫 번째 이유만 출력한다
    {
        wprintf(L"  [실패] %ls\n", reason);
    }
    InterlockedExchange(&g_busyStop, 1);
}

unsigned __stdcall BusyChatThread(void* arg)
{
    const int64_t accountNo = 6000001 + static_cast<int64_t>(reinterpret_cast<intptr_t>(arg));
    const std::wstring name = L"busy" + std::to_wstring(accountNo);

    Connection conn;
    if (!conn.Connect() || !Login(conn, accountNo, name.c_str(), false))
    {
        BusyFail(L"채팅할 사람이 로그인하지 못했습니다.");
        return 0;
    }

    for (int number = 1; g_busyStop == 0; ++number)
    {
        const std::wstring text = std::to_wstring(number);
        Bytes stream;
        AppendFrame(stream, MakeChat(text));
        conn.Send(stream);

        Bytes payload;
        const RECV ret = RecvReply(conn, payload, ce_ReplyWaitMs, accountNo);
        if (ret == RECV::TIMEOUT)
        {
            BusyFail(L"3초 동안 내 채팅이 돌아오지 않습니다. 서버가 멈췄을 수 있습니다. (데드락)");
            return 0;
        }
        if (ret == RECV::CLOSED)
        {
            BusyFail(L"채팅하던 사람을 서버가 끊었습니다.");
            return 0;
        }
        if (payload != MakeChatRes(accountNo, name.c_str(), text))
        {
            BusyFail(L"내 채팅과 다른 내용이 왔습니다.");
            return 0;
        }
        InterlockedIncrement(&g_busyChat);
    }
    return 0;
}

unsigned __stdcall BusyChurnThread(void* arg)
{
    const int index = static_cast<int>(reinterpret_cast<intptr_t>(arg));
    std::mt19937 rng(static_cast<uint32_t>(GetTickCount64()) + index * 7919);

    for (int i = 0; g_busyStop == 0; ++i)
    {
        const int64_t accountNo = 7000000 + static_cast<int64_t>(index) * 100000 + i;
        Connection conn;
        if (!conn.Connect() || !Login(conn, accountNo, L"churn", false))
        {
            if (g_busyStop == 0)
            {
                BusyFail(L"들락날락하는 사람이 로그인하지 못했습니다.");
            }
            return 0;
        }
        InterlockedIncrement(&g_busyLogin);

        Sleep(rng() % 5);
        if (rng() % 2 == 0)
        {
            conn.CloseReset();
        }
    }
    return 0;
}

bool TestBusy()
{
    wprintf(L"  %d명이 계속 채팅하는 동안 스레드 %d개가 접속, 로그인, 끊기를 %d초 동안 반복합니다.\n",
        ce_BusyChatter, ce_BusyChurn, static_cast<int>(ce_BusyMs / 1000));
    g_busyStop = g_busyFail = g_busyChat = g_busyLogin = 0;

    std::vector<HANDLE> threads;
    auto start = [&threads](unsigned(__stdcall* func)(void*), int count)
        {
            for (int i = 0; i < count; ++i)
            {
                const uintptr_t handle = _beginthreadex(nullptr, 0, func, reinterpret_cast<void*>(static_cast<intptr_t>(i)), 0, nullptr);
                if (handle != 0)
                {
                    threads.push_back(reinterpret_cast<HANDLE>(handle));
                }
            }
        };
    start(BusyChatThread, ce_BusyChatter);
    start(BusyChurnThread, ce_BusyChurn);

    const ULONGLONG endTime = GetTickCount64() + ce_BusyMs;
    while (GetTickCount64() < endTime && g_busyStop == 0)
    {
        Sleep(50);
    }
    InterlockedExchange(&g_busyStop, 1);
    WaitForMultipleObjects(static_cast<DWORD>(threads.size()), threads.data(), TRUE, INFINITE);
    for (HANDLE handle : threads)
    {
        CloseHandle(handle);
    }

    wprintf(L"  돌려받은 채팅 %d개, 들락날락한 로그인 %d번\n", static_cast<int>(g_busyChat), static_cast<int>(g_busyLogin));
    wprintf(L"  로그인 응답보다 먼저 온 다른 사람의 채팅 : 지금까지 %d개 (지금은 있어도 정상)\n", static_cast<int>(g_earlyChat));
    wprintf(L"  1 ~ 2초 뒤 서버 콘솔에서 접속 수와 플레이어 수가 모두 0인지 확인하세요.\n");
    return g_busyFail == 0;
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
struct TestItem
{
    WCHAR        key;
    const WCHAR* name;
    bool       (*func)();
};

const TestItem g_tests[] =
{
    { L'1', L"로그인 1개",              TestLogin },
    { L'2', L"로그인하고 채팅 1개",     TestChat },
    { L'3', L"1바이트씩 쪼개기",        TestOneByte },
    { L'4', L"로그인 + 채팅 10개 붙이기", TestMerged },
    { L'5', L"무작위 채팅 1000개",      TestRandom },
    { L'6', L"잘린 메시지",             TestTruncated },
    { L'7', L"거짓 채팅 길이",          TestFakeChatBytes },
    { L'8', L"거짓 헤더 길이",          TestFakeLength },
    { L'b', L"로그인 안 하고 채팅",     TestChatWithoutLogin },
    { L'c', L"로그인 두 번",            TestLoginTwice },
    { L'd', L"접속과 끊기 반복",        TestRepeat },
    { L'e', L"전체 채팅",               TestAllChat },
    { L'f', L"채팅 중에 접속과 끊기",   TestBusy }
};

const TestItem* FindTest(WCHAR key)
{
    for (const TestItem& test : g_tests)
    {
        if (test.key == key)
        {
            return &test;
        }
    }
    return nullptr;
}

bool RunTest(const TestItem& test)
{
    wprintf(L"\n[%lc] %ls\n", test.key, test.name);
    const bool ok = test.func();
    wprintf(ok ? L"  => 통과\n" : L"  => 실패\n");
    return ok;
}

// 실패한 테스트 수를 반환한다
int RunAll()
{
    std::wstring failed;
    int fail = 0;
    for (const TestItem& test : g_tests)
    {
        if (!RunTest(test))
        {
            failed += L" ";
            failed += test.key;
            ++fail;
        }
    }
    wprintf(L"\n%d개 중 실패 %d개%ls%ls\n", static_cast<int>(_countof(g_tests)), fail, fail ? L" :" : L"", failed.c_str());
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
        const TestItem* test = FindTest(argv[3][0]);
        ret = test != nullptr ? (RunTest(*test) ? 0 : 1) : RunAll();
        WSACleanup();
        return ret;
    }

    for (;;)
    {
        wprintf(L"\n===== 테스트 클라이언트 (%ls:%d) =====\n", g_ip, g_port);
        wprintf(L" 1 로그인 1개            2 로그인하고 채팅 1개   3 1바이트씩 쪼개기\n");
        wprintf(L" 4 로그인 + 채팅 10개    5 무작위 채팅 1000개    6 잘린 메시지\n");
        wprintf(L" 7 거짓 채팅 길이        8 거짓 헤더 길이\n");
        wprintf(L" b 로그인 안 하고 채팅   c 로그인 두 번          d 접속과 끊기 반복\n");
        wprintf(L" e 전체 채팅             f 채팅 중에 접속과 끊기\n");
        wprintf(L" 9 직접 채팅             a 모두 실행             q 종료\n> ");

        const WCHAR key = static_cast<WCHAR>(_getwch());
        wprintf(L"%lc\n", key >= L' ' ? key : L' ');
        if (key == L'q')
        {
            break;
        }
        else if (const TestItem* test = FindTest(key))
        {
            RunTest(*test);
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
}*/
