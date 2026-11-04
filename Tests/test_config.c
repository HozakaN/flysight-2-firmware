// tests/test_config.c
// The reading of config.txt, and the settings an application gives in APP mode.
#include <stdio.h>
#include <string.h>
#include <stdint.h>

// FlySight/state.h needs the BLE stack: config.c only asks it for the device ID
#define STATE_H_
typedef struct {
    uint32_t device_id[3];
    char     config_filename[13];
} FS_State_Data_t;

static FS_State_Data_t state = { { 0x00112233, 0x44556677, 0x8899aabb }, "" };

const FS_State_Data_t *FS_State_Get(void)
{
    return &state;
}

#include "../FlySight/config.c"

void test_files_reset(void);
void test_files_set(const char *name, const char *text);
const char *test_files_get(const char *name);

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

#define ASSERT_STR(expected, actual) \
    if (strcmp((expected), (actual))) { \
        printf("✗ FAIL line %d: Expected \"%s\", got \"%s\"\n", __LINE__, (expected), (actual)); \
        exit(1); \
    }

static FS_Config_Data_t defaults(void)
{
    FS_Config_Init();
    return *FS_Config_Get();
}

// The file FS_Config_Write creates, as the parser read it before APP mode
void test_the_default_file()
{
    test_files_reset();
    ASSERT_EQ(FS_CONFIG_OK, FS_Config_Write("/config.txt"));
    FS_Config_Init();
    ASSERT_EQ(FS_CONFIG_OK, FS_Config_Read("/config.txt"));
    const FS_Config_Data_t *c = FS_Config_Get();

    ASSERT_EQ(FS_CONFIG_MODEL_AIRBORNE_2G, c->model);
    ASSERT_EQ(200, c->rate);
    ASSERT_EQ(2, c->volume);
    ASSERT_EQ(2, c->sp_volume);
    ASSERT_EQ(1, c->num_speech);
    ASSERT_EQ(1, c->num_alarms);
    ASSERT_EQ(1, c->num_windows);
    ASSERT_EQ(510442700, c->lat);
    ASSERT_EQ(-1140620190, c->lon);
    ASSERT_EQ(FS_CONFIG_MAX_AL_LINES, c->num_al_lines);
    ASSERT_EQ(0, c->al_lines[0].mode);
    ASSERT_EQ(13, c->al_lines[3].mode);
}

void test_a_missing_file_changes_nothing()
{
    FS_Config_Data_t expected = defaults();

    test_files_reset();
    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_Read("/config.txt"));
    ASSERT_EQ(0, memcmp(&expected, FS_Config_Get(), sizeof(expected)));
}

void test_values_comments_and_ranges()
{
    test_files_reset();
    test_files_set("/config.txt",
        "; FlySight\n"
        "Rate:   100 ; ms\n"
        "Model:9\n"            // out of range: the default stays
        "Volume: 8\n"
        "Unknown: 3\n"
        "Min_Rate: 200\n"
        "\n");
    FS_Config_Init();
    FS_Config_Read("/config.txt");

    ASSERT_EQ(100, FS_Config_Get()->rate);
    ASSERT_EQ(FS_CONFIG_MODEL_AIRBORNE_2G, FS_Config_Get()->model);
    ASSERT_EQ(0, FS_Config_Get()->volume);
    ASSERT_EQ(2 * FS_CONFIG_RATE_ONE_HZ, FS_Config_Get()->min_rate);
}

