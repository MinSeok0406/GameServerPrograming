#define _CRT_SECURE_NO_WARNINGS
#include <iostream>
#include <process.h>
#include <Windows.h>
#include <chrono>
#include <string>
#include <set>
using namespace std;
using ll = long long;

#pragma comment(lib, "Winmm.lib")

class Widget
{
public:
    Widget() { cout << "Widget" << "\n"; }
    ~Widget() { cout << "~Widget" << "\n"; }

    void Test()
    {
        a = 5;
        cout << "Test" << "\n";
    }

private:
    int a;
};

int wmain()
{
    timeBeginPeriod(1);

    void* mem = ::operator new(sizeof(Widget));
    Widget* w = new (mem) Widget;
    
    w->Test();

    w->~Widget();
    ::operator delete(w);

    return 0;
}