/* Paired firmware AGV4_80. STM32F103C8 / HAL / 8 MHz HSE. No autonomous drive at boot.
 * USART1: PA9 TX to ESP32 GPIO13, PA10 RX from GPIO14. 115200 8N1.
 * Keep common ground. Remove microSD. See setup guide before powering.
 * HC-SR04: PB10 TRIG, PB11 ECHO (see below), common ground, regulated 5 V.
 * Direct 5 V ECHO only on a verified FT PB11, STM32F103C8 powered at 3.3 V.
 * Never drive ECHO when the MCU is unpowered. Use a divider if uncertain.
 * PA0/1 ENA/ENB, PA2/3/4/5 IN1/2/3/4, PA8 servo. PC13 LED active low.
 */
#include "stm32f1xx_hal.h"

TIM_HandleTypeDef htim1, htim2;
UART_HandleTypeDef huart1;
volatile uint32_t fault_code = 0;
volatile uint32_t distance_mm = 0;
volatile uint32_t drive_percent = 0;

#define DIR_PINS (GPIO_PIN_2|GPIO_PIN_3|GPIO_PIN_4|GPIO_PIN_5)
#define PWM_PINS (GPIO_PIN_0|GPIO_PIN_1|GPIO_PIN_8)
#define ALL_PINS (DIR_PINS|PWM_PINS)

static void pins_low(void) {
    __HAL_RCC_GPIOA_CLK_ENABLE();
    HAL_GPIO_WritePin(GPIOA, ALL_PINS, GPIO_PIN_RESET);
    GPIO_InitTypeDef g = {0};
    g.Pin = ALL_PINS;
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOA, &g);
}

void Error_Handler(void) {
    pins_low();
    fault_code = 99;
    for (;;) {}
}

static void check(HAL_StatusTypeDef status) {
    if (status != HAL_OK) Error_Handler();
}

static void clock_init(void) {
    /* Same 8 MHz HSE x 9 and APB dividers as the supplied project. */
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};
    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState = RCC_HSE_ON;
    osc.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLMUL = RCC_PLL_MUL9;
    check(HAL_RCC_OscConfig(&osc));
    clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                    RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV2;
    clk.APB2CLKDivider = RCC_HCLK_DIV1;
    check(HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_2));
    if (HAL_RCC_GetHCLKFreq() != 72000000U) Error_Handler();
}

static void start_pwm(TIM_HandleTypeDef *h, TIM_TypeDef *timer, uint32_t period) {
    h->Instance = timer;
    h->Init.Prescaler = 71;
    h->Init.CounterMode = TIM_COUNTERMODE_UP;
    h->Init.Period = period;
    h->Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    h->Init.RepetitionCounter = 0;
    check(HAL_TIM_PWM_Init(h));
    TIM_OC_InitTypeDef oc = {0};
    oc.OCMode = TIM_OCMODE_PWM1;
    oc.OCPolarity = TIM_OCPOLARITY_HIGH;
    oc.OCFastMode = TIM_OCFAST_DISABLE;
    oc.Pulse = 0;
    check(HAL_TIM_PWM_ConfigChannel(h, &oc, TIM_CHANNEL_1));
    if (timer == TIM2) check(HAL_TIM_PWM_ConfigChannel(h, &oc, TIM_CHANNEL_2));
    check(HAL_TIM_PWM_Start(h, TIM_CHANNEL_1));
    if (timer == TIM2) check(HAL_TIM_PWM_Start(h, TIM_CHANNEL_2));
}

#define OPEN_ANGLE       100U
#define HOLD_ANGLE        70U
/* Distances are measured from the two silver HC-SR04 faces, in mm. */
#define GRIP_AT_MM          60U    /* inclusive, measured from sensor faces */
#define GRIP_SPREAD_MM       8U
#define CREEP_CHECK_MM     130U
#define AGREE_MM            15U    /* stopped readings that belong together */
#define GRIP_WAIT_MS       500U
/* Positive bias reduces left PWM and increases right PWM. Tune by one
 * percentage point per wheel at a time. Zero restores equal duty. */
