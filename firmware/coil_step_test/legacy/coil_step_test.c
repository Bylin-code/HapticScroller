/*
 * Coil step test: PCB Motor Knob stator board (STM32G431CBT6 + DRV8311H)
 *
 * Steps a magnetic field vector slowly around the coils so you can see the
 * rotor follow. Drives as hard as the USB source allows, no harder.
 *
 * Drive method:
 *   All three phases switch with complementary PWM at 25 kHz, centred on 50%.
 *   A sinusoidal offset of amplitude A volts per phase makes a field vector.
 *   Phase current ~ A / R_eff, R_eff ~ 0.55..0.7 ohm (0.5 ohm measured coil
 *   + driver). Power from USB ~ 1.5 * A^2 / R_eff.
 *
 * Power budget, read from the USB-C CC lines (PB0, PB1) at start-up:
 *   tier 1  default USB (CC ~0.4 V)  A = 0.9 V  ~1.3-1.6 A phase, <=0.45 A from USB
 *   tier 2/3 (1.5 A / 3 A)            A = 1.0 V  ~1.4-1.8 A phase
 *   Tiers 2 and 3 were 1.5 V and 2.2 V, but at 2.2 V the DRV8311 got quite
 *   hot, so every tier is now capped at 1.0 V (DRIVER_CAP_MV).
 *
 * Guards (all latch everything off: MOE off, driver asleep):
 *   driver nFAULT low         -> LED 10 Hz blink
 *   VBUS < 4.4 V for 3 ms     -> LED double blink each second
 *   NTC above about 60 C      -> LED triple blink each second
 *   VBUS outside 4.4..5.6 V or NTC outside sane range before driving -> same patterns
 *
 * Sequence after power-up (LED D1, PB4):
 *   1. 3 quick blinks                     firmware running
 *   2. pause, then 1/2/3 slow blinks      detected power tier
 *   3. LED solid 3 s                      last chance to unplug
 *   4. round 1 at 60% of tier amplitude, round 2 at 100%. Each round:
 *        N quick blinks (N = round number), field ramps up over 0.5 s at one
 *        position and holds 2 s (LED on), 24 steps forward 0.3 s each
 *        (90 degrees of knob), 24 steps back, field ramps down.
 *   5. LED 1 Hz blink: done, driver asleep.
 *
 * Unplug and replug to run again. To reflash: unplug, hold BOOT, plug in.
 */
#include "stm32g4xx.h"

#define PWM_ARR       1280u  /* 64 MHz / (2 * 1280) = 25 kHz, centre-aligned */
#define VBUS_NOM_MV   5000
#define STEP_MS       300u
#define STEPS_PER_DIR 24

#define VBUS_MIN_MV   4400u
#define VBUS_MAX_MV   5600u

/* NTC: 10k pull-up to 3.3 V, 10k B3380 to GND. Raw ADC counts (12-bit):
 *   60 C -> 3.04 k -> 0.77 V -> 954 counts. Lower count = hotter. */
#define NTC_HOT_RAW   954u
#define NTC_OPEN_RAW  3900u  /* above this the thermistor reads open: refuse */

/* amplitude per tier, mV. Capped at 1.0 V (~1.4-1.8 A peak) because the
 * DRV8311 got hot at the 2.2 V tier: driver heating, not USB, is the limit. */
#define DRIVER_CAP_MV 1000
static const int16_t tier_amp_mv[4] = {0, 900, 1000, 1000};

/* cos(n * 30 deg) * 1000 */
static const int16_t cos12[12] = {
    1000, 866, 500, 0, -500, -866, -1000, -866, -500, 0, 500, 866};

static volatile uint32_t ms;
void SysTick_Handler(void) { ms++; }

/* ---------- pins ---------- */
#define LED_PIN    4   /* PB4  D1, high = on              */
#define NSLEEP_PIN 5   /* PB5  DRV8311 nSLEEP, high = on   */
#define NFAULT_PIN 12  /* PB12 DRV8311 nFAULT, low = fault */

static void pin_mode(GPIO_TypeDef *g, unsigned p, unsigned mode)
{
    g->MODER = (g->MODER & ~(3u << (2 * p))) | (mode << (2 * p));
}
static void pin_af(GPIO_TypeDef *g, unsigned p, unsigned af)
{
    volatile uint32_t *r = &g->AFR[p >> 3];
    unsigned s = (p & 7) * 4;
    *r = (*r & ~(0xFu << s)) | (af << s);
    g->OSPEEDR |= (2u << (2 * p));
    pin_mode(g, p, 2);
}
static void out_low(GPIO_TypeDef *g, unsigned p) { g->BSRR = 1u << (p + 16); }
static void out_high(GPIO_TypeDef *g, unsigned p) { g->BSRR = 1u << p; }

