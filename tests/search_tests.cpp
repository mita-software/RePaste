#include "search.hpp"
#include <iostream>

int main() {
    using repaste::matches;
    if (!matches(L"Release build", L"RELEASE") ||
        !matches(L"Release build", L"b") ||
        !matches(L"Release build", L"") ||
        matches(L"Release build", L"debug") ||
        !matches(L"\u06a9\u0627\u0631\u0628\u0631\u06cc", L"\u0643\u0627\u0631\u0628\u0631\u064a") ||
        !matches(L"\u0645\u06cc\u200c\u0631\u0648\u062f", L"\u0645\u06cc\u0631\u0648\u062f")) {
        std::cerr << "Search regression\n";
        return 1;
    }
    return 0;
}
