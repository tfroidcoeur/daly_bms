#include <string.h>

#include "esp32kit/check.h"
#include "sevcon_tpdo.h"
#include "tests.h"

static can_frame_t frame(uint32_t id, uint8_t len, const uint8_t *bytes)
{
    can_frame_t f;
    memset(&f, 0, sizeof f);
    f.id = id;
    f.len = len;
    memcpy(f.data, bytes, len);
    return f;
}

static const sevcon_tpdo_cfg_t CFG = { 0x281, 0, 2 };

static void test_decode_basic(void)
{
    const uint8_t b[] = { 0x2A, 0x00, 0x1E };
    can_frame_t f = frame(0x281, 3, b);
    sevcon_sample_t s;
    memset(&s, 0x55, sizeof s);
    CHECK(sevcon_tpdo_decode(&f, &CFG, &s));
    CHECK_EQ(s.motor_c, 42);
    CHECK(s.has_heatsink);
    CHECK_EQ(s.heatsink_c, 30);
}

static void test_decode_values(void)
{
    sevcon_sample_t s;
    const uint8_t neg[] = { 0xCE, 0xFF, 0x00 };      /* -50 */
    const uint8_t top[] = { 0xFA, 0x00, 0x00 };      /* 250 */
    const uint8_t big[] = { 0x00, 0x01, 0x00 };      /* 256: high byte is byte 1 */
    can_frame_t f = frame(0x281, 3, neg);
    CHECK(sevcon_tpdo_decode(&f, &CFG, &s));
    CHECK_EQ(s.motor_c, -50);
    f = frame(0x281, 3, top);
    CHECK(sevcon_tpdo_decode(&f, &CFG, &s));
    CHECK_EQ(s.motor_c, 250);
    f = frame(0x281, 3, big);
    CHECK(sevcon_tpdo_decode(&f, &CFG, &s));
    CHECK_EQ(s.motor_c, 256);
}

static void test_decode_heatsink_negative(void)
{
    const uint8_t b[] = { 0x10, 0x00, 0xF6 };        /* heatsink -10 */
    can_frame_t f = frame(0x281, 3, b);
    sevcon_sample_t s;
    CHECK(sevcon_tpdo_decode(&f, &CFG, &s));
    CHECK_EQ(s.motor_c, 16);
    CHECK(s.has_heatsink);
    CHECK_EQ(s.heatsink_c, -10);
}

static void test_decode_rejects(void)
{
    const uint8_t b[] = { 0x2A, 0x00, 0x1E, 0, 0, 0, 0, 0 };
    sevcon_sample_t s;
    can_frame_t f = frame(0x282, 8, b);              /* wrong id */
    CHECK(!sevcon_tpdo_decode(&f, &CFG, &s));
    f = frame(0x281, 8, b);
    f.ext = true;                                    /* extended */
    CHECK(!sevcon_tpdo_decode(&f, &CFG, &s));
    f = frame(0x281, 0, b);                          /* empty (len 0) */
    CHECK(!sevcon_tpdo_decode(&f, &CFG, &s));
    f = frame(0x281, 1, b);                          /* half the int16 */
    CHECK(!sevcon_tpdo_decode(&f, &CFG, &s));
    f = frame(0x281, 2, b);                          /* heatsink configured but missing */
    CHECK(!sevcon_tpdo_decode(&f, &CFG, &s));
    f = frame(0x281, 3, b);
    CHECK(sevcon_tpdo_decode(&f, &CFG, &s));
}

static void test_decode_heatsink_absent(void)
{
    const uint8_t b[] = { 0x2A, 0x00 };
    const sevcon_tpdo_cfg_t cfg = { 0x281, 0, -1 };
    can_frame_t f = frame(0x281, 2, b);
    sevcon_sample_t s;
    memset(&s, 0x55, sizeof s);
    CHECK(sevcon_tpdo_decode(&f, &cfg, &s));
    CHECK_EQ(s.motor_c, 42);
    CHECK(!s.has_heatsink);
    CHECK_EQ(s.heatsink_c, 0);
}

static void test_decode_offsets(void)
{
    /* temp at bytes 3..4, heatsink at byte 7 */
    const uint8_t b[] = { 0, 0, 0, 0x37, 0x00, 0, 0, 0x05 };
    const sevcon_tpdo_cfg_t cfg = { 0x316, 3, 7 };
    can_frame_t f = frame(0x316, 8, b);
    sevcon_sample_t s;
    CHECK(sevcon_tpdo_decode(&f, &cfg, &s));
    CHECK_EQ(s.motor_c, 55);
    CHECK(s.has_heatsink);
    CHECK_EQ(s.heatsink_c, 5);
    f = frame(0x316, 7, b);                          /* heatsink byte not there */
    CHECK(!sevcon_tpdo_decode(&f, &cfg, &s));
    f = frame(0x281, 8, b);                          /* configured id is 0x316 */
    CHECK(!sevcon_tpdo_decode(&f, &cfg, &s));

    /* temp as the last two bytes, no heatsink */
    const sevcon_tpdo_cfg_t last = { 0x281, 6, -1 };
    const uint8_t c[] = { 0, 0, 0, 0, 0, 0, 0xCE, 0xFF };
    f = frame(0x281, 8, c);
    CHECK(sevcon_tpdo_decode(&f, &last, &s));
    CHECK_EQ(s.motor_c, -50);
    f = frame(0x281, 7, c);
    CHECK(!sevcon_tpdo_decode(&f, &last, &s));
}

static void test_decode_extended_id_not_confused(void)
{
    /* An extended frame with the same numeric id is a different frame. */
    const uint8_t b[] = { 0x2A, 0x00, 0x00 };
    can_frame_t f = frame(0x281, 3, b);
    sevcon_sample_t s;
    f.ext = true;
    CHECK(!sevcon_tpdo_decode(&f, &CFG, &s));
}

const test_case_t tests_sevcon[] = {
    { "decode basic",            test_decode_basic },
    { "decode values",           test_decode_values },
    { "decode negative heatsink", test_decode_heatsink_negative },
    { "decode rejects",          test_decode_rejects },
    { "decode heatsink absent",  test_decode_heatsink_absent },
    { "decode offset variants",  test_decode_offsets },
    { "decode ext id",           test_decode_extended_id_not_confused },
    { NULL, NULL }
};