#define STRAIGHT_TRIM        3
#if STRAIGHT_TRIM < -5 || STRAIGHT_TRIM > 5
#error "Keep STRAIGHT_TRIM between -5 and 5"
#endif
#define MIN_VALID_MM        20U    /* HC-SR04 near limit */
#define MAX_VALID_MM      1000U
#define SLOW_AT_MM         250U
#define PULSE_FROM_MM       85U    /* stop here, then finish with short pulses */
#define CRUISE_PERCENT      88U
#define NEAR_PERCENT        58U    /* slow speed. Grows while the wheels do not move. */
#define FULL_PERCENT       100U
#define POWER_STEP           8U
#define POWER_WAIT_MS      200U    /* no movement for this long: more power */
#define KICK_MS             30U    /* full power to get rolling */
#define PING_PAUSE_MS       63U    /* interval after each echo */
#define NEAR_PAUSE_MS       40U    /* short echoes fade sooner */
#define SETTLE_MS          100U
#define MAX_DRIVE_MS     12000U
#define STALL_MS          2500U    /* even at full power */
#define PROGRESS_MM          5U
#define TARGET_LOST_MM      60U    /* a longer jump means the sound missed the box */
#define NO_ECHO_MS         500U    /* never heard the box: roll slowly this long, then photo */
#define LOST_FAR_MS        350U    /* heard it, then lost it: stop and listen after this */
#define BRAKE_MS           150U
#define FAST_MM_PER_S      200U    /* too fast near the box: less power */
#define ECHO_MAX_US      30000U    /* about 5 m. HC-SR04 is only rated to 4 m. */
#define LOOK_TRIES           4U    /* stopped readings before an echo counts as lost */
#define MISS_PAUSE_MS       80U    /* lets a late ECHO pulse finish */
#define PULSE_START_MS      45U    /* first near pulse. Later ones adapt. */
#define PULSE_MIN_MS        20U
#define PULSE_MAX_MS       200U
#define PULSE_GROW_MS       30U    /* added while the wheels do not move */
#define CLOSE_ENOUGH_MM     80U    /* grip here if the box will not come nearer */
#define BLIND_FROM_MM      110U    /* finish without echo only from here */
#define BLIND_PULSES        20U
#define STEP_STOP_MM       250U    /* a camera step ends early at this range */
#define TRIG GPIO_PIN_10
#define ECHO GPIO_PIN_11
#define LED  GPIO_PIN_13
#define FAULT_ECHO         1U
#define FAULT_RANGE        2U
#define FAULT_PROGRESS     3U
#define FAULT_DEBUG        4U
#define FAULT_LINK         5U
#define FAULT_STOP         6U
#define NOT_YET          255U    /* internal: stable, but still above 60 mm */
/* Why the last ping gave no distance. Reported to the dashboard. */
#define ECHO_OK            0U
#define ECHO_STUCK         1U    /* ECHO already high before the ping */
#define ECHO_SILENT        2U    /* sensor never answered: power, TRIG or ECHO wire */
#define ECHO_NO_RETURN     3U    /* sensor works, but no sound came back */
volatile uint32_t echo_state = 0;
volatile uint32_t missed = 0;    /* missed readings in this PICK */
static uint32_t last_good, estimated;
static uint32_t power = NEAR_PERCENT;
static uint32_t driven, driven_mark; /* travel in ms at 85 percent, for the way back */
volatile uint32_t grip_angle = 0;

static void gripper(uint32_t angle) {
    /* Same calibration as the original 50 Hz TIM1 firmware. */
    uint32_t pulse_us = 500U + angle * 2000U / 180U;
    __HAL_TIM_SET_COMPARE(&htim1, TIM_CHANNEL_1, pulse_us);
    grip_angle = angle;
}

static void count_travel(void) {
    uint32_t now = HAL_GetTick();
    driven += (now - driven_mark) * drive_percent / 85U;
    driven_mark = now;
}

static int braking;
static uint32_t brake_from;
static void stop_motors(void) {
    count_travel();
    uint32_t was = drive_percent;
    drive_percent = 0;
    HAL_GPIO_WritePin(GPIOA, DIR_PINS, GPIO_PIN_RESET);
    /* All inputs low with the driver enabled shorts the motors: a brake.
     * It lets go after BRAKE_MS, so the robot can be pushed by hand. */
    uint32_t level = was ? 1000U : braking ? 1000U : 0U;
    if (was) { braking = 1; brake_from = HAL_GetTick(); }
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, level);
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_2, level);
    /* TIM1 on PA8 stays active while the wheels are stopped. */
}

