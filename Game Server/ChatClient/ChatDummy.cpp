// ==================================================================
//  ChatDummy.cpp : 전체 채팅 부하 측정기 (Windows x64 콘솔)
//
//  N 명이 로그인한 뒤, 각자 정한 간격으로 채팅을 보내고 모두의 채팅을 받는다.
//  내용이 맞는지는 TestClient 가 본다. 여기서는 개수, 응답 시간, 끊긴 사람만 잰다.
//
//  사용법
//   ChatDummy.exe IP 포트 인원 간격(ms) 시간(초) [느린 사람 수] [스레드 수]
//
//   ChatDummy.exe 192.168.0.10 6000 100 1000 60         100명이 1초에 한 번씩, 60초 동안 잰다
//   ChatDummy.exe 192.168.0.10 6000 100 0 60            간격 0 : 내 채팅이 돌아오면 바로 다음 것을 보낸다 (최대 속도)
//   ChatDummy.exe 192.168.0.10 6000 100 100 60 1        그중 1명은 보내기만 하고 받지 않는다 (느린 사람)
//
//  응답 시간 : 내가 보낸 채팅이 나에게 돌아올 때까지의 시간
//  서버와 다른 PC 에서 돌려야 한다. 같은 PC 에서 돌리면 서로 CPU 를 빼앗는다.
// ==================================================================
#define NOMINMAX
#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>
#include <timeapi.h>
#include <process.h>
#include <fcntl.h>
#include <io.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <random>
#include <string>
#include <vector>

#pragma comment(lib, "Ws2_32.lib")
#pragma comment(lib, "Winmm.lib")

// ------------------------------------------------------------------
//  프로토콜 : 서버의 ChatProtocol.h 와 값이 같아야 한다
// ------------------------------------------------------------------
constexpr uint16_t CS_LOGIN = 1;        // 계정 번호 8, 닉네임 40
constexpr uint16_t SC_LOGIN = 2;        // 결과 1, 계정 번호 8
constexpr uint16_t CS_CHAT = 3;        // 채팅 바이트 수 2, 채팅 내용
constexpr uint16_t SC_CHAT = 4;        // 계정 번호 8, 닉네임 40, 채팅 바이트 수 2, 채팅 내용

constexpr int     ce_LenSize = 2;
constexpr int     ce_NicknameLen = 20;
constexpr int64_t ce_FirstAccount = 8000001;

constexpr DWORD ce_WarmupMs = 3000;     // 처음 3초는 결과에 넣지 않는다
constexpr DWORD ce_DrainMs = 3000;     // 다 보낸 뒤 3초 동안 아무것도 안 오면 끝낸다

constexpr int ce_RecvBufSize = 256 * 1024;
constexpr int ce_LatencyUnit = 100;    // 응답 시간을 100㎲ 단위로 센다
constexpr int ce_LatencyCount = 100000; // 10초까지

const WCHAR g_chatText[] = L"안녕하세요 반가워요";     // 10글자

// ------------------------------------------------------------------
//  설정과 상태
// ------------------------------------------------------------------
WCHAR    g_ip[64] = L"127.0.0.1";
uint16_t g_port = 6000;
int      g_clientCount = 100;
int      g_intervalMs = 1000;
int      g_seconds = 60;
int      g_slowCount = 0;
int      g_threadCount = 0;

LONGLONG g_qpcFreq = 1;

enum STATE { STATE_LOGIN, STATE_RUN, STATE_DRAIN, STATE_END };
volatile long g_state = STATE_LOGIN;
volatile long g_measure = 0;            // 1 이면 응답 시간을 기록한다
volatile long g_loginCount = 0;
volatile long g_closedCount = 0;        // 서버가 끊은 사람 (느린 사람 제외)
volatile long g_slowClosedCount = 0;    // 서버가 끊은 느린 사람
volatile long g_error = 0;

struct Client
{
    SOCKET   sock = INVALID_SOCKET;
    int64_t  accountNo = 0;
    bool     slow = false;
    bool     login = false;
    bool     waitMine = false;          // 간격 0 일 때 : 내 채팅이 돌아오기를 기다리는 중
    LONGLONG nextSend = 0;              // 다음에 보낼 시각 (QPC)
    std::deque<LONGLONG> sendTimes;     // 보냈지만 아직 안 돌아온 채팅의 보낸 시각
    std::vector<char>    remain;        // 메시지 하나가 덜 온 데이터
};