static void led(int on) { if (on) out_high(GPIOB, LED_PIN); else out_low(GPIOB, LED_PIN); }
static int fault(void) { return !(GPIOB->IDR & (1u << NFAULT_PIN)); }

/* ---------- stops ---------- */
static void all_off(void)
{
    TIM1->BDTR &= ~TIM_BDTR_MOE;            /* all six gate inputs -> low */
    out_low(GPIOB, NSLEEP_PIN);             /* driver asleep */
}

static void __attribute__((noreturn)) stop_pattern(int n)
{
    all_off();
    for (;;) {
        if (n == 0) {                       /* driver fault: 10 Hz */
            led((ms / 50) & 1);
        } else {                            /* n short blinks each second */
            uint32_t t = ms % 1000;
            led(t < 200u * n && (t % 200) < 100);
        }
    }
}
#define FAULT_STOP() stop_pattern(0)
#define SAG_STOP()   stop_pattern(2)
#define HOT_STOP()   stop_pattern(3)

/* ---------- clock: HSI16 -> PLL -> 64 MHz ---------- */
static void clock_init(void)
{
    FLASH->ACR = (FLASH->ACR & ~FLASH_ACR_LATENCY) | FLASH_ACR_LATENCY_3WS |
                 FLASH_ACR_PRFTEN | FLASH_ACR_ICEN | FLASH_ACR_DCEN;
    while ((FLASH->ACR & FLASH_ACR_LATENCY) != FLASH_ACR_LATENCY_3WS) {}

    /* HSI16 /M1 *N16 = 256 MHz VCO, /R4 = 64 MHz */
    RCC->PLLCFGR = RCC_PLLCFGR_PLLSRC_HSI | (0u << RCC_PLLCFGR_PLLM_Pos) |
                   (16u << RCC_PLLCFGR_PLLN_Pos) | (1u << RCC_PLLCFGR_PLLR_Pos) |
                   RCC_PLLCFGR_PLLREN;
    RCC->CR |= RCC_CR_PLLON;
    while (!(RCC->CR & RCC_CR_PLLRDY)) {}

    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) {}

    SystemCoreClock = 64000000u;
    SysTick_Config(64000u);
}

