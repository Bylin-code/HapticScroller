/* PCB Motor Knob: closed-loop control firmware.
 * STM32G431CBT6 + DRV8311H (6PWM) + TLE5012B E1000 (SSC on SPI1).
 *
 * SimpleFOC runs the FOC loop as fast as the main loop goes (several kHz) with
 * the TLE5012B as the sensor. Torque uses SimpleFOC's estimated-current mode:
 * current targets are turned into voltage through the phase resistance
 * (no current sensing yet), so "current" here is an estimate.
 *
 * Modes: off, torque (A), velocity (rad/s), position (rad, trapezoidal
 * profile), haptic (detents / spring / end stops / damping / friction
 * compensation summed into a torque).
 *
 * Host protocol over USB CDC, one ASCII line per message.
 *   Host -> board: see handle_line() (mode, t, set, get, cal, calset, zero,
 *   stop, clear, ping). Any line counts as a heartbeat.
 *   Board -> host:
 *     T,<telemetry fields, see send_telemetry()>
 *     P,<name>,<value>       parameter value (after set, or on get)
 *     C,<zero_elec_angle>,<dir>,<pp_check>,<ok>   calibration result
 *     # <message>            human-readable message
 *     anything else          SimpleFOC debug output
 *
 * Safety: hard current cap by USB-C level, VBUS under/over and NTC trips,
 * driver nFAULT, host watchdog (motor off if the host is silent for 1 s),
 * BOOT button = stop. Faults latch until the next mode command or "clear".
 */
#include <Arduino.h>
#include <SPI.h>
#include <SimpleFOC.h>

/* ---------- limits ---------- */
#define VBUS_MIN_MV 4400u
#define VBUS_MAX_MV 5600u
#define NTC_HOT_RAW 954u     /* about 60 C */
#define NTC_OPEN_RAW 3900u
static constexpr int   POLE_PAIRS = 8;
static constexpr float PHASE_R = 0.5f;            // ohm: coils ~0.42-0.5 + driver
static constexpr float DRIVER_VOLT_CAP = 2.5f;    // absolute amplitude ceiling
static constexpr float MOTOR_VOLT_LIMIT = 2.0f;
static const float tier_current_cap[] = {0.0f, 1.0f, 2.0f, 3.0f}; // A, by CC level
static constexpr uint32_t HOST_TIMEOUT_MS = 1000;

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
static int nfault_low(void) { return !(GPIOB->IDR & (1u << NFAULT_PIN)); }
static int boot_pressed(void) { return (GPIOB->IDR & (1u << BOOT_PIN)) != 0; }

