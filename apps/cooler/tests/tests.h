/* Shared by the cooler test files: each exports a NULL-terminated table. */
#ifndef COOLER_TESTS_H
#define COOLER_TESTS_H

typedef struct {
    const char *name;
    void      (*fn)(void);
} test_case_t;

extern const test_case_t tests_sevcon[];
extern const test_case_t tests_cfg[];
extern const test_case_t tests_cooler[];
extern const test_case_t tests_canrate[];
extern const test_case_t tests_alarm[];
extern const test_case_t tests_cmd[];
extern const test_case_t tests_link[];

#endif /* COOLER_TESTS_H */
