// The standard library is hardened (WONDERWALL_HARDEN): reading past the end
// of a std::vector must stop the program, not return what lies next to it.
// Run by tests/expect_stop.cmake, which passes when this program does not
// get to the end.
#include <cstdio>
#include <vector>

int main()
{
    std::vector<int> values{1, 2, 3};
    volatile std::size_t past = values.size(); // not known to the optimizer
    const int value = values[past];
    std::printf("read past the end was not stopped (got %d)\n", value);
    return 0;
}