static void release_brake(void) {
    if (!braking || HAL_GetTick() - brake_from < BRAKE_MS) return;
    braking = 0;
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, 0);
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_2, 0);
}

static void led(int on) {
    HAL_GPIO_WritePin(GPIOC, LED, on ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

static void sensor_init(void) {
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_TIM3_CLK_ENABLE();
    HAL_GPIO_WritePin(GPIOB, TRIG, GPIO_PIN_RESET);
    led(0);
    GPIO_InitTypeDef g = {0};
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    g.Pin = LED;
    HAL_GPIO_Init(GPIOC, &g);
    g.Pin = TRIG;
    HAL_GPIO_Init(GPIOB, &g);
    g.Pin = ECHO;
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_NOPULL;  /* ST DS5319, Table 36 note 3: no pulls for 5 V on FT pin. */
    HAL_GPIO_Init(GPIOB, &g);

    /* TIM3 free runs at 1 MHz even without ST-Link. APB1 timer clock = 72 MHz. */
    TIM3->CR1 = 0;
    TIM3->PSC = 71U;
    TIM3->ARR = 65535U;
    TIM3->EGR = TIM_EGR_UG;
    TIM3->SR = 0;
    TIM3->CR1 = TIM_CR1_CEN;
}

static uint16_t elapsed_us(uint16_t start) {
    return (uint16_t)((uint16_t)TIM3->CNT - start);
}

static uint32_t read_mm(void) {
    echo_state = ECHO_STUCK;
    if (HAL_GPIO_ReadPin(GPIOB, ECHO) != GPIO_PIN_RESET) return 0;
    echo_state = ECHO_SILENT;
    HAL_GPIO_WritePin(GPIOB, TRIG, GPIO_PIN_SET);
    uint16_t start = (uint16_t)TIM3->CNT;
    while (elapsed_us(start) < 12U) {}
    HAL_GPIO_WritePin(GPIOB, TRIG, GPIO_PIN_RESET);

    start = (uint16_t)TIM3->CNT;
    while (HAL_GPIO_ReadPin(GPIOB, ECHO) == GPIO_PIN_RESET) {
        if (elapsed_us(start) > 4000U) return 0;
    }
    echo_state = ECHO_NO_RETURN;
    start = (uint16_t)TIM3->CNT;
    while (HAL_GPIO_ReadPin(GPIOB, ECHO) == GPIO_PIN_SET) {
        if (elapsed_us(start) > ECHO_MAX_US) return 0;
    }
    echo_state = ECHO_OK;
    uint32_t width = elapsed_us(start);
    return (width * 10U + 29U) / 58U;
}


/* Polling is independent of the CubeIDE USART1 interrupt handler. */
static void uart_init(void) {
    __HAL_RCC_USART1_CLK_ENABLE();
    huart1.Instance = USART1;
    huart1.Init.BaudRate = 115200;
    huart1.Init.WordLength = UART_WORDLENGTH_8B;
    huart1.Init.StopBits = UART_STOPBITS_1;
    huart1.Init.Parity = UART_PARITY_NONE;
    huart1.Init.Mode = UART_MODE_TX_RX;
    huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    huart1.Init.OverSampling = UART_OVERSAMPLING_16;
    check(HAL_UART_Init(&huart1));
    HAL_NVIC_DisableIRQ(USART1_IRQn);
    GPIO_InitTypeDef g = {0};
    g.Pin = GPIO_PIN_9;
    g.Mode = GPIO_MODE_AF_PP;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &g);
    g.Pin = GPIO_PIN_10;
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOA, &g);
}

static int rx_byte(void) {
    uint32_t s = USART1->SR;
    if (s & (USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE)) {
        (void)USART1->DR;
        return -2;
    }
    return (s & USART_SR_RXNE) ? (int)(USART1->DR & 255U) : -1;
}
static void send_str(const char *s) {
    uint16_t n = 0;
    while (s[n]) ++n;
    HAL_UART_Transmit(&huart1,(uint8_t *)s,n,50);
}
static void send_uint(uint32_t v) {
    char b[12]; unsigned i = sizeof b;
    b[--i] = 0;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    send_str(b+i);
}
static int same(const char *a, const char *b) {
    while (*a && *a==*b) {++a; ++b;}
    return *a==*b;
}