/* ---------- output ---------- */
static void say(const char *fmt, ...)
{
    char buf[200];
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

// printf without float support: fixed 5 decimals
static const char *ftoa(float v, char *buf)
{
    char *p = buf;
    if (v < 0) { *p++ = '-'; v = -v; }
    uint32_t ip = (uint32_t)v;
    uint32_t fp = (uint32_t)((v - ip) * 100000.0f + 0.5f);
    if (fp >= 100000) { ip++; fp -= 100000; }
    sprintf(p, "%lu.%05lu", (unsigned long)ip, (unsigned long)fp);
    return buf;
}

/* ---------- ADC1 (CS_A ch1, CS_B ch2, CS_C ch3, NTC ch4, CC1 ch15, CC2 ch12),
 *            ADC2 (VBUS ch12) ---------- */
static void adc_enable(ADC_TypeDef *a)
{
    a->CR &= ~ADC_CR_DEEPPWD;
    a->CR |= ADC_CR_ADVREGEN;
    delayMicroseconds(25);
    a->CR &= ~ADC_CR_ADCALDIF;
    a->CR |= ADC_CR_ADCAL;
    while (a->CR & ADC_CR_ADCAL) {}
    delayMicroseconds(2);
    a->SMPR1 = 0x24924924u;   /* every channel 47.5 cycles (~1.1 us at 42.5 MHz) */
    a->SMPR2 = 0x04924924u;
    a->ISR = ADC_ISR_ADRDY;
    a->CR |= ADC_CR_ADEN;
    while (!(a->ISR & ADC_ISR_ADRDY)) {}
}

static void adc_init(void)
{
    RCC->AHB2ENR |= RCC_AHB2ENR_ADC12EN;
    (void)RCC->AHB2ENR;
    pin_mode(GPIOA, 0, 3); pin_mode(GPIOA, 1, 3); pin_mode(GPIOA, 2, 3); /* CS_A/B/C */
    pin_mode(GPIOA, 3, 3);                               /* NTC */
    pin_mode(GPIOB, 0, 3); pin_mode(GPIOB, 1, 3);        /* CC1, CC2 */
    pin_mode(GPIOB, 2, 3);                               /* VBUS / 2 */
    ADC12_COMMON->CCR = (ADC12_COMMON->CCR & ~ADC_CCR_CKMODE) | ADC_CCR_CKMODE; /* HCLK/4 */
    adc_enable(ADC1);
    adc_enable(ADC2);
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

static int read_power_tier(void)
{
    uint32_t a = raw_to_mv(adc_read(ADC1, 15));
    uint32_t b = raw_to_mv(adc_read(ADC1, 12));
    uint32_t cc = a > b ? a : b;
    if (cc > 1300) return 3;     /* 3 A */
    if (cc > 650)  return 2;     /* 1.5 A */
    return 1;                    /* default USB */
}

static float ntc_celsius(uint32_t raw)
{
    if (raw == 0 || raw >= 4095) return -99.0f;
    float r = 10000.0f * raw / (4095.0f - raw);
    return 1.0f / (1.0f / 298.15f + logf(r / 10000.0f) / 3380.0f) - 273.15f;
}

/* ---------- TLE5012B over SSC (SPI1: PA5 SCK, PA6 MISO, PA7 MOSI) ----------
 * DATA is one bidirectional line, joined to MOSI through R14 (470R) and MISO
 * through R21 (100R). MOSI is released while the sensor answers. */
static SPIClass enc_spi(PA7, PA6, PA5);
static const SPISettings ENC_SPI_SETTINGS(4000000, MSBFIRST, SPI_MODE1);
#define TLE_READ_STAT 0x8001u
#define TLE_READ_AVAL 0x8021u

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

class TLE5012BSensor : public Sensor {
public:
    unsigned stat = 0xF;     // safety-word status nibble, active low
    float raw_angle = 0;     // last mechanical angle, rad 0..2pi

    void init() override
    {
        out_high(GPIOA, ENC_CS_PIN);
        pin_mode(GPIOA, ENC_CS_PIN, 1);
        enc_spi.begin();
        Sensor::init();
    }

    float getSensorAngle() override
    {
        uint16_t safe;
        uint16_t data = enc_read_word(TLE_READ_AVAL, &safe);
        stat = safe >> 12;
        int32_t v = data & 0x7FFF;           /* 15-bit two's complement */
        if (v & 0x4000) v -= 0x8000;
        float a = v * (_2PI / 32768.0f);
        if (a < 0) a += _2PI;
        raw_angle = a;
        return a;
    }
};

static void enc_report_stat(void)
{
    static const char *const names[] = {
        "S_RST", "S_VR", "S_FUSE", "S_DSPU", "S_OV", "S_XYOL", "S_MAGOL", "-",
        "S_ADCT", "S_ROM", "NO_GMR_XY", "NO_GMR_A"};
    uint16_t safe;
    uint16_t st = enc_read_word(TLE_READ_STAT, &safe);
    char list[120] = "";
    for (unsigned b = 0; b < 12; b++) {
        if (b == 7 || !(st & (1u << b))) continue;
        strncat(list, " ", sizeof list - strlen(list) - 1);
        strncat(list, names[b], sizeof list - strlen(list) - 1);
    }
    say("# ENC STAT=0x%04X safety=0x%04X set:%s", st, safe, list[0] ? list : " none");
}

/* ---------- motor objects ---------- */
BLDCMotor motor(POLE_PAIRS, PHASE_R);
BLDCDriver6PWM driver(PA8, PB13, PA9, PB14, PA10, PB15); // nSLEEP managed explicitly
TLE5012BSensor sensor;

/* ---------- state ---------- */
enum Mode { M_OFF = 0, M_TORQUE = 1, M_VELOCITY = 2, M_POSITION = 3, M_HAPTIC = 4 };
static const char *const mode_names[] = {"off", "torque", "velocity", "position", "haptic"};
enum Fault { F_NONE = 0, F_NFAULT = 1, F_VBUS_LOW = 2, F_TEMP = 3, F_VBUS_HIGH = 5,
             F_WATCHDOG = 6, F_CAL = 7 };
static const char *fault_name(int f)
{
    switch (f) {
    case F_NONE: return "none";
    case F_NFAULT: return "driver nFAULT";
    case F_VBUS_LOW: return "VBUS under 4.4 V";
    case F_TEMP: return "NTC hot or open";
    case F_VBUS_HIGH: return "VBUS over 5.6 V";
    case F_WATCHDOG: return "host watchdog (no messages for 1 s)";
    case F_CAL: return "calibration failed";
    }
    return "?";
}

static int g_mode = M_OFF;
static int g_fault = F_NONE;
static bool g_calibrated = false;
static int g_tier = 1;
static float g_target = 0;        // mode units; position is absolute rad
static float g_sp_pos = 0;        // profile setpoint, absolute rad
static float g_sp_vel = 0;        // profile setpoint, rad/s
static float g_zero = 0;          // user zero, absolute rad
static uint32_t g_last_host_ms;
static uint32_t g_vbus_now = 5000, g_vbus_min = UINT32_MAX;
static uint32_t g_ntc = 2000;
static uint32_t g_loop_hz;

/* tunable parameters (non-SimpleFOC ones) */
static float p_prof_v = 10.0f;    // position profile max velocity, rad/s
static float p_prof_a = 60.0f;    // profile acceleration, rad/s^2
static float p_det_n = 24;        // detents per turn
static float p_det_str = 0.0f;    // detent strength, A
static float p_spr_k = 0.0f;      // spring, A/rad
static float p_spr_c = 0.0f;      // spring centre, rad (relative to zero)
static float p_damp = 0.0f;       // viscous damping, A/(rad/s)
static float p_stop_min = 0.0f;   // end stops, rad (relative); off when min >= max
static float p_stop_max = 0.0f;
static float p_stop_k = 3.0f;     // end-stop wall stiffness, A/rad
static float p_fric = 0.0f;       // friction compensation, A
static float p_telem_ms = 10;     // telemetry period

static float angle_rel(void) { return motor.shaft_angle - g_zero; }
static float tier_cap(void) { return tier_current_cap[g_tier]; }

/* ---------- driver power ---------- */
static void go_off(void)
{
    motor.disable();
    out_low(GPIOB, NSLEEP_PIN);
    motor.feed_forward_velocity = 0;
    g_mode = M_OFF;
}

static void trip(int f)
{
    bool was_on = g_mode != M_OFF;
    go_off();
    if (g_fault != f || was_on)
        say("# FAULT %s", fault_name(f));
    g_fault = f;
}

static bool supply_ok(void)
{
    uint32_t v = vbus_mv(), t = ntc_raw();
    if (v < VBUS_MIN_MV) { trip(F_VBUS_LOW); return false; }
    if (v > VBUS_MAX_MV) { trip(F_VBUS_HIGH); return false; }
    if (t < NTC_HOT_RAW || t > NTC_OPEN_RAW) { trip(F_TEMP); return false; }
    return true;
}

static bool wake_driver(void)
{
    if (!supply_ok()) return false;
    out_high(GPIOB, NSLEEP_PIN);
    delay(10);                      // nFAULT is valid after wake-up
    if (nfault_low()) { trip(F_NFAULT); return false; }
    return true;
}

/* ---------- parameters ---------- */
static void apply_current_limit(void)
{
    if (motor.current_limit > tier_cap()) motor.current_limit = tier_cap();
    motor.updateCurrentLimit(motor.current_limit);
}
static void apply_velocity_limit(void) { motor.updateVelocityLimit(motor.velocity_limit); }
static void apply_resistance(void) { motor.phase_resistance = constrain(motor.phase_resistance, 0.2f, 2.0f); }

struct Param { const char *name; float *ptr; float lo, hi; void (*apply)(void); };
static const Param params[] = {
    {"cur_lim",  &motor.current_limit,          0.0f, 3.0f,   apply_current_limit},
    {"phase_r",  &motor.phase_resistance,       0.2f, 2.0f,   apply_resistance},
    {"vel_lim",  &motor.velocity_limit,         0.0f, 100.0f, apply_velocity_limit},
    {"vel_p",    &motor.PID_velocity.P,         0.0f, 10.0f,  nullptr},
    {"vel_i",    &motor.PID_velocity.I,         0.0f, 100.0f, nullptr},
    {"vel_d",    &motor.PID_velocity.D,         0.0f, 1.0f,   nullptr},
    {"vel_ramp", &motor.PID_velocity.output_ramp, 0.0f, 10000.0f, nullptr},
    {"vel_tf",   &motor.LPF_velocity.Tf,        0.0f, 0.2f,   nullptr},
    {"ang_p",    &motor.P_angle.P,              0.0f, 200.0f, nullptr},
    {"ang_i",    &motor.P_angle.I,              0.0f, 100.0f, nullptr},
    {"ang_d",    &motor.P_angle.D,              0.0f, 10.0f,  nullptr},
    {"prof_v",   &p_prof_v,                     0.1f, 100.0f, nullptr},
    {"prof_a",   &p_prof_a,                     0.1f, 2000.0f, nullptr},
    {"det_n",    &p_det_n,                      0.0f, 360.0f, nullptr},
    {"det_str",  &p_det_str,                    0.0f, 3.0f,   nullptr},
    {"spr_k",    &p_spr_k,                      0.0f, 20.0f,  nullptr},
    {"spr_c",    &p_spr_c,                      -1000.0f, 1000.0f, nullptr},
    {"damp",     &p_damp,                       0.0f, 1.0f,   nullptr},
    {"stop_min", &p_stop_min,                   -1000.0f, 1000.0f, nullptr},
    {"stop_max", &p_stop_max,                   -1000.0f, 1000.0f, nullptr},
    {"stop_k",   &p_stop_k,                     0.0f, 50.0f,  nullptr},
    {"fric",     &p_fric,                       0.0f, 1.0f,   nullptr},
    {"cal_v",    &motor.voltage_sensor_align,   0.1f, 1.2f,   nullptr},
    {"telem_ms", &p_telem_ms,                   5.0f, 200.0f, nullptr},
};
static const int N_PARAMS = sizeof params / sizeof params[0];

static void report_param(const Param &p)
{
    char b[24];
    say("P,%s,%s", p.name, ftoa(*p.ptr, b));
}

static void report_calibration(int ok)
{
    char b[24];
    say("C,%s,%d,%d,%d", ftoa(_isset(motor.zero_electric_angle) ? motor.zero_electric_angle : 0, b),
        (int)motor.sensor_direction, (int)motor.pp_check_result, ok);
}

/* ---------- modes ---------- */
static bool clear_fault(void)
{
    if (g_fault == F_NONE) return true;
    if (g_fault == F_NFAULT && nfault_low()) return false;
    int was = g_fault;
    g_fault = F_NONE;
    if (!supply_ok()) return false;
    say("# cleared fault: %s", fault_name(was));
    return true;
}

static void set_mode(int m)
{
    if (m == M_OFF) {
        go_off();
        say("# mode off");
        return;
    }
    if (!g_calibrated) { say("# ERR calibrate first (button: Calibrate, or 'cal')"); return; }
    if (!clear_fault()) { say("# ERR fault still active: %s", fault_name(g_fault)); return; }

    motor.feed_forward_velocity = 0;
    switch (m) {
    case M_TORQUE:
    case M_HAPTIC:
        motor.controller = MotionControlType::torque;
        g_target = 0;
        break;
    case M_VELOCITY:
        motor.controller = MotionControlType::velocity;
        g_target = 0;
        g_sp_vel = motor.shaft_velocity;      // bumpless start
        break;
    case M_POSITION:
        motor.controller = MotionControlType::angle;
        g_target = motor.shaft_angle;         // hold where it is
        g_sp_pos = motor.shaft_angle;
        g_sp_vel = 0;
        break;
    default:
        say("# ERR unknown mode");
        return;
    }
    if (!motor.enabled) {
        if (!wake_driver()) return;
        motor.enable();
    } else {
        motor.PID_velocity.reset();
        motor.P_angle.reset();
    }
    g_mode = m;
    say("# mode %s", mode_names[m]);
}

static void calibrate(void)
{
    go_off();
    if (!clear_fault()) { say("# ERR fault still active: %s", fault_name(g_fault)); return; }
    char b[24];
    say("# CAL start at %s V: the knob turns about 45 degrees each way. Hands off.",
        ftoa(motor.voltage_sensor_align, b));
    motor.sensor_direction = Direction::UNKNOWN;
    motor.zero_electric_angle = NOT_SET;
    if (!wake_driver()) { g_calibrated = false; return; }
    motor.enable();
    int ok = motor.initFOC();
    go_off();
    g_calibrated = ok;
    report_calibration(ok);
    if (!ok) trip(F_CAL);
    else say("# CAL done");
}

static void calibrate_from(float zea, int dir)
{
    go_off();
    motor.zero_electric_angle = zea;
    motor.sensor_direction = dir < 0 ? Direction::CCW : Direction::CW;
    int ok = motor.initFOC();      // both set: no motion, alignment skipped
    go_off();
    g_calibrated = ok;
    report_calibration(ok);
    say(ok ? "# calibration loaded" : "# ERR calibration load failed");
}

/* ---------- per-loop target computation ---------- */
static float haptic_torque(void)
{
    float th = angle_rel(), w = motor.shaft_velocity, tq = 0;
    if (p_det_n >= 1 && p_det_str > 0)
        tq += -p_det_str * _sin(_normalizeAngle(p_det_n * th));
    if (p_spr_k > 0)
        tq += -p_spr_k * (th - p_spr_c);
    if (p_stop_max > p_stop_min) {
        if (th > p_stop_max) tq += -p_stop_k * (th - p_stop_max);
        else if (th < p_stop_min) tq += -p_stop_k * (th - p_stop_min);
    }
    tq += -p_damp * w;
    if (p_fric > 0 && fabsf(w) > 0.3f)
        tq += w > 0 ? p_fric : -p_fric;
    return tq;
}

// Speed governor for the torque-driven modes: above vel_lim, drop any torque
// that would push the knob faster (braking torque still passes).
static float govern(float tq)
{
    float w = motor.shaft_velocity;
    if (fabsf(w) > motor.velocity_limit && tq * w > 0) return 0;
    return tq;
}

static float compute_target(float dt)
{
    float lim = motor.current_limit;
    switch (g_mode) {
    case M_TORQUE:
        return govern(constrain(g_target, -lim, lim));
    case M_HAPTIC:
        return govern(constrain(haptic_torque(), -lim, lim));
    case M_VELOCITY: {
        float goal = constrain(g_target, -motor.velocity_limit, motor.velocity_limit);
        float dv = p_prof_a * dt;
        if (g_sp_vel < goal) g_sp_vel = fminf(g_sp_vel + dv, goal);
        else g_sp_vel = fmaxf(g_sp_vel - dv, goal);
        return g_sp_vel;
    }
    case M_POSITION: {
        // online trapezoidal profile: brakes in time to stop at the target
        float a = p_prof_a, vmax = fminf(p_prof_v, motor.velocity_limit);
        float err = g_target - g_sp_pos;
        float v_des = copysignf(fminf(vmax, sqrtf(2.0f * a * fabsf(err))), err);
        float dv = a * dt;
        if (g_sp_vel < v_des) g_sp_vel = fminf(g_sp_vel + dv, v_des);
        else g_sp_vel = fmaxf(g_sp_vel - dv, v_des);
        g_sp_pos += g_sp_vel * dt;
        if (fabsf(err) < 2e-4f && fabsf(g_sp_vel) < 2.0f * dv) {
            g_sp_pos = g_target;
            g_sp_vel = 0;
        }
        motor.feed_forward_velocity = g_sp_vel;
        return g_sp_pos;
    }
    }
    return 0;
}

/* ---------- host commands ---------- */
static void handle_line(char *line)
{
    char *cmd = strtok(line, " \t\r");
    if (!cmd) return;
    char *a1 = strtok(nullptr, " \t\r");
    char *a2 = strtok(nullptr, " \t\r");

    if (!strcmp(cmd, "ping")) return;
    if (!strcmp(cmd, "stop")) { set_mode(M_OFF); return; }
    if (!strcmp(cmd, "mode") && a1) {
        for (int m = 0; m < 5; m++)
            if (!strcmp(a1, mode_names[m])) { set_mode(m); return; }
        say("# ERR unknown mode %s", a1);
        return;
    }
    if (!strcmp(cmd, "t") && a1) {
        float v = strtof(a1, nullptr);
        if (g_mode == M_POSITION) g_target = v + g_zero;   // host sends relative rad
        else g_target = v;
        return;
    }
    if (!strcmp(cmd, "set") && a1 && a2) {
        for (int i = 0; i < N_PARAMS; i++) {
            if (strcmp(a1, params[i].name)) continue;
            *params[i].ptr = constrain(strtof(a2, nullptr), params[i].lo, params[i].hi);
            if (params[i].apply) params[i].apply();
            report_param(params[i]);
            return;
        }
        say("# ERR unknown parameter %s", a1);
        return;
    }
    if (!strcmp(cmd, "get")) {
        say("# knob_control fw, pole_pairs=%d tier=%d cap_mA=%d", POLE_PAIRS, g_tier,
            (int)(tier_cap() * 1000));
        for (int i = 0; i < N_PARAMS; i++) report_param(params[i]);
        if (g_calibrated) report_calibration(1);
        return;
    }
    if (!strcmp(cmd, "cal")) { calibrate(); return; }
    if (!strcmp(cmd, "calset") && a1 && a2) {
        calibrate_from(strtof(a1, nullptr), atoi(a2));
        return;
    }
    if (!strcmp(cmd, "zero")) {
        float old = angle_rel();
        g_zero = motor.shaft_angle;
        char b[24];
        say("# zero set (was %s rad)", ftoa(old, b));
        return;
    }
    if (!strcmp(cmd, "clear")) {
        if (clear_fault()) say("# no fault");
        else say("# ERR fault still active: %s", fault_name(g_fault));
        return;
    }
    if (!strcmp(cmd, "enc")) { enc_report_stat(); return; }
    say("# ERR unknown command %s", cmd);
}

static void poll_host(void)
{
    static char buf[96];
    static uint8_t len;
    while (Serial.available() > 0) {
        int c = Serial.read();
        if (c == '\n' || c == '\r') {
            if (len) {
                buf[len] = 0;
                g_last_host_ms = millis();
                handle_line(buf);
                len = 0;
            }
        } else if (len < sizeof buf - 1) {
            buf[len++] = (char)c;
        }
    }
}

/* ---------- telemetry ---------- */
// T,t_ms,mode,fault,cal,angle_mrad,vel_mrads,target_m,sp_pos_mrad,sp_vel_mrads,
//   iq_mA,uq_mV,vbus_mV,temp_dC,tier,nfault,loop_hz,enc_cdeg,cs_a_mV,cs_b_mV,cs_c_mV,stat
// angles relative to the user zero; target_m in milli mode units (position relative);
// vbus_mV is the lowest reading since the previous line; cs_* are raw, unsynchronised.
static void send_telemetry(uint32_t now)
{
    float tgt = g_mode == M_POSITION ? g_target - g_zero : g_target;
    if (g_mode == M_HAPTIC) tgt = motor.current_sp;
    uint32_t vb = g_vbus_min == UINT32_MAX ? g_vbus_now : g_vbus_min;
    g_vbus_min = UINT32_MAX;
    uint32_t csa = raw_to_mv(adc_read(ADC1, 1));
    uint32_t csb = raw_to_mv(adc_read(ADC1, 2));
    uint32_t csc = raw_to_mv(adc_read(ADC1, 3));
    say("T,%lu,%d,%d,%d,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%lu,%d,%d,%d,%lu,%ld,%lu,%lu,%lu,%X",
        (unsigned long)now, g_mode, g_fault, (int)g_calibrated,
        (long)lroundf(angle_rel() * 1000), (long)lroundf(motor.shaft_velocity * 1000),
        (long)lroundf(tgt * 1000), (long)lroundf((g_sp_pos - g_zero) * 1000),
        (long)lroundf(g_sp_vel * 1000), (long)lroundf(motor.current_sp * 1000),
        (long)lroundf(motor.voltage.q * 1000), (unsigned long)vb,
        (int)lroundf(ntc_celsius(g_ntc) * 10), g_tier, nfault_low(),
        (unsigned long)g_loop_hz, (long)lroundf(sensor.raw_angle * (18000.0f / PI)),
        (unsigned long)csa, (unsigned long)csb, (unsigned long)csc, sensor.stat);
}

/* ---------- 1 kHz housekeeping ---------- */
static void housekeeping(void)
{
    static uint32_t last_ms, last_telem, last_ntc, last_tier, last_rate, loops;
    static int low_count;
    static uint8_t button_hist;
    loops++;
    uint32_t now = millis();
    if (now == last_ms) return;
    last_ms = now;

    g_vbus_now = vbus_mv();
    if (g_vbus_now < g_vbus_min) g_vbus_min = g_vbus_now;
    if (g_mode != M_OFF) {
        if (g_vbus_now > VBUS_MAX_MV) trip(F_VBUS_HIGH);
        if (g_vbus_now < VBUS_MIN_MV) { if (++low_count >= 3) trip(F_VBUS_LOW); }
        else low_count = 0;
        if (nfault_low()) trip(F_NFAULT);
        if (now - g_last_host_ms > HOST_TIMEOUT_MS) trip(F_WATCHDOG);
    } else {
        low_count = 0;
    }

    if (now - last_ntc >= 64) {
        last_ntc = now;
        g_ntc = ntc_raw();
        if (g_mode != M_OFF && (g_ntc < NTC_HOT_RAW || g_ntc > NTC_OPEN_RAW)) trip(F_TEMP);
    }
    if (now - last_tier >= 1000) {
        last_tier = now;
        g_tier = read_power_tier();
        if (motor.current_limit > tier_cap()) apply_current_limit();
    }
    if ((now & 3) == 0) {           // BOOT button = stop, debounced over 16 ms
        button_hist = (button_hist << 1) | boot_pressed();
        if (button_hist == 0x0F && g_mode != M_OFF) { go_off(); say("# stopped by BOOT button"); }
    }
    if (now - last_rate >= 1000) {
        g_loop_hz = loops * 1000 / (now - last_rate);
        loops = 0;
        last_rate = now;
    }
    if (now - last_telem >= (uint32_t)p_telem_ms) {
        last_telem = now;
        send_telemetry(now);
    }

    // LED: heartbeat when off, on when driving, fast blink on a fault
    if (g_fault != F_NONE) led((now / 60) & 1);
    else if (g_mode != M_OFF) led(1);
    else led(now % 1000 < 50);
}

/* ---------- setup / loop ---------- */
void setup()
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    out_low(GPIOB, NSLEEP_PIN); pin_mode(GPIOB, NSLEEP_PIN, 1);
    out_low(GPIOB, LED_PIN); pin_mode(GPIOB, LED_PIN, 1);
    pin_mode(GPIOB, NFAULT_PIN, 0);
    pin_mode(GPIOB, BOOT_PIN, 0);   // read only after boot; R5 pulls it low
    Serial.begin(115200);
    SimpleFOCDebug::enable(&Serial);
    adc_init();
    g_tier = read_power_tier();

    for (int i = 0; i < 3; i++) { led(1); delay(80); led(0); delay(120); }

    sensor.init();
    motor.linkSensor(&sensor);

    driver.pwm_frequency = 25000;
    driver.voltage_power_supply = 5.0f;
    driver.voltage_limit = DRIVER_VOLT_CAP;
    driver.dead_zone = 0.005f;
    if (!driver.init()) {
        for (;;) { say("# FATAL PWM init failed"); led(1); delay(500); led(0); delay(500); }
    }
    motor.linkDriver(&driver);
    motor.foc_modulation = FOCModulationType::SinePWM;
    motor.modulation_centered = true;
    motor.torque_controller = TorqueControlType::estimated_current;
    motor.controller = MotionControlType::torque;
    motor.voltage_limit = MOTOR_VOLT_LIMIT;
    motor.current_limit = 1.0f;
    motor.velocity_limit = 20.0f;
    motor.voltage_sensor_align = 0.6f;     // ~1.1 A during alignment
    motor.PID_velocity.P = 0.15f;
    motor.PID_velocity.I = 1.5f;
    motor.PID_velocity.D = 0.0f;
    motor.PID_velocity.output_ramp = 1000.0f;
    motor.LPF_velocity.Tf = 0.01f;
    motor.P_angle.P = 15.0f;
    motor.LPF_angle.Tf = 0.0f;
    motor.init();                   // enables the PWM; nSLEEP still low
    go_off();
    apply_current_limit();
    g_last_host_ms = millis();
    say("# READY knob_control: calibrate, then pick a mode");
}

void loop()
{
    static uint32_t last_us = micros();
    uint32_t now_us = micros();
    float dt = (now_us - last_us) * 1e-6f;
    last_us = now_us;
    if (dt > 0.01f) dt = 0.01f;

    motor.loopFOC();
    motor.move(compute_target(dt));
    poll_host();
    housekeeping();
}