// 스레드마다 하나. 자기 것만 고치므로 락이 필요 없다. (메인 스레드는 읽기만 한다)
struct Worker
{
    std::vector<std::unique_ptr<Client>> clients;
    char pad1[64];                      // 다른 스레드의 데이터와 같은 캐시 라인에 놓이지 않게 한다
    volatile LONG64 sendCount = 0;
    volatile LONG64 recvCount = 0;      // 받은 SC_CHAT
    volatile LONG64 latencySum = 0;     // ㎲
    volatile LONG64 latencyNum = 0;
    volatile LONG64 latencyMax = 0;     // ㎲, 메인이 1초마다 0 으로 되돌린다
    char pad2[64];
    std::vector<uint32_t> histogram = std::vector<uint32_t>(ce_LatencyCount + 1);
};

int Clamp(int value, int low, int high)
{
    return std::max(low, std::min(value, high));
}

LONGLONG Now()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

void Put(std::vector<char>& out, const void* src, size_t size)
{
    const char* p = static_cast<const char*>(src);
    out.insert(out.end(), p, p + size);
}

std::vector<char> MakeLogin(int64_t accountNo)
{
    WCHAR name[ce_NicknameLen] = {};
    swprintf_s(name, L"dummy%lld", static_cast<long long>(accountNo - ce_FirstAccount + 1));

    const uint16_t len = 2 + 8 + sizeof(name);
    std::vector<char> out;
    Put(out, &len, sizeof(len));
    Put(out, &CS_LOGIN, sizeof(CS_LOGIN));
    Put(out, &accountNo, sizeof(accountNo));
    Put(out, name, sizeof(name));
    return out;
}

std::vector<char> MakeChat()
{
    const uint16_t bytes = static_cast<uint16_t>(wcslen(g_chatText) * sizeof(WCHAR));
    const uint16_t len = 2 + 2 + bytes;
    std::vector<char> out;
    Put(out, &len, sizeof(len));
    Put(out, &CS_CHAT, sizeof(CS_CHAT));
    Put(out, &bytes, sizeof(bytes));
    Put(out, g_chatText, bytes);
    return out;
}

// ------------------------------------------------------------------
//  연결과 로그인
// ------------------------------------------------------------------
void CloseClient(Client& client)
{
    if (client.sock == INVALID_SOCKET)
    {
        return;
    }
    closesocket(client.sock);
    client.sock = INVALID_SOCKET;
    if (g_state != STATE_END)
    {
        InterlockedIncrement(client.slow ? &g_slowClosedCount : &g_closedCount);
    }
}

bool ConnectClient(Client& client)
{
    client.sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (client.sock == INVALID_SOCKET)
    {
        wprintf(L"socket : %d\n", WSAGetLastError());
        return false;
    }

    int noDelay = 1;
    setsockopt(client.sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));

    SOCKADDR_IN addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(g_port);
    if (InetPtonW(AF_INET, g_ip, &addr.sin_addr) != 1)
    {
        wprintf(L"IP 주소가 잘못됐습니다 : %ls\n", g_ip);
        return false;
    }
    if (connect(client.sock, reinterpret_cast<SOCKADDR*>(&addr), sizeof(addr)) == SOCKET_ERROR)
    {
        wprintf(L"connect : %d (서버가 켜져 있는지 확인하세요)\n", WSAGetLastError());
        return false;
    }

    u_long nonBlock = 1;
    ioctlsocket(client.sock, FIONBIO, &nonBlock);

    const std::vector<char> login = MakeLogin(client.accountNo);
    return send(client.sock, login.data(), static_cast<int>(login.size()), 0) == static_cast<int>(login.size());
}

// ------------------------------------------------------------------
//  받기
// ------------------------------------------------------------------
void OnMessage(Worker& worker, Client& client, const char* payload, int len, LONGLONG now)
{
    uint16_t type = 0;
    int64_t accountNo = 0;
    if (len < 2)
    {
        return;
    }
    memcpy(&type, payload, sizeof(type));

    if (type == SC_LOGIN && !client.login)
    {
        client.login = true;
        InterlockedIncrement(&g_loginCount);
    }
    else if (type == SC_CHAT && len >= 10)
    {
        worker.recvCount = worker.recvCount + 1;
        memcpy(&accountNo, payload + 2, sizeof(accountNo));
        if (accountNo == client.accountNo && !client.sendTimes.empty())
        {
            const LONGLONG us = (now - client.sendTimes.front()) * 1000000 / g_qpcFreq;
            client.sendTimes.pop_front();
            client.waitMine = false;

            if (us > worker.latencyMax)
            {
                worker.latencyMax = us;
            }
            if (g_measure != 0)
            {
                worker.latencySum = worker.latencySum + us;
                worker.latencyNum = worker.latencyNum + 1;
                ++worker.histogram[static_cast<size_t>(std::min<LONGLONG>(us / ce_LatencyUnit, ce_LatencyCount))];
            }
        }
    }
}