void test_lists_of_a_file()
{
    test_files_reset();
    test_files_set("/config.txt",
        "Alarm_Elev: 1000\nAlarm_Type: 2\nAlarm_File: TOOLONGNAME\n"
        "Alarm_Elev: 600\nAlarm_Type: 1\n"
        "Win_Top: 1500\nWin_Bottom: 1200\n"
        "Sp_Mode: 4\nSp_Units: 0\nSp_Dec: 2\n"
        "AL_Line: 3\nAL_Units: 1\nAL_Dec: 0\n"
        "AL_ID: ABCDEF\n"
        "Init_File: START\n");
    FS_Config_Init();
    FS_Config_Read("/config.txt");
    const FS_Config_Data_t *c = FS_Config_Get();

    ASSERT_EQ(2, c->num_alarms);
    ASSERT_EQ(1000000, c->alarms[0].elev);
    ASSERT_EQ(2, c->alarms[0].type);
    ASSERT_STR("TOOLONGN", c->alarms[0].filename);
    ASSERT_EQ(600000, c->alarms[1].elev);
    ASSERT_EQ(1, c->alarms[1].type);
    ASSERT_STR("", c->alarms[1].filename);
    ASSERT_EQ(1, c->num_windows);
    ASSERT_EQ(1500000, c->windows[0].top);
    ASSERT_EQ(1200000, c->windows[0].bottom);
    ASSERT_EQ(1, c->num_speech);
    ASSERT_EQ(4, c->speech[0].mode);
    ASSERT_EQ(0, c->speech[0].units);
    ASSERT_EQ(2, c->speech[0].decimals);
    ASSERT_EQ(1, c->num_al_lines);
    ASSERT_EQ(3, c->al_lines[0].mode);
    ASSERT_EQ(0, memcmp("ABCDEF", c->al_id, 6));
    ASSERT_STR("START", c->init_filename);
}

// The selected file replaces a list of config.txt only when it gives one
void test_a_second_file_replaces_the_lists_it_gives()
{
    test_files_reset();
    test_files_set("/config.txt", "Alarm_Elev: 1000\nAlarm_Elev: 600\nWin_Top: 1500\nWin_Bottom: 1200\n");
    test_files_set("SELECTED.TXT", "Alarm_Elev: 300\nRate: 50\n");
    FS_Config_Init();
    FS_Config_Read("/config.txt");
    FS_Config_Read("SELECTED.TXT");

    ASSERT_EQ(1, FS_Config_Get()->num_alarms);
    ASSERT_EQ(300000, FS_Config_Get()->alarms[0].elev);
    ASSERT_EQ(1, FS_Config_Get()->num_windows);
    ASSERT_EQ(50, FS_Config_Get()->rate);
}

// An attribute before any item of its list wrote before the start of the array
void test_an_attribute_without_its_item_is_ignored()
{
    test_files_reset();
    test_files_set("/config.txt", "Alarm_Type: 3\nAlarm_File: X\nWin_Bottom: 9\nSp_Units: 1\nAL_Dec: 2\n");
    FS_Config_Data_t expected = defaults();
    FS_Config_Read("/config.txt");

    ASSERT_EQ(0, memcmp(&expected, FS_Config_Get(), sizeof(expected)));
}

// A list keeps what it held past its count: comparisons of whole configurations start from nothing
static void clear_configurations(void)
{
    memset(&config, 0, sizeof(config));
    memset(&appConfig, 0, sizeof(appConfig));
}

// The line of the configuration of the application that sets [name], or NULL
static const char *param_line(const char *name)
{
    static char line[FS_CONFIG_LINE_MAX_LEN + 1];
    uint16_t index;

    for (index = 0; FS_Config_GetParam(index, line, sizeof(line)); ++index) {
        if (FS_Config_ParamIs(line, name)) return line;
    }
    return NULL;
}

// What the files say does not count in APP mode: the application starts from the firmware
void test_an_application_starts_from_the_firmware()
{
    clear_configurations();
    FS_Config_Data_t expected = defaults();

    test_files_reset();
    test_files_set("/config.txt", "Rate: 50\nAlarm_Elev: 1000\nSp_Mode: 1\nAL_ID: ABCDEF\n");
    FS_Config_Read("/config.txt");
    FS_Config_BeginParams();
    FS_Config_ApplyParams();

    ASSERT_EQ(0, memcmp(&expected, FS_Config_Get(), sizeof(expected)));
}

void test_a_setting_of_an_application()
{
    FS_Config_Init();
    FS_Config_BeginParams();

    ASSERT_EQ(FS_CONFIG_OK, FS_Config_SetParam("Rate: 100"));
    ASSERT_EQ(FS_CONFIG_OK, FS_Config_SetParam("Enable_Logging: 0"));
    ASSERT_EQ(FS_CONFIG_OK, FS_Config_SetParam("Lon -1800000000"));
    ASSERT_EQ(FS_CONFIG_OK, FS_Config_SetParam("Volume: 8 ; loudest"));
    // Applied at arming only
    ASSERT_EQ(200, FS_Config_Get()->rate);

    FS_Config_ApplyParams();
    ASSERT_EQ(100, FS_Config_Get()->rate);
    ASSERT_EQ(0, FS_Config_Get()->enable_logging);
    ASSERT_EQ(-1800000000, FS_Config_Get()->lon);
    ASSERT_EQ(0, FS_Config_Get()->volume);
}