static uint32_t last_beat, start_mm, stop_mm;
static uint32_t link_check(void) {
    if (CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) return FAULT_DEBUG;
    int c = rx_byte();
    if (c == '~') last_beat = HAL_GetTick();
    else if (c == -2) return FAULT_LINK;
    else if (c != -1) return FAULT_STOP; /* STOP or any unexpected byte */
    return (HAL_GetTick() - last_beat >= 400U) ? FAULT_LINK : 0;
}
static uint32_t watch_ms(uint32_t ms) {
    uint32_t begin = HAL_GetTick();
    do {
        uint32_t err = link_check();
        release_brake();
        if (err) return err;
    } while (HAL_GetTick() - begin < ms);
    return 0;
}

/* TIM2 CH1 (PA0) drives the left wheel, CH2 (PA1) the right.
 * Apply the same compensation on straight reverse legs. Turns stay equal. */
static void wheel_pwm(uint32_t base, int straight) {
    count_travel();
    braking = 0;
    int bias = straight ? STRAIGHT_TRIM : 0;
    uint32_t left = (uint32_t)((int)base - bias);
    uint32_t right = (uint32_t)((int)base + bias);
    SET_BIT(htim2.Instance->CR1, TIM_CR1_UDIS);
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, left * 10U);
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_2, right * 10U);
    CLEAR_BIT(htim2.Instance->CR1, TIM_CR1_UDIS);
    drive_percent = base;
}

static void forward(uint32_t percent) {
    if (drive_percent == percent) return;
    if (!drive_percent)
        HAL_GPIO_WritePin(GPIOA, GPIO_PIN_2 | GPIO_PIN_4, GPIO_PIN_SET);
    wheel_pwm(percent, 1);
}

static uint32_t sample(uint32_t *mm) {
    if (CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) return FAULT_DEBUG;
    uint32_t fault = link_check();
    if (fault) return fault;
    distance_mm = *mm = read_mm();
    if (!*mm) return FAULT_ECHO;
    if (*mm < MIN_VALID_MM || *mm > MAX_VALID_MM) return FAULT_RANGE;
    return 0;
}

static int is_miss(uint32_t fault) {
    return fault == FAULT_ECHO || fault == FAULT_RANGE;
}

/* Stopped reading. One missed echo is normal, so try several times. */
static uint32_t look(uint32_t *mm) {
    uint32_t fault = FAULT_ECHO;
    for (unsigned i = 0; i < LOOK_TRIES; ++i) {
        fault = sample(mm);
        if (!fault) last_good = *mm;
        if (!is_miss(fault)) return fault;
        ++missed;
        uint32_t e = watch_ms(MISS_PAUSE_MS);
        if (e) return e;
    }
    return fault;
}

static uint32_t grip(uint32_t at_mm, uint32_t guessed) {
    uint32_t error = link_check();
    if (error) return error;
    stop_mm = at_mm;
    estimated = guessed;
    gripper(HOLD_ANGLE);
    /* PA8 stays at HOLD_ANGLE through all travel until an explicit OPEN. */
    return watch_ms(GRIP_WAIT_MS);
}

/* Three stopped readings, median at most 60 mm, spread at most 8 mm.
 * Try the set three times. NOT_YET means the box is stable but farther away. */
static uint32_t confirm_and_grip(void) {
    stop_motors();
    uint32_t error = watch_ms(SETTLE_MS);
    if (error) return error;
    for (unsigned set = 0; set < 3; ++set) {
        uint32_t low = MAX_VALID_MM, high = 0, total = 0;
        for (unsigned i = 0; i < 3; ++i) {
            if ((set || i) && (error = watch_ms(PING_PAUSE_MS))) return error;
            uint32_t mm;
            error = look(&mm);
            if (error) return error;
            if (mm < low) low = mm;
            if (mm > high) high = mm;
            total += mm;
        }
        if (high - low > GRIP_SPREAD_MM) { ++missed; continue; }
        stop_mm = total - low - high;  /* median */
        return stop_mm > GRIP_AT_MM ? NOT_YET : grip(stop_mm, 0);
    }
    return FAULT_ECHO;
}

