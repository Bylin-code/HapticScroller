/* SimpleFOC open-loop sine sweep + TLE5012B encoder streaming over USB serial,
 * for STM32G431CBT6 + DRV8311H + TLE5012B E1000.
 * Original discrete-step firmware is preserved in ../legacy/coil_step_test.c.
 *
 * The motor is still driven open loop: the encoder is only logged, never used
 * for control. Voltage limits are NOT current regulation.
 *
 * After startup the board sits in hand mode: the driver is asleep (no coil
 * current) and the encoder angle streams over USB CDC. A sweep runs when the
 * host sends 's' or the BOOT button (PB8) is pressed. See README.md.
 */
#include <Arduino.h>
#include <SPI.h>
#include <SimpleFOC.h>

#define VBUS_MIN_MV 4400u
#define VBUS_MAX_MV 5600u
#define NTC_HOT_RAW 954u
#define NTC_OPEN_RAW 3900u
// Nominal 5 V centered sine PWM supports up to 2.5 V amplitude.
// This is a voltage ceiling, not a regulated current or power limit.
static constexpr float MAX_VECTOR_VOLTS = 2.5f;
// 3 A level lowered from 2.5 V: VBUS sagged below 4.4 V at full amplitude.
static const float tier_voltage[] = {0.0f, 0.9f, 1.0f, 1.5f};

// Eight pole pairs inferred from the original test: two electrical turns =
// 90 mechanical degrees. The sweep log lets the host check this.
static constexpr int POLE_PAIRS = 8;
static constexpr float SWEEP_RAD = 2.0f * PI; // one commanded mechanical turn
static constexpr uint32_t SWEEP_MS = 2880;
BLDCMotor motor(POLE_PAIRS);
BLDCDriver6PWM driver(PA8, PB13, PA9, PB14, PA10, PB15); // nSLEEP managed explicitly

/* ---------- pins ---------- */
#define LED_PIN    4   /* PB4  D1, high = on              */
#define NSLEEP_PIN 5   /* PB5  DRV8311 nSLEEP, high = on   */
#define BOOT_PIN   8   /* PB8  BOOT button, high = pressed */
#define NFAULT_PIN 12  /* PB12 DRV8311 nFAULT, low = fault */
#define ENC_CS_PIN 4   /* PA4  TLE5012B CSQ, low = select  */

static void pin_mode(GPIO_TypeDef *g, unsigned p, unsigned mode)
{
    g->MODER = (g->MODER & ~(3u << (2 * p))) | (mode << (2 * p));
}
static void out_low(GPIO_TypeDef *g, unsigned p) { g->BSRR = 1u << (p + 16); }
static void out_high(GPIO_TypeDef *g, unsigned p) { g->BSRR = 1u << p; }

static void led(int on) { if (on) out_high(GPIOB, LED_PIN); else out_low(GPIOB, LED_PIN); }
static int fault(void) { return !(GPIOB->IDR & (1u << NFAULT_PIN)); }
static int boot_pressed(void) { return (GPIOB->IDR & (1u << BOOT_PIN)) != 0; }

/* ---------- streaming state ---------- */
// One CSV line every LOG_PERIOD_MS:
//   t_ms,mode,cmd_cdeg,cmd_mv,enc_cdeg,vbus_mv,stat
// mode: H = hand (driver asleep), S = sweep, F = stopped on a fault.
// cmd_cdeg: commanded mechanical angle, centidegrees, from the sweep start.
// enc_cdeg: TLE5012B absolute angle, centidegrees, 0..35999.
// vbus_mv: lowest VBUS seen since the previous line.
// stat: TLE5012B safety-word status nibble, hex (bits are active low).
// Lines starting with '#' are messages.
#define LOG_PERIOD_MS 5
static char g_mode = 'H';
static float g_cmd_rad, g_cmd_volts;
static uint32_t g_vbus_min = UINT32_MAX;
static bool g_adc_ready, g_req_sweep;
static void service(void);

static void say(const char *fmt, ...)
{
    char buf[96];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof buf - 2) n = sizeof buf - 2;
    buf[n++] = '\n';
    if (Serial.availableForWrite() >= n) // never block on a slow or absent host
        Serial.write((const uint8_t *)buf, n);
}

/* ---------- stops ---------- */
static void all_off(void)
{
    TIM1->BDTR &= ~TIM_BDTR_MOE;            /* all six gate inputs -> low */
    out_low(GPIOB, NSLEEP_PIN);             /* driver asleep */
}