// A setting given while armed waits for the next arming
void test_a_setting_given_armed_waits_for_the_next_arming()
{
    FS_Config_Init();
    FS_Config_BeginParams();
    FS_Config_SetParam("Rate 100");
    FS_Config_ApplyParams();

    ASSERT_EQ(FS_CONFIG_OK, FS_Config_SetParam("Rate 50"));
    ASSERT_EQ(100, FS_Config_Get()->rate);
    ASSERT_STR("Rate 50", param_line("Rate"));

    FS_Config_ApplyParams();
    ASSERT_EQ(50, FS_Config_Get()->rate);
}

void test_a_setting_that_is_refused_changes_nothing()
{
    clear_configurations();
    FS_Config_Data_t expected = defaults();
    FS_Config_BeginParams();

    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_SetParam("Rate: 20"));      // below 40
    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_SetParam("Rate: 100x"));    // not a number
    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_SetParam("Rate: -"));
    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_SetParam("Rate:"));
    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_SetParam("rate: 100"));     // names are case sensitive
    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_SetParam("Unknown: 1"));
    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_SetParam(""));
    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_SetParam("; Rate: 100"));
    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_SetParam("Alarm_Type: 1"));  // no alarm of its own yet
    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_SetParam("Alarm_Elev: x"));
    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_SetParam("Device_ID: 000000000000000000000000"));

    char long_line[FS_CONFIG_LINE_MAX_LEN + 2];
    memset(long_line, ' ', sizeof(long_line) - 1);
    memcpy(long_line, "Rate: 100", 9);
    long_line[sizeof(long_line) - 1] = '\0';
    ASSERT_EQ(FS_CONFIG_ERR, FS_Config_SetParam(long_line));

    FS_Config_ApplyParams();
    ASSERT_EQ(0, memcmp(&expected, FS_Config_Get(), sizeof(expected)));
}

void test_lists_of_an_application()
{
    FS_Config_BeginParams();

    ASSERT_EQ(FS_CONFIG_OK, FS_Config_SetParam("Alarm_Elev 3000"));
    ASSERT_EQ(FS_CONFIG_OK, FS_Config_SetParam("Alarm_Type 2"));
    ASSERT_EQ(FS_CONFIG_OK, FS_Config_SetParam("Alarm_File BEEPBEEP1"));
    ASSERT_EQ(FS_CONFIG_OK, FS_Config_SetParam("Alarm_Elev 2000"));
    ASSERT_EQ(FS_CONFIG_OK, FS_Config_SetParam("Win_Top 1500"));
    FS_Config_ApplyParams();

    const FS_Config_Data_t *c = FS_Config_Get();
    ASSERT_EQ(2, c->num_alarms);
    ASSERT_EQ(3000000, c->alarms[0].elev);
    ASSERT_EQ(2, c->alarms[0].type);
    ASSERT_STR("BEEPBEEP", c->alarms[0].filename);
    ASSERT_EQ(2000000, c->alarms[1].elev);

    // After an arming, a list given again replaces the one given before; the others stay
    ASSERT_EQ(FS_CONFIG_OK, FS_Config_SetParam("Alarm_Elev 500"));
    FS_Config_ApplyParams();
    ASSERT_EQ(1, FS_Config_Get()->num_alarms);
    ASSERT_EQ(500000, FS_Config_Get()->alarms[0].elev);
    ASSERT_EQ(1, FS_Config_Get()->num_windows);

    // An application that starts again starts from the firmware again
    FS_Config_BeginParams();
    FS_Config_ApplyParams();
    ASSERT_EQ(0, FS_Config_Get()->num_alarms);
}

