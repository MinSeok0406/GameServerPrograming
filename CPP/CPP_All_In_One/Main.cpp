#define _CRT_SECURE_NO_WARNINGS
#include <iostream>
#include <process.h>
#include <Windows.h>
#include <chrono>
#include <string>
#include <vector>
#include <functional>
#include <set>
using namespace std;
using ll = long long;

#pragma comment(lib, "Winmm.lib")

using FilterContainer = vector<function<bool(int)>>;

FilterContainer filters;

class Widget
{
public:

    void Test() { cout << "Test" << "\n"; }
    void Test2() { cout << "Test2" << "\n"; }

private:
    int divisor;
};

int wmain()
{
    timeBeginPeriod(1);

    auto pw = std::make_unique<Widget>();

    auto func = [pwr = std::move(pw)]
        {
            pwr->Test();
        };

    func();

    return 0;
}