// 소켓에 온 데이터를 읽어 메시지로 자른다. 끊겼으면 false
bool RecvClient(Worker& worker, Client& client, std::vector<char>& buffer)
{
    // 지난번에 덜 온 데이터를 앞에 두고 그 뒤에 이어 받는다
    const int remain = static_cast<int>(client.remain.size());
    if (remain > 0)
    {
        memcpy(buffer.data(), client.remain.data(), remain);
    }

    const int received = recv(client.sock, buffer.data() + remain, static_cast<int>(buffer.size()) - remain, 0);
    if (received == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)
    {
        return true;
    }
    if (received <= 0)
    {
        return false;
    }

    const LONGLONG now = Now();
    const int size = remain + received;
    int pos = 0;
    while (size - pos >= ce_LenSize)
    {
        uint16_t len;
        memcpy(&len, buffer.data() + pos, sizeof(len));
        if (size - pos < ce_LenSize + len)
        {
            break;
        }
        OnMessage(worker, client, buffer.data() + pos + ce_LenSize, len, now);
        pos += ce_LenSize + len;
    }
    client.remain.assign(buffer.begin() + pos, buffer.begin() + size);
    return true;
}

// ------------------------------------------------------------------
//  스레드 : 맡은 사람들의 보내기와 받기를 모두 한다
// ------------------------------------------------------------------
unsigned __stdcall WorkerThread(void* arg)
{
    Worker& worker = *static_cast<Worker*>(arg);
    std::vector<char> buffer(ce_RecvBufSize);
    const std::vector<char> chat = MakeChat();
    const LONGLONG interval = g_qpcFreq * g_intervalMs / 1000;

    for (auto& client : worker.clients)
    {
        if (!ConnectClient(*client))
        {
            InterlockedExchange(&g_error, 1);
            return 0;
        }
    }

    std::mt19937 rng(GetCurrentThreadId());
    bool started = false;
    std::vector<WSAPOLLFD> fds;
    std::vector<Client*> polled;

    while (g_state != STATE_END)
    {
        // 받기
        fds.clear();
        polled.clear();
        for (auto& client : worker.clients)
        {
            // 느린 사람은 로그인한 뒤로 받지 않는다
            if (client->sock != INVALID_SOCKET && !(client->slow && client->login))
            {
                WSAPOLLFD fd = {};
                fd.fd = client->sock;
                fd.events = POLLRDNORM;
                fds.push_back(fd);
                polled.push_back(client.get());
            }
        }
        if (fds.empty())
        {
            Sleep(1);
        }
        else if (WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), 1) > 0)
        {
            for (size_t i = 0; i < fds.size(); ++i)
            {
                if (fds[i].revents != 0 && !RecvClient(worker, *polled[i], buffer))
                {
                    CloseClient(*polled[i]);
                }
            }
        }

        // 보내기
        if (g_state != STATE_RUN)
        {
            continue;
        }
        LONGLONG now = Now();
        if (!started)
        {
            // 모두가 한꺼번에 보내지 않도록 첫 시각을 흩어 놓는다
            started = true;
            for (auto& client : worker.clients)
            {
                client->nextSend = now + (interval > 0 ? static_cast<LONGLONG>(rng() / 4294967296.0 * interval) : 0);
            }
        }
        for (auto& client : worker.clients)
        {
            if (client->sock == INVALID_SOCKET)
            {
                continue;
            }
            // 느린 사람은 돌아오는 것을 안 보므로 간격 0 이어도 1초에 한 번만 보낸다
            const LONGLONG step = interval > 0 ? interval : (client->slow ? g_qpcFreq : 0);
            if (step > 0 ? now < client->nextSend : client->waitMine)
            {
                continue;
            }

            now = Now();
            const int sent = send(client->sock, chat.data(), static_cast<int>(chat.size()), 0);
            if (sent == static_cast<int>(chat.size()))
            {
                worker.sendCount = worker.sendCount + 1;
                client->waitMine = true;
                if (!client->slow)
                {
                    client->sendTimes.push_back(now);
                }
            }
            else if (WSAGetLastError() != WSAEWOULDBLOCK)
            {
                CloseClient(*client);
                continue;
            }
            // 보낸 시각이 아니라 정해진 시각에 간격을 더한다. 많이 밀렸으면 지금부터 다시 센다
            client->nextSend += step;
            if (client->nextSend < now)
            {
                client->nextSend = now + step;
            }
        }
    }

    for (auto& client : worker.clients)
    {
        CloseClient(*client);
    }
    return 0;
}