// A list the files filled stays when a file is read after them, as it always has
void test_a_full_list_of_the_files()
{
    test_files_reset();
    FS_Config_Write("/config.txt");     // four ActiveLook lines
    test_files_set("SELECTED.TXT", "AL_Line: 12\n");
    FS_Config_Init();
    FS_Config_Read("/config.txt");
    FS_Config_Read("SELECTED.TXT");
    ASSERT_EQ(FS_CONFIG_MAX_AL_LINES, FS_Config_Get()->num_al_lines);
    ASSERT_EQ(0, FS_Config_Get()->al_lines[0].mode);
}

void test_the_device_id_enables_navigation()
{
    FS_Config_BeginParams();
    ASSERT_EQ(FS_CONFIG_OK, FS_Config_SetParam("Device_ID 00112233445566778899aabb"));
    FS_Config_ApplyParams();
    ASSERT_EQ(1, FS_Config_Get()->enable_nav);
    ASSERT_STR("Device_ID 00112233445566778899aabb", param_line("Device_ID"));
}

void test_what_an_application_changes_is_put_back()
{
    FS_Config_Data_t before = defaults();

    FS_Config_Save();
    FS_Config_BeginParams();
    FS_Config_SetParam("TZ_Offset: 3600");
    FS_Config_SetParam("Alarm_Elev: 1000");
    FS_Config_ApplyParams();
    ASSERT_EQ(3600, FS_Config_Get()->tz_offset);
    FS_Config_Restore();

    ASSERT_EQ(0, memcmp(&before, FS_Config_Get(), sizeof(before)));
}

// The lines of the initial configuration of the firmware
void test_the_lines_of_the_firmware_configuration()
{
    char line[FS_CONFIG_LINE_MAX_LEN + 1];
    uint16_t count = 0;

    FS_Config_BeginParams();
    ASSERT_EQ(1, FS_Config_GetParam(0, line, sizeof(line)));
    ASSERT_STR("Model 7", line);
    ASSERT_STR("Rate 200", param_line("Rate"));
    ASSERT_STR("Volume 6", param_line("Volume"));
    ASSERT_STR("Sp_Volume 8", param_line("Sp_Volume"));
    ASSERT_STR("Min_Rate 100", param_line("Min_Rate"));
    ASSERT_STR("Max_Rate 500", param_line("Max_Rate"));
    ASSERT_STR("Lon 0", param_line("Lon"));
    ASSERT_STR("AltW_Tau 10", param_line("AltW_Tau"));
    // No item in the lists, no text, navigation off
    ASSERT_EQ(1, param_line("Alarm_Elev") == NULL);
    ASSERT_EQ(1, param_line("Init_File") == NULL);
    ASSERT_EQ(1, param_line("AL_ID") == NULL);
    ASSERT_EQ(1, param_line("Device_ID") == NULL);

    while (FS_Config_GetParam(count, line, sizeof(line))) ++count;
    ASSERT_EQ(53, count);
}

