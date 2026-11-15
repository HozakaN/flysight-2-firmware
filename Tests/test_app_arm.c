// tests/test_app_arm.c
// The id an application gives when it arms APP mode, and the history of the arms.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "../FlySight/app_arm_history.c"

// Simple test framework
#define TEST(name) \
    printf("Testing: %s\n", #name); \
    test_##name(); \
    printf("✓ %s passed\n\n", #name);

#define ASSERT_EQ(expected, actual) \
    if ((expected) != (actual)) { \
        printf("✗ FAIL line %d: Expected %d, got %d\n", __LINE__, (int)(expected), (int)(actual)); \
        exit(1); \
    }

#define ASSERT_ID(expected, entry) \
    if (strlen(expected) != (entry)->id_len || memcmp((expected), (entry)->id, (entry)->id_len)) { \
        printf("✗ FAIL line %d: Expected \"%s\", got \"%.*s\"\n", __LINE__, (expected), \
               (int)(entry)->id_len, (entry)->id); \
        exit(1); \
    }

static uint16_t arm(const char *id)
{
    return FS_AppArmHistory_Arm(id, (uint8_t) strlen(id));
}

static int valid(const char *id)
{
    return FS_AppArmHistory_IsValidId((const uint8_t *) id, (uint8_t) strlen(id));
}

void test_an_id_is_printable_ascii_of_19_bytes_at_most()
{
    ASSERT_EQ(1, valid(""));                          // DS_CMD_APP_ARM without a payload
    ASSERT_EQ(1, valid("phone"));
    ASSERT_EQ(1, valid("quest 3 #12 ~ok"));           // space and punctuation are printable
    ASSERT_EQ(1, valid("1234567890123456789"));       // 19 bytes: a write of 20
    ASSERT_EQ(0, valid("12345678901234567890"));      // 20 bytes
    ASSERT_EQ(0, valid("phone\n"));
    ASSERT_EQ(0, valid("phone\x7f"));
    ASSERT_EQ(0, valid("t\xc3\xa9l\xc3\xa9phone"));   // UTF-8

    // A terminator is not part of an id
    ASSERT_EQ(0, FS_AppArmHistory_IsValidId((const uint8_t *) "ab\0c", 4));
}

void test_an_empty_history()
{
    uint8_t buffer[FS_APP_ARM_HISTORY_MAX_BYTES];

    FS_AppArmHistory_Clear();
    ASSERT_EQ(0, FS_AppArmHistory_Count());
    ASSERT_EQ(1, FS_AppArmHistory_Get(0) == NULL);
    ASSERT_EQ(0, FS_AppArmHistory_Encode(buffer, sizeof(buffer)));

    // Ending when nothing runs records nothing
    FS_AppArmHistory_End(FS_APP_ARM_STATE_DISARMED);
    ASSERT_EQ(0, FS_AppArmHistory_Count());
}

void test_an_arm_runs_until_it_ends()
{
    FS_AppArmHistory_Clear();
    ASSERT_EQ(1, arm("phone"));
    ASSERT_EQ(1, FS_AppArmHistory_Count());
    ASSERT_EQ(1, FS_AppArmHistory_Get(0)->number);
    ASSERT_EQ(FS_APP_ARM_STATE_ARMED, FS_AppArmHistory_Get(0)->state);
    ASSERT_ID("phone", FS_AppArmHistory_Get(0));

    FS_AppArmHistory_End(FS_APP_ARM_STATE_DISARMED);
    ASSERT_EQ(FS_APP_ARM_STATE_DISARMED, FS_AppArmHistory_Get(0)->state);

    // An arm that has ended keeps how it ended
    FS_AppArmHistory_End(FS_APP_ARM_STATE_BUTTON);
    ASSERT_EQ(FS_APP_ARM_STATE_DISARMED, FS_AppArmHistory_Get(0)->state);
}

void test_the_newest_arm_comes_first()
{
    FS_AppArmHistory_Clear();
    arm("phone");
    FS_AppArmHistory_End(FS_APP_ARM_STATE_DISARMED);
    arm("");
    FS_AppArmHistory_End(FS_APP_ARM_STATE_BUTTON);
    arm("quest");

    ASSERT_EQ(3, FS_AppArmHistory_Count());
    ASSERT_EQ(3, FS_AppArmHistory_Get(0)->number);
    ASSERT_EQ(FS_APP_ARM_STATE_ARMED, FS_AppArmHistory_Get(0)->state);
    ASSERT_ID("quest", FS_AppArmHistory_Get(0));
    ASSERT_EQ(2, FS_AppArmHistory_Get(1)->number);
    ASSERT_EQ(FS_APP_ARM_STATE_BUTTON, FS_AppArmHistory_Get(1)->state);
    ASSERT_ID("", FS_AppArmHistory_Get(1));
    ASSERT_EQ(1, FS_AppArmHistory_Get(2)->number);
    ASSERT_EQ(FS_APP_ARM_STATE_DISARMED, FS_AppArmHistory_Get(2)->state);
    ASSERT_EQ(1, FS_AppArmHistory_Get(3) == NULL);
}

void test_a_full_history_forgets_the_oldest_arm()
{
    char id[8];
    int i;

    FS_AppArmHistory_Clear();
    for (i = 1; i <= FS_APP_ARM_HISTORY_LEN + 3; ++i) {
        snprintf(id, sizeof(id), "app%d", i);
        ASSERT_EQ(i, arm(id));
        FS_AppArmHistory_End(FS_APP_ARM_STATE_DISARMED);
    }

    ASSERT_EQ(FS_APP_ARM_HISTORY_LEN, FS_AppArmHistory_Count());
    ASSERT_EQ(FS_APP_ARM_HISTORY_LEN + 3, FS_AppArmHistory_Get(0)->number);
    ASSERT_ID("app11", FS_AppArmHistory_Get(0));
    ASSERT_EQ(4, FS_AppArmHistory_Get(FS_APP_ARM_HISTORY_LEN - 1)->number);
    ASSERT_ID("app4", FS_AppArmHistory_Get(FS_APP_ARM_HISTORY_LEN - 1));
    ASSERT_EQ(1, FS_AppArmHistory_Get(FS_APP_ARM_HISTORY_LEN) == NULL);
}

// The same bytes as Scripts/cli/test_app_mode.py decodes: both sides agree on the wire
void test_the_history_on_the_wire()
{
    static const uint8_t expected[] = {
        0x03, 0x00, 0x01, 0x05, 'q', 'u', 'e', 's', 't',
        0x02, 0x00, 0x03, 0x00,
        0x01, 0x00, 0x02, 0x05, 'p', 'h', 'o', 'n', 'e'
    };
    uint8_t buffer[FS_APP_ARM_HISTORY_MAX_BYTES];
    uint16_t len;

    FS_AppArmHistory_Clear();
    arm("phone");
    FS_AppArmHistory_End(FS_APP_ARM_STATE_DISARMED);
    arm("");
    FS_AppArmHistory_End(FS_APP_ARM_STATE_BUTTON);
    arm("quest");

    len = FS_AppArmHistory_Encode(buffer, sizeof(buffer));
    ASSERT_EQ(sizeof(expected), len);
    ASSERT_EQ(0, memcmp(expected, buffer, len));

    // Never half an arm
    ASSERT_EQ(9, FS_AppArmHistory_Encode(buffer, 12));
    ASSERT_EQ(13, FS_AppArmHistory_Encode(buffer, 13));
}

void test_a_full_history_of_the_longest_ids_fits()
{
    uint8_t buffer[FS_APP_ARM_HISTORY_MAX_BYTES];
    int i;

    FS_AppArmHistory_Clear();
    for (i = 0; i < FS_APP_ARM_HISTORY_LEN + 1; ++i) {
        arm("1234567890123456789");
        FS_AppArmHistory_End(FS_APP_ARM_STATE_DISARMED);
    }
    ASSERT_EQ(FS_APP_ARM_HISTORY_MAX_BYTES, FS_AppArmHistory_Encode(buffer, sizeof(buffer)));
    ASSERT_EQ(0x09, buffer[0]);         // number 9, little endian
    ASSERT_EQ(0x00, buffer[1]);
    ASSERT_EQ(19, buffer[3]);
}

void test_the_number_is_little_endian()
{
    uint8_t buffer[FS_APP_ARM_HISTORY_MAX_BYTES];
    int i;

    FS_AppArmHistory_Clear();
    for (i = 0; i < 0x1234; ++i) {
        arm("");
        FS_AppArmHistory_End(FS_APP_ARM_STATE_DISARMED);
    }
    FS_AppArmHistory_Encode(buffer, sizeof(buffer));
    ASSERT_EQ(0x34, buffer[0]);
    ASSERT_EQ(0x12, buffer[1]);
}

int main()
{
    TEST(an_id_is_printable_ascii_of_19_bytes_at_most);
    TEST(an_empty_history);
    TEST(an_arm_runs_until_it_ends);
    TEST(the_newest_arm_comes_first);
    TEST(a_full_history_forgets_the_oldest_arm);
    TEST(the_history_on_the_wire);
    TEST(a_full_history_of_the_longest_ids_fits);
    TEST(the_number_is_little_endian);

    printf("All tests passed! ✓\n");
    return 0;
}