static uint32_t pulse(uint32_t ms) {
    forward(power);
    uint32_t error = watch_ms(ms);
    stop_motors();
    return error ? error : watch_ms(PING_PAUSE_MS);
}

static void more_power(void) {
    power = power + POWER_STEP > FULL_PERCENT ? FULL_PERCENT : power + POWER_STEP;
}

/* The echo vanished with the box already within reach. Cover the last few
 * centimetres with counted pulses, still listening after each one. */
static uint32_t finish_blind(uint32_t mm, uint32_t pulse_ms, uint32_t step_mm) {
    unsigned used = 0;
    int heard = 0;
    for (;;) {
        if (mm <= GRIP_AT_MM) {
            if (!heard) return grip(GRIP_AT_MM, 1);
            uint32_t e = confirm_and_grip();
            if (is_miss(e)) return grip(GRIP_AT_MM, 1);
            if (e != NOT_YET) return e;
            mm = stop_mm;
        }
        if (used++ >= BLIND_PULSES) return FAULT_PROGRESS;
        uint32_t error = pulse(pulse_ms), now_mm;
        if (error) return error;
        error = sample(&now_mm);
        if (!error && now_mm <= mm + TARGET_LOST_MM) {
            last_good = mm = now_mm;
            heard = 1;
        } else if (!error || is_miss(error)) {
            ++missed;
            heard = 0;
            mm = mm > GRIP_AT_MM + step_mm ? mm - step_mm : GRIP_AT_MM;
        } else return error;
    }
}

/* Last few centimetres. Pulses adapt until each one moves the robot a little. */
static uint32_t creep_in(uint32_t nearest) {
    uint32_t mm = nearest, step_mm = 5, near_ms = PULSE_START_MS, known_ms = near_ms;
    uint32_t last_progress = HAL_GetTick(), checkpoint = nearest;
    int moved_blind = 1;   /* the first reading follows a coast */
    uint32_t fault = watch_ms(SETTLE_MS);
    for (;;) {
        if (fault) return fault;
        fault = look(&mm);
        if (!fault && mm > nearest + TARGET_LOST_MM) fault = FAULT_ECHO;
        if (is_miss(fault)) {
            uint32_t gone = moved_blind ? 15U : step_mm * near_ms / known_ms;
            if (gone > 20U) gone = 20U;
            return finish_blind(nearest > GRIP_AT_MM + gone ? nearest - gone : GRIP_AT_MM, known_ms, step_mm);
        }
        if (fault) return fault;
        if (mm <= GRIP_AT_MM) {
            fault = confirm_and_grip();
            if (is_miss(fault)) return grip(GRIP_AT_MM, 1);
            if (fault != NOT_YET) return fault;
            mm = stop_mm;
        }
        if (!moved_blind) {
            uint32_t moved = nearest > mm ? nearest - mm : 0;
            /* More power first. Longer pulses only when power runs out. */
            if (moved < 2U) {
                if (power < FULL_PERCENT) { more_power(); more_power(); }
                else near_ms += PULSE_GROW_MS;
            }
            else {
                /* Aim to cover most of what is left, at most 15 mm at once. */
                uint32_t left = mm > GRIP_AT_MM ? mm - GRIP_AT_MM : 0;
                uint32_t want = left > 20U ? 15U : left < 5U ? 4U : left * 3U / 4U;
                uint32_t next = near_ms * want / moved;
                step_mm = moved > 15U ? 15U : moved;
                known_ms = near_ms;
                if (next > near_ms * 3U / 2U) next = near_ms * 3U / 2U;
                if (next < near_ms * 2U / 3U) next = near_ms * 2U / 3U;
                near_ms = next;
            }
            if (near_ms < PULSE_MIN_MS) near_ms = PULSE_MIN_MS;
            if (near_ms > PULSE_MAX_MS) near_ms = PULSE_MAX_MS;
        }
        if (moved_blind || mm < nearest) nearest = mm;
        moved_blind = 0;
        uint32_t now = HAL_GetTick();
        if (mm + 3U <= checkpoint) { checkpoint = mm; last_progress = now; }
        if (now - last_progress >= STALL_MS)
            /* Within the jaws but no longer closing in: the box is being pushed. */
            return nearest <= CLOSE_ENOUGH_MM ? grip(nearest, 2) : FAULT_PROGRESS;
        fault = pulse(near_ms);
    }
}