// The lines given back as settings make the same configuration
void test_the_lines_give_the_configuration_back()
{
    static const char *const settings[] = {
        "Model 6", "Rate 100", "Mode 7", "Min -50", "Max 4000", "Limits 3", "Volume 3",
        "Mode_2 11", "Min_Val_2 -300", "Max_Val_2 700", "Min_Rate 33", "Max_Rate 777",
        "Flatline 1", "Sp_Rate 5", "Sp_Volume 1",
        "Sp_Mode 3", "Sp_Units 0", "Sp_Mode 4", "Sp_Dec 3",
        "V_Thresh 900", "H_Thresh 12", "Use_SAS 0", "TZ_Offset -3600", "Init_Mode 2", "Init_File CNTDWN",
        "Win_Above 300", "Win_Below 200", "DZ_Elev -40",
        "Alarm_Elev 1500", "Alarm_Type 1", "Alarm_File BEEP", "Alarm_Elev 900", "Alarm_Type 4",
        "Alt_Units 0", "Alt_Step 500", "Win_Top 3000", "Win_Bottom 2500",
        "Enable_Audio 0", "Enable_Logging 0", "Enable_Vbat 0", "Enable_Mic 0", "Enable_Imu 0",
        "Enable_Gnss 0", "Enable_Baro 0", "Enable_Hum 0", "Enable_Mag 0", "Ble_Tx_Power 7",
        "Enable_Raw 0", "Cold_Start 1", "Baro_ODR 5", "Hum_ODR 2", "Mag_ODR 3", "Accel_ODR 9",
        "Accel_FS 2", "Gyro_ODR 8", "Gyro_FS 1", "Device_ID 00112233445566778899aabb",
        "Lat 476000000", "Lon -1220000000", "Bearing 270", "End_Nav 50", "Max_Dist 900", "Min_Angle 45",
        "AL_ID A1B2C3", "AL_Mode 0", "AL_Rate 250", "AL_Line 5", "AL_Units 1", "AL_Dec 0", "AL_Line 9",
    };
    static char lines[200][FS_CONFIG_LINE_MAX_LEN + 1];
    uint16_t count, i;

    FS_Config_BeginParams();
    for (i = 0; i < sizeof(settings) / sizeof(settings[0]); ++i) {
        if (FS_Config_SetParam(settings[i]) != FS_CONFIG_OK) {
            printf("✗ FAIL: refused \"%s\"\n", settings[i]);
            exit(1);
        }
    }
    FS_Config_ApplyParams();
    FS_Config_Data_t expected = *FS_Config_Get();

    for (count = 0; FS_Config_GetParam(count, lines[count], sizeof(lines[count])); ++count);

    FS_Config_BeginParams();
    for (i = 0; i < count; ++i) {
        if (FS_Config_SetParam(lines[i]) != FS_CONFIG_OK) {
            printf("✗ FAIL: refused its own line \"%s\"\n", lines[i]);
            exit(1);
        }
    }
    FS_Config_ApplyParams();

    ASSERT_EQ(0, memcmp(&expected, FS_Config_Get(), sizeof(expected)));
    ASSERT_STR("Min_Rate 33", param_line("Min_Rate"));
    ASSERT_STR("AL_ID A1B2C3", param_line("AL_ID"));
}

// Min_Rate and Max_Rate are kept in another unit: every value read back is the one given
void test_the_rates_read_back()
{
    char line[32], expected[32];
    int v;

    FS_Config_BeginParams();
    for (v = 0; v <= 2000; ++v) {
        snprintf(line, sizeof(line), "Min_Rate %d", v);
        FS_Config_SetParam(line);
        snprintf(expected, sizeof(expected), "Min_Rate %d", v);
        ASSERT_STR(expected, param_line("Min_Rate"));
    }
}

void test_the_names_of_the_settings()
{
    FS_Config_BeginParams();
    ASSERT_EQ(1, FS_Config_IsParam("Rate"));
    ASSERT_EQ(1, FS_Config_IsParam("Alarm_Elev"));    // a list, even empty
    ASSERT_EQ(1, FS_Config_IsParam("Init_File"));     // a text, even empty
    ASSERT_EQ(0, FS_Config_IsParam("Window"));        // given, never read: Win_Above and Win_Below
    ASSERT_EQ(0, FS_Config_IsParam("Rat"));
    ASSERT_EQ(0, FS_Config_IsParam("Unknown"));
    ASSERT_EQ(1, FS_Config_ParamIs("Rate 200", "Rate"));
    ASSERT_EQ(0, FS_Config_ParamIs("Rate 200", "Rat"));
    ASSERT_EQ(0, FS_Config_ParamIs("Min_Rate 100", "Rate"));
}

int main()
{
    TEST(the_default_file);
    TEST(a_missing_file_changes_nothing);
    TEST(values_comments_and_ranges);
    TEST(lists_of_a_file);
    TEST(a_second_file_replaces_the_lists_it_gives);
    TEST(an_attribute_without_its_item_is_ignored);
    TEST(an_application_starts_from_the_firmware);
    TEST(a_setting_of_an_application);
    TEST(a_setting_given_armed_waits_for_the_next_arming);
    TEST(a_setting_that_is_refused_changes_nothing);
    TEST(lists_of_an_application);
    TEST(a_full_list_of_the_files);
    TEST(the_device_id_enables_navigation);
    TEST(what_an_application_changes_is_put_back);
    TEST(the_lines_of_the_firmware_configuration);
    TEST(the_lines_give_the_configuration_back);
    TEST(the_rates_read_back);
    TEST(the_names_of_the_settings);

    printf("All tests passed! ✓\n");
    return 0;
}