/* ---------- ADC1 (CC1 ch15, CC2 ch12, NTC ch4) and ADC2 (VBUS ch12) ---------- */
static void adc_enable(ADC_TypeDef *a)
{
    a->CR &= ~ADC_CR_DEEPPWD;
    a->CR |= ADC_CR_ADVREGEN;
    for (volatile int i = 0; i < 2000; i++) {}          /* > 20 us */
    a->CR &= ~ADC_CR_ADCALDIF;
    a->CR |= ADC_CR_ADCAL;
    while (a->CR & ADC_CR_ADCAL) {}
    for (volatile int i = 0; i < 100; i++) {}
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
    ADC12_COMMON->CCR = (ADC12_COMMON->CCR & ~ADC_CCR_CKMODE) | ADC_CCR_CKMODE_1; /* HCLK/2 */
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

/* ---------- waits with guards ---------- */
static void wait_ms(uint32_t d, int guard)
{
    static int low_count;
    uint32_t t0 = ms, last = ms;
    while (ms - t0 < d) {
        if (!guard)
            continue;
        if (fault())
            FAULT_STOP();
        if (ms != last) {
            last = ms;
            if (vbus_mv() < VBUS_MIN_MV) {
                if (++low_count >= 3)
                    SAG_STOP();
            } else {
                low_count = 0;
            }
            if ((ms & 63) == 0 && ntc_raw() < NTC_HOT_RAW)
                HOT_STOP();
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

/* ---------- TIM1: 3 complementary pairs, centre-aligned, dead time ---------- */
static void pwm_init(void)
{
    const unsigned pa[] = {8, 9, 10}, pb[] = {13, 14, 15};
    for (int i = 0; i < 3; i++) {
        out_low(GPIOA, pa[i]); pin_mode(GPIOA, pa[i], 1);
        out_low(GPIOB, pb[i]); pin_mode(GPIOB, pb[i], 1);
    }

    RCC->APB2ENR |= RCC_APB2ENR_TIM1EN;
    (void)RCC->APB2ENR;

    TIM1->CR1  = TIM_CR1_CMS_0 | TIM_CR1_ARPE;
    TIM1->CR2  = 0;
    TIM1->PSC  = 0;
    TIM1->ARR  = PWM_ARR;
    TIM1->CCMR1 = (6u << TIM_CCMR1_OC1M_Pos) | TIM_CCMR1_OC1PE |
                  (6u << TIM_CCMR1_OC2M_Pos) | TIM_CCMR1_OC2PE;
    TIM1->CCMR2 = (6u << TIM_CCMR2_OC3M_Pos) | TIM_CCMR2_OC3PE;
    TIM1->CCR1 = TIM1->CCR2 = TIM1->CCR3 = PWM_ARR / 2;
    TIM1->CCER = TIM_CCER_CC1E | TIM_CCER_CC1NE |
                 TIM_CCER_CC2E | TIM_CCER_CC2NE |
                 TIM_CCER_CC3E | TIM_CCER_CC3NE;
    /* dead time 6 x 15.6 ns = 94 ns (DRV8311 adds its own) */
    TIM1->BDTR = (6u << TIM_BDTR_DTG_Pos) | TIM_BDTR_OSSI | TIM_BDTR_OSSR;
    TIM1->EGR  = TIM_EGR_UG;
    TIM1->CR1 |= TIM_CR1_CEN;

    /* AF numbers from ST's G431C pin table: AF6, except PB15 = AF4 */
    pin_af(GPIOA, 8, 6);  pin_af(GPIOA, 9, 6);  pin_af(GPIOA, 10, 6);
    pin_af(GPIOB, 13, 6); pin_af(GPIOB, 14, 6); pin_af(GPIOB, 15, 4);
}

static void set_vector(int amp_mv, int idx)
{
    if (amp_mv > DRIVER_CAP_MV) amp_mv = DRIVER_CAP_MV;   /* driver thermal cap */
    int amp = amp_mv * (int)PWM_ARR / VBUS_NOM_MV;
    int a = idx % 12, b = (a + 8) % 12, c = (a + 4) % 12;
    int mid = PWM_ARR / 2;
    TIM1->CCR1 = mid + amp * cos12[a] / 1000;
    TIM1->CCR2 = mid + amp * cos12[b] / 1000;
    TIM1->CCR3 = mid + amp * cos12[c] / 1000;
}

static void ramp(int from_mv, int to_mv, int idx, uint32_t dur_ms)
{
    const int n = 50;
    for (int i = 1; i <= n; i++) {
        set_vector(from_mv + (to_mv - from_mv) * i / n, idx);
        wait_ms(dur_ms / n, 1);
    }
}

int main(void)
{
    __disable_irq();
    SysTick->CTRL = 0;
    SCB->VTOR = FLASH_BASE;                     /* in case we came from the ROM bootloader */
    __DSB(); __ISB();
    __enable_irq();

    clock_init();

    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOAEN | RCC_AHB2ENR_GPIOBEN;
    (void)RCC->AHB2ENR;

    out_low(GPIOB, NSLEEP_PIN); pin_mode(GPIOB, NSLEEP_PIN, 1);
    out_low(GPIOB, LED_PIN);    pin_mode(GPIOB, LED_PIN, 1);
    pin_mode(GPIOB, NFAULT_PIN, 0);
    /* PB8 (BOOT0) is never touched */

    blinks(3, 120, 180, 0);                     /* alive */

    if (fault())
        FAULT_STOP();

    adc_init();
    {
        uint32_t v = vbus_mv(), t = ntc_raw();
        if (v < VBUS_MIN_MV || v > VBUS_MAX_MV)
            SAG_STOP();
        if (t < NTC_HOT_RAW || t > NTC_OPEN_RAW)
            HOT_STOP();
    }

    int tier = power_tier();
    wait_ms(800, 0);
    blinks(tier, 400, 400, 0);                  /* show detected power tier */
    wait_ms(800, 0);

    led(1);
    wait_ms(3000, 0);                           /* unplug now to abort */
    led(0);

    pwm_init();
    out_high(GPIOB, NSLEEP_PIN);
    wait_ms(10, 0);
    if (fault())
        FAULT_STOP();

    set_vector(0, 0);
    TIM1->BDTR |= TIM_BDTR_MOE;
    wait_ms(200, 1);

    const int full = tier_amp_mv[tier];
    const int round_amp[2] = {full * 6 / 10, full};

    for (int r = 0; r < 2; r++) {
        int amp = round_amp[r];

        set_vector(0, 0);
        blinks(r + 1, 120, 180, 1);
        wait_ms(500, 1);

        led(1);
        ramp(0, amp, 0, 500);
        wait_ms(2000, 1);

        for (int s = 0; s <= STEPS_PER_DIR; s++) {
            set_vector(amp, s % 12);
            led(s & 1);
            wait_ms(STEP_MS, 1);
        }
        wait_ms(500, 1);
        for (int s = STEPS_PER_DIR; s >= 0; s--) {
            set_vector(amp, s % 12);
            led(s & 1);
            wait_ms(STEP_MS, 1);
        }

        ramp(amp, 0, 0, 300);
        led(0);
        wait_ms(1000, 1);
    }

    all_off();
    for (;;)
        led((ms / 500) & 1);                    /* done */
}