/* Wheels stopped: wait until `need` readings in a row agree. One false reading
 * can therefore never count as a distance. */
static uint32_t settled(uint32_t *mm, unsigned need) {
    uint32_t last = 0;
    unsigned same = 0;
    for (unsigned i = 0; i < need + 5U; ++i) {
        uint32_t e = i ? watch_ms(PING_PAUSE_MS) : 0, now_mm;
        if (e) return e;
        if ((e = look(&now_mm))) return e;
        same = same && now_mm <= last + AGREE_MM && last <= now_mm + AGREE_MM ? same + 1U : 1U;
        last = now_mm;
        if (same >= need) { *mm = now_mm; return 0; }
    }
    return FAULT_ECHO;
}

/* Drive on until the box is at 6 cm. The distance decides only when to grip.
 * No echo, a far reading or a stuck reading does not stop the wheels at once:
 * the robot drives on slowly, with more power when nothing changes. The time
 * limits hand back to the camera, which takes a new photo and tries again. */
static uint32_t approach(void) {
    stop_motors();
    missed = estimated = last_good = start_mm = driven = 0;
    /* Start near the power that worked last time. */
    power = power > NEAR_PERCENT + POWER_STEP ? power - POWER_STEP : NEAR_PERCENT;
    uint32_t mm = 0, fault = 0;
    fault = settled(&mm, 2);
    /* Already near the box: be extra sure, because gripping comes next. */
    if (!fault && mm <= CREEP_CHECK_MM) fault = settled(&mm, 4);
    if (fault && !is_miss(fault)) return fault;
    uint32_t nearest = fault ? MAX_VALID_MM : mm;
    int heard = !fault;         /* any reading of the box so far */
    if (heard) start_mm = last_good = mm;
    uint32_t begin = HAL_GetTick(), last_heard = begin, last_move = begin, last_ramp = begin;
    uint32_t mark = nearest;    /* distance when movement was last checked */
    uint32_t a = nearest, b = nearest;   /* previous two readings, for a median */
    unsigned lost = 0;          /* readings missed in a row */
    int doubt = 0;              /* a reading that cannot be true at this speed */
    for (;;) {
        if (heard && nearest <= PULSE_FROM_MM) {
            stop_motors();
            fault = creep_in(nearest);
            break;
        }
        if (!drive_percent) {
            forward(FULL_PERCENT);
            if ((fault = watch_ms(KICK_MS))) break;
        }
        /* Ease off from cruise at 250 mm down to the slow speed at 120 mm. */
        uint32_t speed = power;
        if (heard && !lost && nearest > 120U && power < CRUISE_PERCENT)
            speed = nearest >= SLOW_AT_MM ? CRUISE_PERCENT :
                    power + (CRUISE_PERCENT - power) * (nearest - 120U) / (SLOW_AT_MM - 120U);
        forward(speed);
        if ((fault = watch_ms(nearest > SLOW_AT_MM ? PING_PAUSE_MS : NEAR_PAUSE_MS))) break;
        fault = sample(&mm);
        uint32_t now = HAL_GetTick();
        /* The robot cannot come 60 mm nearer between two readings, and a first
         * echo needs a second one. Stop and check before believing either. */
        doubt = !fault && (!heard || mm + TARGET_LOST_MM < nearest);
        if (doubt || is_miss(fault) || (!fault && heard && mm > nearest + TARGET_LOST_MM)) {
            fault = 0;
            ++missed;
            if (++lost > 1) last_ramp = now;   /* single misses do not hide movement */
            if (!heard && !doubt) {
                if (now - begin >= NO_ECHO_MS) { fault = FAULT_ECHO; break; }
                continue;
            }
            if (!doubt && (nearest > SLOW_AT_MM ? now - last_heard < LOST_FAR_MS : lost < 3)) continue;
            /* Never drive on toward a box whose distance is unknown.
             * Stop, listen again, and only then continue. */
            stop_motors();
            if ((fault = watch_ms(SETTLE_MS))) break;
            fault = settled(&mm, 3);
            if (!fault && heard && mm > nearest + TARGET_LOST_MM) fault = FAULT_ECHO;
            if (is_miss(fault)) {
                /* Within reach: finish by pulses. Otherwise a new photo decides. */
                if (heard && nearest <= BLIND_FROM_MM + 15U) fault = creep_in(nearest);
                break;
            }
            if (fault) break;
            if (!heard) { heard = 1; start_mm = mm; }
            a = b = nearest = mark = mm;
            lost = 0;
            last_heard = last_move = last_ramp = HAL_GetTick();
            continue;
        }
        if (fault) break;
        lost = 0;
        last_heard = now;
        last_good = mm;
        /* Median of three: uneven pallets give single odd readings. */
        nearest = a > b ? (mm > a ? a : mm < b ? b : mm) : (mm > b ? b : mm < a ? a : mm);
        /* The newest reading wins when it is close, so braking is never late. */
        if (mm < nearest && mm <= PULSE_FROM_MM + 20U) nearest = mm;
        a = b;
        b = mm;
        if (now - last_ramp >= POWER_WAIT_MS) {
            uint32_t gone = mark > nearest ? mark - nearest : 0;
            if (gone >= PROGRESS_MM) {
                last_move = now;
                if (nearest <= 120U && gone * 1000U > FAST_MM_PER_S * (now - last_ramp) &&
                    power > NEAR_PERCENT + POWER_STEP) power -= POWER_STEP;
            } else more_power();
            mark = nearest;
            last_ramp = now;
        }
        if (now - last_move >= STALL_MS || now - begin >= MAX_DRIVE_MS) {
            fault = FAULT_PROGRESS;
            break;
        }
    }
    stop_motors();
    return fault;
}