static void __attribute__((noreturn)) stop_pattern(int n, const char *why)
{
    all_off();
    g_mode = 'F';
    uint32_t last_msg = millis() - 1000;
    for (;;) {
        service();                          /* keep streaming the encoder */
        if (millis() - last_msg >= 1000) {
            last_msg = millis();
            say("# STOP %s (power cycle to clear)", why);
        }
        if (n == 0) {                       /* driver fault: 10 Hz */
            led((millis() / 50) & 1);
        } else {                            /* n short blinks each second */
            uint32_t t = millis() % (n >= 4 ? 2000u : 1000u);
            led(t < 200u * n && (t % 200) < 100);
        }
    }
}
#define FAULT_STOP() stop_pattern(0, "driver nFAULT")
#define SAG_STOP()   stop_pattern(2, "VBUS under 4.4 V")
#define HOT_STOP()   stop_pattern(3, "NTC hot or open")
#define OVER_STOP()  stop_pattern(5, "VBUS over 5.6 V")

/* ---------- ADC1 (CC1 ch15, CC2 ch12, NTC ch4) and ADC2 (VBUS ch12) ---------- */
static void adc_enable(ADC_TypeDef *a)
{
    a->CR &= ~ADC_CR_DEEPPWD;
    a->CR |= ADC_CR_ADVREGEN;
    delayMicroseconds(25);          /* > 20 us */
    a->CR &= ~ADC_CR_ADCALDIF;
    a->CR |= ADC_CR_ADCAL;
    while (a->CR & ADC_CR_ADCAL) {}
    delayMicroseconds(2);
    a->SMPR1 = 0x3FFFFFFFu;                             /* every channel 640.5 cycles */
    a->SMPR2 = 0x07FFFFFFu;
    a->ISR = ADC_ISR_ADRDY;
    a->CR |= ADC_CR_ADEN;
    while (!(a->ISR & ADC_ISR_ADRDY)) {}
}

static void adc_init(void)
{
    RCC->AHB2ENR |= RCC_AHB2ENR_ADC12EN;
    (void)RCC->AHB2ENR;
    pin_mode(GPIOB, 0, 3); pin_mode(GPIOB, 1, 3);        /* CC1, CC2 */
    pin_mode(GPIOB, 2, 3);                               /* VBUS / 2 */
    pin_mode(GPIOA, 3, 3);                               /* NTC */
    ADC12_COMMON->CCR = (ADC12_COMMON->CCR & ~ADC_CCR_CKMODE) | ADC_CCR_CKMODE; /* HCLK/4: 42.5 MHz at 170 MHz */
    adc_enable(ADC1);
    adc_enable(ADC2);
    g_adc_ready = true;
}

static uint32_t adc_read(ADC_TypeDef *a, unsigned ch)
{
    a->SQR1 = (ch << ADC_SQR1_SQ1_Pos);
    a->ISR = ADC_ISR_EOC;
    a->CR |= ADC_CR_ADSTART;
    while (!(a->ISR & ADC_ISR_EOC)) {}
    return a->DR;
}

static uint32_t raw_to_mv(uint32_t raw) { return raw * 3300u / 4095u; }
static uint32_t vbus_mv(void) { return 2u * raw_to_mv(adc_read(ADC2, 12)); }
static uint32_t ntc_raw(void) { return adc_read(ADC1, 4); }

/* USB-C current advertisement from the higher of the two CC lines */
static int power_tier(void)
{
    uint32_t a = raw_to_mv(adc_read(ADC1, 15));
    uint32_t b = raw_to_mv(adc_read(ADC1, 12));
    uint32_t cc = a > b ? a : b;
    if (cc > 1300) return 3;     /* ~1.7 V: 3 A */
    if (cc > 650)  return 2;     /* ~0.9 V: 1.5 A */
    return 1;                    /* ~0.4 V or unknown: default USB */
}

static void check_supply_and_temp(void)
{
    uint32_t v = vbus_mv(), t = ntc_raw();
    if (v < VBUS_MIN_MV) SAG_STOP();
    if (v > VBUS_MAX_MV) OVER_STOP();
    if (t < NTC_HOT_RAW || t > NTC_OPEN_RAW) HOT_STOP();
}

/* ---------- TLE5012B over SSC (SPI1: PA5 SCK, PA6 MISO, PA7 MOSI) ----------
 * DATA is a single bidirectional line joined to MOSI through R14 (470R) and
 * MISO through R21 (100R). MOSI is released (input mode) while the sensor
 * answers, so the two drivers never fight. */
static SPIClass enc_spi(PA7, PA6, PA5);
static const SPISettings ENC_SPI_SETTINGS(1000000, MSBFIRST, SPI_MODE1);
#define TLE_READ_STAT 0x8001u    /* read, addr 0x00 (STAT), one data word */
#define TLE_READ_AVAL 0x8021u    /* read, addr 0x02 (AVAL), one data word */

