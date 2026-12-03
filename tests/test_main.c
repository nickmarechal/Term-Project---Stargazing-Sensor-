#include "check.h"
#include "suites.h"

#include <stdio.h>

int check_count;
int check_failures;

int main(void)
{
    test_crc32();
    test_record();
    test_log();
    test_store();
    test_dsq();
    test_convert();
    test_verdict();
    test_ephemeris();
    test_features();
    test_scenes();
    test_analyze();
    test_statemachine();
    test_tail();
    test_hub();
    test_classify();
    test_status();
    test_policy();

    printf("%d checks, %d failed\n", check_count, check_failures);
    return check_failures == 0 ? 0 : 1;
}