/* One short camera-guided step. A missed echo does not end it, because the
 * box can be out of sensor range. A close reading does. */
static uint32_t step_forward(uint32_t ms, uint32_t *moved_ms) {
    uint32_t e = link_check(), begin = HAL_GetTick(), gone = 0;
    if (e) return e;
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_2 | GPIO_PIN_4, GPIO_PIN_SET);
    wheel_pwm(85, 1);
    while (gone < ms) {
        uint32_t mm;
        e = watch_ms(ms - gone > PING_PAUSE_MS ? PING_PAUSE_MS : ms - gone);
        gone = HAL_GetTick() - begin;
        if (e || gone >= ms) break;
        e = sample(&mm);
        gone = HAL_GetTick() - begin;
        if (is_miss(e)) e = mm && mm < MIN_VALID_MM ? e : 0;
        else if (!e && mm <= STEP_STOP_MM) break;
        if (e) break;
    }
    stop_motors();
    *moved_ms = gone;
    return e ? e : watch_ms(100);
}

/* Timed travel is only for calibrated clear routes. No rear sensor. */
static uint32_t timed(uint16_t pins, uint32_t duty, uint32_t ms, int kick) {
    uint32_t e = link_check();
    if(e) return e;
    HAL_GPIO_WritePin(GPIOA, pins, GPIO_PIN_SET);
    int straight = pins == (GPIO_PIN_2 | GPIO_PIN_4) || pins == (GPIO_PIN_3 | GPIO_PIN_5);
    if (kick) {  /* full power first, so a short turn gets rolling */
        uint32_t burst = ms < KICK_MS ? ms : KICK_MS;
        wheel_pwm(FULL_PERCENT, 0);
        e = watch_ms(burst);
        ms -= burst;
        if (e || !ms) { stop_motors(); return e; }
    }
    wheel_pwm(duty, straight);
    e = watch_ms(ms);
    stop_motors();
    if (!e) e = watch_ms(100);
    return e;
}

