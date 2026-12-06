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

    void addFilter() const;

private:
    int divisor;
};

int wmain()
{
    timeBeginPeriod(1);

    

    return 0;
}

void Widget::addFilter() const
{
    auto divisorCopy = divisor;

    filters.emplace_back(
        [divisorCopy](int value) { return value % divisorCopy == 0; }
    );
}
