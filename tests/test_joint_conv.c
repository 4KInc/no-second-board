/* Host unit tests for the joint's chip arithmetic (no hardware). */
#include "joint_conv.h"

#include <stdio.h>
#include <stdlib.h>

static int fails;
#define EXPECT_EQ(a, b)                                                                          \
    do {                                                                                         \
        long long _a = (long long)(a), _b = (long long)(b);                                      \
        if (_a != _b) {                                                                          \
            fprintf(stderr, "%s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); \
            fails++;                                                                             \
        }                                                                                        \
    } while (0)

int main(void)
{
    /* Calibration: 20 deg at raw 6000, 160 deg at raw 18000. */
    struct joint_cal c = { 6000, 20000, 18000, 160000 };
    EXPECT_EQ(joint_cal_valid(&c), 1);
    EXPECT_EQ(joint_raw_to_mdeg(&c, 6000), 20000);
    EXPECT_EQ(joint_raw_to_mdeg(&c, 18000), 160000);
    EXPECT_EQ(joint_raw_to_mdeg(&c, 12000), 90000);
    EXPECT_EQ(joint_raw_to_mdeg(&c, 3000), -15000);           /* extrapolates below */
    EXPECT_EQ(joint_raw_to_mdeg(&c, 6001), 20012);            /* 11.67 mdeg/count, rounded */
    /* Reversed pot (count falls as angle rises) works too. */
    struct joint_cal r = { 18000, 20000, 6000, 160000 };
    EXPECT_EQ(joint_raw_to_mdeg(&r, 12000), 90000);
    EXPECT_EQ(joint_raw_to_mdeg(&r, 18000), 20000);
    /* Degenerate calibrations are refused. */
    struct joint_cal same = { 6000, 20000, 6100, 160000 };
    EXPECT_EQ(joint_cal_valid(&same), 0);
    struct joint_cal narrow = { 6000, 20000, 18000, 25000 };
    EXPECT_EQ(joint_cal_valid(&narrow), 0);

    /* PCA9685 at 50 Hz from the nominal 25 MHz oscillator: prescale 121. */
    EXPECT_EQ(pca_prescale(25000000, 50), 121);
    EXPECT_EQ(pca_prescale(25000000, 1526), 3);               /* datasheet max rate */
    EXPECT_EQ(pca_prescale(25000000, 24), 253);
    EXPECT_EQ(pca_prescale(25000000, 1), 255);                 /* clamped */
    /* 1500 us at prescale 121: 1500e-6 * 25e6 / 122 = 307.4 -> 307. */
    EXPECT_EQ(pca_counts_for_us(1500, 25000000, 121), 307);
    EXPECT_EQ(pca_counts_for_us(500, 25000000, 121), 102);
    EXPECT_EQ(pca_counts_for_us(2500, 25000000, 121), 512);
    EXPECT_EQ(pca_counts_for_us(100000, 25000000, 121), 4095); /* clamped */

    /* Servo mapping 600..2400 us. */
    EXPECT_EQ(servo_us_for_mdeg(0, 600, 2400), 600);
    EXPECT_EQ(servo_us_for_mdeg(90000, 600, 2400), 1500);
    EXPECT_EQ(servo_us_for_mdeg(180000, 600, 2400), 2400);
    EXPECT_EQ(servo_us_for_mdeg(-5000, 600, 2400), 600);       /* clamped */
    EXPECT_EQ(servo_us_for_mdeg(200000, 600, 2400), 2400);
    EXPECT_EQ(servo_us_for_mdeg(45000, 600, 2400), 1050);

    /* INA219 with the usual 0.1 ohm shunt: 10 uV/count -> 0.1 mA/count. */
    EXPECT_EQ(ina219_shunt_to_ma(1000, 100), 100);
    EXPECT_EQ(ina219_shunt_to_ma(-1000, 100), -100);
    EXPECT_EQ(ina219_shunt_to_ma(32000, 100), 3200);
    EXPECT_EQ(ina219_shunt_to_ma(15, 100), 2);                 /* 1.5 mA rounds away from 0 */
    EXPECT_EQ(ina219_shunt_to_ma(-15, 100), -2);

    /* Register helpers. */
    const unsigned char b[2] = { 0xFF, 0x38 };
    EXPECT_EQ(be16s(b), -200);
    EXPECT_EQ(ads1115_config(0), 0x42E3);
    EXPECT_EQ(ads1115_config(1), 0x52E3);
    EXPECT_EQ(ads1115_config(3), 0x72E3);
    EXPECT_EQ(ads1115_config(ADS_DIFF_01), 0x02E3); /* AIN0 - AIN1 */

    if (fails) {
        fprintf(stderr, "test_joint_conv: %d failure(s)\n", fails);
        return 1;
    }
    printf("test_joint_conv: all checks passed\n");
    return 0;
}
