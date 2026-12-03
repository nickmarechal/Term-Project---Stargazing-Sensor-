#ifndef SUITES_H
#define SUITES_H

/* One entry point per test file. test_main.c calls them in order. */
void test_crc32(void);
void test_record(void);
void test_log(void);
void test_store(void);
void test_dsq(void);
void test_convert(void);
void test_verdict(void);
void test_ephemeris(void);
void test_features(void);
void test_scenes(void);
void test_analyze(void);
void test_statemachine(void);
void test_tail(void);
void test_hub(void);
void test_classify(void);
void test_status(void);
void test_policy(void);

#endif
