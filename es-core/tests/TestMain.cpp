//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  TestMain.cpp
//
//  Runs the test cases registered with TEST_CASE and returns a non-zero exit code if any
//  expectation failed, which makes ctest fail the build.
//

#include "TestHarness.h"

#include <cstdio>
#include <cstdlib>

namespace TestHarness
{
    namespace
    {
        std::size_t sFailureCount {0};
    }

    std::vector<TestCase>& testCases()
    {
        static std::vector<TestCase> cases;
        return cases;
    }

    void recordFailure(const char* file, int line, const std::string& expression)
    {
        ++sFailureCount;
        std::printf("    FAILED: %s:%i: %s\n", file, line, expression.c_str());
    }

    std::size_t failureCount()
    {
        return sFailureCount;
    }

} // namespace TestHarness

int main()
{
    std::size_t failedCases {0};
    std::size_t executedCases {0};
    const char* filter {std::getenv("ES_DE_TEST_CASE")};

    for (const TestHarness::TestCase& testCase : TestHarness::testCases()) {
        if (filter && testCase.name != filter)
            continue;
        ++executedCases;
        const std::size_t failuresBefore {TestHarness::failureCount()};
        testCase.function();
        if (TestHarness::failureCount() == failuresBefore) {
            std::printf("-- PASS: %s\n", testCase.name.c_str());
        }
        else {
            std::printf("-- FAIL: %s\n", testCase.name.c_str());
            ++failedCases;
        }
        // Flush after every case so a crash still shows the case that crashed.
        std::fflush(stdout);
    }

    std::printf("-- %zu test case(s), %zu failed\n", executedCases, failedCases);

    return failedCases == 0 && executedCases != 0 ? 0 : 1;
}
