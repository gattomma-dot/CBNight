#include "test_util.hpp"

int g_failures = 0;
int g_checks = 0;

void CheckImpl(bool ok, const char* expr, const char* file, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL %s:%d  %s\n", file, line, expr);
    }
}

void RunHsvTests();
void RunReassemblerTests();
void RunConfigTests();
void RunValorantTests();
void RunDetectorTests();
void RunMakcuProtoTests();
void RunEngineTests();
void RunAbcurvesTests();
void RunFadeTests();
void RunAssistTests();
void RunStreamTests();
void RunAimTrailTests();
void RunLockPolicyTests();

int main() {
    RunHsvTests();
    RunReassemblerTests();
    RunConfigTests();
    RunValorantTests();
    RunDetectorTests();
    RunMakcuProtoTests();
    RunEngineTests();
    RunAbcurvesTests();
    RunFadeTests();
    RunAssistTests();
    RunStreamTests();
    RunAimTrailTests();
    RunLockPolicyTests();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { std::printf("TESTS FAILED\n"); return 1; }
    std::printf("ALL TESTS PASSED\n");
    return 0;
}