static void enc_init(void)
{
    out_high(GPIOA, ENC_CS_PIN);
    pin_mode(GPIOA, ENC_CS_PIN, 1);
    enc_spi.begin();
}

// One-word register read: sends cmd, returns the data word, *safe gets the
// safety word that follows it.
static uint16_t enc_read_word(uint16_t cmd, uint16_t *safe)
{
    enc_spi.beginTransaction(ENC_SPI_SETTINGS);
    out_low(GPIOA, ENC_CS_PIN);
    enc_spi.transfer16(cmd);
    pin_mode(GPIOA, 7, 0);                   /* release DATA */
    uint16_t data = enc_spi.transfer16(0xFFFF);
    *safe = enc_spi.transfer16(0xFFFF);
    out_high(GPIOA, ENC_CS_PIN);
    pin_mode(GPIOA, 7, 2);                   /* MOSI back to SPI */
    enc_spi.endTransaction();
    return data;
}

// Returns the angle in centidegrees (0..35999); *stat gets the safety-word
// status nibble.
static int32_t enc_read_cdeg(unsigned *stat)
{
    uint16_t safe;
    uint16_t data = enc_read_word(TLE_READ_AVAL, &safe);
    int32_t v = data & 0x7FFF;               /* 15-bit two's complement */
    if (v & 0x4000) v -= 0x8000;
    int32_t cdeg = v * 36000 / 32768;
    if (cdeg < 0) cdeg += 36000;
    *stat = safe >> 12;
    return cdeg;
}

// Reads (and so clears) the STAT register and reports any set error bits.
static void enc_report_stat(void)
{
    static const char *const names[] = {
        "S_RST(reset)", "S_VR(voltage)", "S_FUSE(fuse CRC)", "S_DSPU(DSP)",
        "S_OV(overflow)", "S_XYOL(XY out of limit)", "S_MAGOL(magnet out of limit)", "-",
        "S_ADCT(ADC test)", "S_ROM(ROM CRC)", "NO_GMR_XY", "NO_GMR_A"};
    uint16_t safe;
    uint16_t st = enc_read_word(TLE_READ_STAT, &safe);
    char list[160] = "";
    for (unsigned b = 0; b < 12; b++) {
        if (b == 7 || !(st & (1u << b))) continue;
        strncat(list, " ", sizeof list - strlen(list) - 1);
        strncat(list, names[b], sizeof list - strlen(list) - 1);
    }
    say("# ENC STAT=0x%04X safety=0x%04X set:%s", st, safe, list[0] ? list : " none");
}

/* ---------- streaming, host commands, BOOT button ---------- */
static void service(void)
{
    static uint32_t last_log;
    static uint8_t button_hist;
    uint32_t now = millis();

    while (Serial.available() > 0) {
        int c = Serial.read();
        if (c == 's' || c == 'S') g_req_sweep = true;
        if (c == 'i' || c == 'I')
            say("# INFO pole_pairs=%d tier=%d tier_mV=%d,%d,%d log_ms=%d",
                POLE_PAIRS, g_adc_ready ? power_tier() : 0,
                (int)(tier_voltage[1] * 1000), (int)(tier_voltage[2] * 1000),
                (int)(tier_voltage[3] * 1000), LOG_PERIOD_MS);
        if (c == 'i' || c == 'I' || c == 'e' || c == 'E')
            enc_report_stat();
    }

    if (now - last_log < LOG_PERIOD_MS)
        return;
    last_log = now;

    // 4 low samples then 4 high samples = one debounced press
    button_hist = (button_hist << 1) | boot_pressed();
    if (button_hist == 0x0F)
        g_req_sweep = true;

    unsigned stat;
    int32_t enc = enc_read_cdeg(&stat);
    uint32_t vbus = 0;
    if (g_adc_ready) {
        vbus = vbus_mv();
        if (g_vbus_min < vbus) vbus = g_vbus_min;
    }
    g_vbus_min = UINT32_MAX;
    int32_t cmd = (int32_t)(g_cmd_rad * (18000.0f / PI));
    say("%lu,%c,%ld,%d,%ld,%lu,%X", (unsigned long)now, g_mode, (long)cmd,
        (int)(g_cmd_volts * 1000), (long)enc, (unsigned long)vbus, stat);
}