// ------------------------------------------------------------------
//  메인 : 1초마다 출력하고 결과를 정리한다
// ------------------------------------------------------------------
struct Total
{
    LONG64 send = 0, recv = 0, latencySum = 0, latencyNum = 0;
};

Total GetTotal(const std::vector<std::unique_ptr<Worker>>& workers)
{
    Total total;
    for (const auto& worker : workers)
    {
        total.send += worker->sendCount;
        total.recv += worker->recvCount;
        total.latencySum += worker->latencySum;
        total.latencyNum += worker->latencyNum;
    }
    return total;
}

double TakeMaxMs(std::vector<std::unique_ptr<Worker>>& workers)
{
    LONG64 maxUs = 0;
    for (auto& worker : workers)
    {
        maxUs = std::max(maxUs, InterlockedExchange64(&worker->latencyMax, 0));
    }
    return maxUs / 1000.0;
}

// 빠른 순서로 줄 세웠을 때 percent 위치의 응답 시간 (ms)
double GetPercentile(const std::vector<std::unique_ptr<Worker>>& workers, LONG64 count, double percent)
{
    const LONG64 target = static_cast<LONG64>(count * percent / 100.0);
    LONG64 sum = 0;
    for (int i = 0; i <= ce_LatencyCount; ++i)
    {
        for (const auto& worker : workers)
        {
            sum += worker->histogram[i];
        }
        if (sum > target)
        {
            return (i + 1) * ce_LatencyUnit / 1000.0;
        }
    }
    return 0;
}