/* Only the paired controller sends V4 motion commands. */
static void handle(const char *line) {
    stop_motors();
    if (same(line,"PING")) { send_str("PONG AGV4_80\n"); return; }
    if (same(line,"STOP")) { send_str("OK STOP\n"); return; }
    if (same(line,"DIST?")) {
        for (unsigned i = 0; i < 3; ++i) {
            uint32_t begin = HAL_GetTick();
            if (i) while (HAL_GetTick() - begin < MISS_PAUSE_MS) {}
            distance_mm = read_mm();
            if (distance_mm) break;
        }
        /* Distance, then the reason code when it is 0. */
        send_str("MM "); send_uint(distance_mm);
        send_str(" "); send_uint(echo_state); send_str("\n"); return;
    }
    if (line[0]!='V' || line[1]!='4' || line[2]!=' ') {
        send_str("ERR CMD\n"); return;
    }
    line += 3;
    uint32_t e = 0;
    int pick = same(line,"PICK");
    last_beat = HAL_GetTick();
    led(1);
    if (pick) {
        if (grip_angle != OPEN_ANGLE) e = 7;
        else e = approach();
    } else if (same(line,"OPEN")) {
        int was_open = grip_angle == OPEN_ANGLE;
        gripper(OPEN_ANGLE);
        e = watch_ms(was_open ? 60U : 800U);
    } else {
        uint16_t pins = 0;
        uint32_t duty = 85;
        int kick = 0;
        switch (line[0]) {
        case 'S': /* camera step, same ms rules as F */
        case 'F': pins=GPIO_PIN_2|GPIO_PIN_4; break;
        case 'B': pins=GPIO_PIN_3|GPIO_PIN_5; break;
        case 'L': pins=GPIO_PIN_3|GPIO_PIN_4; duty=55; break;
        case 'R': pins=GPIO_PIN_2|GPIO_PIN_5; duty=55; break;
        default: e=8; break;
        }
        uint32_t ms = 0;
        if (!e && line[1]==' ') {
            const char *p = line+2;
            while (*p>='0' && *p<='9' && ms<=5000U) ms=ms*10U+(uint32_t)(*p++-'0');
            int turning = duty==55U;
            if (turning && *p==' ') {  /* aiming turn: optional power, 55 to 100 */
                uint32_t want = 0;
                ++p;
                while (*p>='0' && *p<='9' && want<=100U) want=want*10U+(uint32_t)(*p++-'0');
                if (want<55U || want>100U) e=8;
                else { duty = want; kick = 1; }
            }
            if (*p || !ms || ms>5000U || (turning && ms>3000U)) e=8;
        } else e=8;
        if (!e && line[0]=='S') {
            uint32_t moved_ms = 0;
            e = step_forward(ms, &moved_ms);
            if (!e) {
                led(0); fault_code=0;
                send_str("MOVED "); send_uint(moved_ms); send_str("\n");
                return;
            }
        } else if (!e) e = timed(pins,duty,ms,kick);
    }
    stop_motors();
    led(0);
    fault_code=e;
    if (e) {
        send_str("ERR ");send_uint(e);
        if (pick && e != 7U) {  /* last good mm, missed readings, sensor code, start mm, travel */
            send_str(" ");send_uint(last_good);send_str(" ");send_uint(missed);
            send_str(" ");send_uint(echo_state);send_str(" ");send_uint(start_mm);
            send_str(" ");send_uint(driven);
        }
    }
    else if (pick) {
        send_str("PICKED ");send_uint(start_mm);send_str(" ");send_uint(stop_mm);
        send_str(" ");send_uint(estimated);send_str(" ");send_uint(missed);
        send_str(" ");send_uint(driven);
    } else {send_str("DONE ");send_str(line);}
    send_str("\n");
}

int main(void) {
    check(HAL_Init());
    pins_low();
    clock_init();
    __HAL_RCC_AFIO_CLK_ENABLE();
    __HAL_RCC_TIM1_CLK_ENABLE();
    __HAL_RCC_TIM2_CLK_ENABLE();
    start_pwm(&htim1, TIM1, 19999);
    start_pwm(&htim2, TIM2, 999);
    stop_motors();
    GPIO_InitTypeDef g = {0};
    g.Pin = PWM_PINS;
    g.Mode = GPIO_MODE_AF_PP;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &g);
    sensor_init();
    gripper(OPEN_ANGLE);

    uart_init();
    send_str("READY AGV4_80\n");
    char buf[40]; unsigned n=0; int bad=0;
    uint32_t then=HAL_GetTick();
    for (;;) {
        release_brake();
        int c=rx_byte();
        if (c==-1) continue;
        if (HAL_GetTick()-then>150U) {n=0;bad=0;}
        then=HAL_GetTick();
        if (c=='~' || c=='\r') continue;
        if (c=='\n') {
            buf[n]=0;
            if (bad) send_str("ERR RX\n");
            else if (n) handle(buf);
            n=0;bad=0;
        } else if (c<32 || c>126 || n>=sizeof(buf)-1) bad=1;
        else buf[n++]=(char)c;
    }
}