/* ---------- waits with guards ---------- */
static void wait_ms(uint32_t d, int guard)
{
    static int low_count;
    static uint32_t last_supply, last_temperature;
    uint32_t t0 = millis();
    while (millis() - t0 < d) {
        service();
        if (!guard)
            continue;
        if (fault())
            FAULT_STOP();
        uint32_t now = millis();
        if (now - last_supply >= 1) {
            last_supply = now;
            uint32_t v = vbus_mv();
            if (v < g_vbus_min) g_vbus_min = v;
            if (v > VBUS_MAX_MV) OVER_STOP();
            if (v < VBUS_MIN_MV) {
                if (++low_count >= 3)
                    SAG_STOP();
            } else {
                low_count = 0;
            }
            if (now - last_temperature >= 64) {
                last_temperature = now;
                uint32_t t = ntc_raw();
                if (t < NTC_HOT_RAW || t > NTC_OPEN_RAW) HOT_STOP();
            }
        }
    }
}

static void blinks(int n, uint32_t on_ms, uint32_t off_ms, int guard)
{
    for (int i = 0; i < n; i++) {
        led(1); wait_ms(on_ms, guard);
        led(0); wait_ms(off_ms, guard);
    }
}

// SimpleFOC inverse Park/Clarke modulation at an electrical field angle.
static void set_vector(float volts, float mechanical_angle)
{
    volts = constrain(volts, 0.0f, MAX_VECTOR_VOLTS);
    g_cmd_rad = mechanical_angle;
    g_cmd_volts = volts;
    motor.setPhaseVoltage(0.0f, volts, _normalizeAngle(mechanical_angle * POLE_PAIRS));
}

// Quintic easing: zero velocity and acceleration at both endpoints.
static float ease(float t)
{
    return t * t * t * (10.0f + t * (-15.0f + 6.0f * t));
}

static void transition(float from_angle, float to_angle,
                       float from_volts, float to_volts, uint32_t duration_ms)
{
    uint32_t start = millis();
    for (;;) {
        uint32_t elapsed = millis() - start;
        float t = elapsed >= duration_ms ? 1.0f : float(elapsed) / duration_ms;
        float blend = ease(t);
        set_vector(from_volts + (to_volts - from_volts) * blend,
                   from_angle + (to_angle - from_angle) * blend);
        // 1 kHz field updates with driver fault, supply and temperature guards.
        wait_ms(1, 1);
        if (elapsed >= duration_ms) break;
    }
}

static void run_sweep(void)
{
    int tier = power_tier();
    float volts = tier_voltage[tier];
    say("# SWEEP start tier=%d volts_mV=%d", tier, (int)(volts * 1000));
    check_supply_and_temp();

    g_mode = 'S';
    set_vector(0.0f, 0.0f);
    wait_ms(2, 0);                  // neutral duty latched before waking
    out_high(GPIOB, NSLEEP_PIN);
    wait_ms(10, 0);                 // nFAULT is valid after driver wake-up
    if (fault()) FAULT_STOP();
    wait_ms(200, 1);

    led(1);
    transition(0, 0, 0, volts, 500);
    wait_ms(2000, 1);
    transition(0, SWEEP_RAD, volts, volts, SWEEP_MS);
    wait_ms(500, 1);
    transition(SWEEP_RAD, 0, volts, volts, SWEEP_MS);
    transition(0, 0, volts, 0, 300);
    led(0);
    wait_ms(200, 1);

    out_low(GPIOB, NSLEEP_PIN);     // back to sleep: no coil current
    g_mode = 'H';
    g_req_sweep = false;            // drop presses made during the sweep
    say("# SWEEP done");
}

void setup()
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    out_low(GPIOB, NSLEEP_PIN); pin_mode(GPIOB, NSLEEP_PIN, 1);
    out_low(GPIOB, LED_PIN); pin_mode(GPIOB, LED_PIN, 1);
    pin_mode(GPIOB, NFAULT_PIN, 0);
    pin_mode(GPIOB, BOOT_PIN, 0);   // read only after boot; R5 pulls it low
    Serial.begin(115200);           // USB CDC; the baud rate is ignored
    enc_init();

    blinks(3, 120, 180, 0);
    adc_init();
    check_supply_and_temp();
    int tier = power_tier();
    wait_ms(800, 0);
    blinks(tier, 400, 400, 0);
    wait_ms(800, 0);

    driver.pwm_frequency = 25000;
    driver.voltage_power_supply = 5.0f;  // nominal 5 V scaling, as in the original test
    driver.voltage_limit = 5.0f;
    driver.dead_zone = 0.005f; // hardware complementary PWM with dead time
    if (!driver.init()) stop_pattern(4, "PWM init failed");
    motor.linkDriver(&driver);
    motor.foc_modulation = FOCModulationType::SinePWM;
    motor.modulation_centered = true;
    driver.enable();                // phases configured while nSLEEP stays low
    set_vector(0.0f, 0.0f);
    say("# READY hand mode: send 's' or press BOOT to sweep");
}

void loop()
{
    service();
    led(millis() % 1000 < 50);      // short heartbeat blink: hand mode
    if (g_req_sweep)
        run_sweep();
}