int wmain(int argc, wchar_t* argv[])
{
    // 한글 출력. 이 뒤로는 wprintf 만 쓴다
    (void)_setmode(_fileno(stdout), _O_U16TEXT);

    if (argc < 6)
    {
        wprintf(L"사용법 : ChatDummy.exe IP 포트 인원 간격(ms) 시간(초) [느린 사람 수] [스레드 수]\n");
        wprintf(L"예     : ChatDummy.exe 127.0.0.1 6000 100 1000 60\n");
        return 1;
    }
    wcsncpy_s(g_ip, argv[1], _TRUNCATE);
    g_port = static_cast<uint16_t>(_wtoi(argv[2]));
    g_clientCount = std::max(1, _wtoi(argv[3]));
    g_intervalMs = Clamp(_wtoi(argv[4]), 0, 20000);        // 서버는 30초 동안 조용하면 끊는다
    g_seconds = std::max(1, _wtoi(argv[5]));
    g_slowCount = argc > 6 ? Clamp(_wtoi(argv[6]), 0, g_clientCount - 1) : 0;

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    g_threadCount = argc > 7 ? _wtoi(argv[7]) : static_cast<int>(std::min<DWORD>(si.dwNumberOfProcessors, 8));
    g_threadCount = Clamp(g_threadCount, 1, std::min(g_clientCount, 64));

    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    g_qpcFreq = freq.QuadPart;

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        return 1;
    }
    timeBeginPeriod(1);

    wprintf(L"%ls:%d  %d명 (느린 사람 %d명)  간격 %dms  %d초  스레드 %d개\n",
        g_ip, g_port, g_clientCount, g_slowCount, g_intervalMs, g_seconds, g_threadCount);

    std::vector<std::unique_ptr<Worker>> workers;
    for (int i = 0; i < g_threadCount; ++i)
    {
        workers.push_back(std::make_unique<Worker>());
    }
    for (int i = 0; i < g_clientCount; ++i)
    {
        auto client = std::make_unique<Client>();
        client->accountNo = ce_FirstAccount + i;
        client->slow = i >= g_clientCount - g_slowCount;
        workers[i % g_threadCount]->clients.push_back(std::move(client));
    }

    std::vector<HANDLE> threads;
    for (auto& worker : workers)
    {
        threads.push_back(reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, WorkerThread, worker.get(), 0, nullptr)));
    }

    // 모두 로그인할 때까지 기다린다
    const ULONGLONG loginStart = GetTickCount64();
    while (g_loginCount < g_clientCount && g_error == 0 && GetTickCount64() - loginStart < 30000)
    {
        Sleep(10);
    }
    int ret = 0;
    if (g_loginCount < g_clientCount)
    {
        wprintf(L"로그인하지 못했습니다. (%d / %d명)\n", static_cast<int>(g_loginCount), g_clientCount);
        ret = 1;
    }
    else
    {
        wprintf(L"모두 로그인했습니다. 처음 %d초는 결과에 넣지 않습니다.\n\n", static_cast<int>(ce_WarmupMs / 1000));
        wprintf(L"    초   보냄/s     받음/s   응답 평균ms   응답 최대ms   끊김\n");

        InterlockedExchange(&g_state, STATE_RUN);
        Sleep(ce_WarmupMs);
        TakeMaxMs(workers);
        InterlockedExchange(&g_measure, 1);

        const Total begin = GetTotal(workers);
        const LONGLONG beginTime = Now();
        Total last = begin;
        LONGLONG lastTime = beginTime;
        double maxMs = 0;
        for (int second = 1; second <= g_seconds; ++second)
        {
            Sleep(1000);
            const Total total = GetTotal(workers);
            const LONGLONG time = Now();
            const double elapsed = static_cast<double>(time - lastTime) / g_qpcFreq;
            const LONG64 num = total.latencyNum - last.latencyNum;
            const double secondMax = TakeMaxMs(workers);
            maxMs = std::max(maxMs, secondMax);
            wprintf(L"%6d %8.0f %10.0f %13.2f %13.2f %6d\n", second, (total.send - last.send) / elapsed, (total.recv - last.recv) / elapsed,
                num > 0 ? (total.latencySum - last.latencySum) / 1000.0 / num : 0.0, secondMax, static_cast<int>(g_closedCount + g_slowClosedCount));
            last = total;
            lastTime = time;
        }
        const double seconds = static_cast<double>(lastTime - beginTime) / g_qpcFreq;
        InterlockedExchange(&g_measure, 0);

        // 보내기를 멈추고, 가는 중인 채팅이 모두 도착하기를 기다린다
        InterlockedExchange(&g_state, STATE_DRAIN);
        Sleep(100);
        const int reader = g_clientCount - g_slowCount;
        LONG64 lastRecv = -1;
        ULONGLONG lastChange = GetTickCount64();
        while (GetTickCount64() - lastChange < ce_DrainMs)
        {
            const Total total = GetTotal(workers);
            if (total.recv >= total.send * reader)
            {
                break;
            }
            if (total.recv != lastRecv)
            {
                lastRecv = total.recv;
                lastChange = GetTickCount64();
            }
            Sleep(10);
        }
        const Total end = GetTotal(workers);
        const LONG64 expected = end.send * reader;
        const LONG64 num = last.latencyNum - begin.latencyNum;

        wprintf(L"\n===== 결과 (%.0f초) =====\n", seconds);
        wprintf(L"인원 %d명, 간격 %dms\n", g_clientCount, g_intervalMs);
        wprintf(L"보냄        : 초당 %.0f개\n", (last.send - begin.send) / seconds);
        wprintf(L"받음        : 초당 %.0f개\n", (last.recv - begin.recv) / seconds);
        wprintf(L"응답 시간   : 평균 %.2fms, 절반이 %.1fms 이하, 99%%가 %.1fms 이하, 최대 %.2fms\n",
            num > 0 ? (last.latencySum - begin.latencySum) / 1000.0 / num : 0.0, GetPercentile(workers, num, 50), GetPercentile(workers, num, 99), maxMs);
        wprintf(L"서버가 끊음 : %d명", static_cast<int>(g_closedCount));
        if (g_slowCount > 0)
        {
            wprintf(L", 느린 사람 %d명 중 %d명", g_slowCount, static_cast<int>(g_slowClosedCount));
        }
        wprintf(L"\n도착        : %lld개 중 %lld개 (빠짐 %lld개)%ls\n", expected, end.recv, expected - end.recv,
            g_closedCount + g_slowClosedCount > 0 ? L"\n              끊긴 사람이 받지 못한 채팅과, 끊기기 직전에 보낸 채팅은 빠진다" : L"");
        ret = (g_closedCount == 0 && (expected == end.recv || g_slowClosedCount > 0)) ? 0 : 1;
    }

    InterlockedExchange(&g_state, STATE_END);
    WaitForMultipleObjects(static_cast<DWORD>(threads.size()), threads.data(), TRUE, INFINITE);
    for (HANDLE thread : threads)
    {
        CloseHandle(thread);
    }
    timeEndPeriod(1);
    WSACleanup();
    return ret;
}
