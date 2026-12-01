
#include "../../include/led_hex.h"
#include "../../include/event_classifier.h"
#include "../../include/project_types.h"
#include "../../include/system_config.h"

#include <stdbool.h>
#include <stdint.h>


/* ==================================================
 * 1. 실행 환경 및 하드웨어 레지스터 선언
 * ==================================================
 *
 * LED_HEX_HOST_TEST:
 * PC에서 하드웨어 없이 단위 테스트를 수행하는 환경
 *
 * LED_HEX_DE1_SOC_COMPUTER:
 * 실제 DE1-SoC 보드에서 실행하는 환경
 *
 * 두 환경을 동시에 선택하면 안 된다.
 */

#if defined(LED_HEX_HOST_TEST) && \
    defined(LED_HEX_DE1_SOC_COMPUTER)

#error "Select only one LED/HEX environment."


#elif defined(LED_HEX_HOST_TEST)

/*
 * PC에는 실제 FPGA 하드웨어 레지스터가 없으므로
 * 일반 변수를 만들어 레지스터처럼 사용한다.
 *
 * static:
 * 해당 C 파일 내부에서만 접근 가능
 *
 * volatile:
 * 컴파일러가 메모리 접근을 임의로 생략하지 않도록 함
 */

static volatile uint32_t s_mock_ledr;
static volatile uint32_t s_mock_hex30;
static volatile uint32_t s_mock_hex54;

/* 가상 레지스터 변수의 주소를 포인터로 사용 */
#define LEDR_REG  (&s_mock_ledr)
#define HEX30_REG (&s_mock_hex30)
#define HEX54_REG (&s_mock_hex54)

/* 단위 테스트에서 현재 LED 출력값 확인 */
uint32_t led_hex_test_read_ledr(void)
{
    return s_mock_ledr;
}

/* 단위 테스트에서 HEX0~3 출력값 확인 */
uint32_t led_hex_test_read_hex30(void)
{
    return s_mock_hex30;
}

/* 단위 테스트에서 HEX4~5 출력값 확인 */
uint32_t led_hex_test_read_hex54(void)
{
    return s_mock_hex54;
}


#elif defined(LED_HEX_DE1_SOC_COMPUTER)

/*
 * [시험 대비] 실제 LED 레지스터 선언 위치
 *
 * DE1-SoC LEDR 레지스터 시작 주소:
 * 0xFF200000
 *
 * bit 0 = LEDR0
 * bit 1 = LEDR1
 * ...
 * bit 9 = LEDR9
 *
 * 각 비트가 1이면 해당 LED가 켜진다.
 *
 * uintptr_t:
 * 정수 형태의 메모리 주소를 포인터로 변환하기 위한 자료형
 *
 * volatile uint32_t *:
 * 32비트 하드웨어 레지스터를 가리키는 포인터
 */
#define LEDR_REG \
    ((volatile uint32_t *)(uintptr_t)0xFF200000U)

/*
 * HEX0~HEX3 출력 레지스터
 *
 * bit  0~7  : HEX0
 * bit  8~15 : HEX1
 * bit 16~23 : HEX2
 * bit 24~31 : HEX3
 */
#define HEX30_REG \
    ((volatile uint32_t *)(uintptr_t)0xFF200020U)

/*
 * HEX4~HEX5 출력 레지스터
 *
 * bit 0~7  : HEX4
 * bit 8~15 : HEX5
 */
#define HEX54_REG \
    ((volatile uint32_t *)(uintptr_t)0xFF200030U)

#else

/* 실행 환경을 지정하지 않은 경우 컴파일 오류 */
#error "Select LED/HEX execution environment."

#endif


/* ==================================================
 * 2. LED 및 7-Segment 출력 설정
 * ================================================== */

/*
 * LEDR0~9 전체 점등 비트마스크
 *
 * 0x3FF = 1023
 *       = 0b1111111111
 *
 * 하위 10개 비트가 모두 1이므로
 * LEDR0~9 전체가 켜진다.
 */
#define ALL_LEDS_MASK 0x3FFU


/*
 * [시험 대비] 7-Segment 숫자 패턴
 *
 * bit 0: a (상단)
 * bit 1: b (오른쪽 위)
 * bit 2: c (오른쪽 아래)
 * bit 3: d (하단)
 * bit 4: e (왼쪽 아래)
 * bit 5: f (왼쪽 위)
 * bit 6: g (가운데)
 *
 * 기존 이벤트 분류 코드:
 *
 * 0: NONE
 * 1: SHOCK
 * 2: SOUND
 * 3: LIGHT
 * 4: MULTIPLE
 *
 * 따라서 원본 코드는 0~4까지만 정의한다.
 */
static const uint8_t s_seven_segment[5] = {
    0x3FU,  /* 숫자 0 */
    0x06U,  /* 숫자 1 */
    0x5BU,  /* 숫자 2 */
    0x4FU,  /* 숫자 3 */
    0x66U   /* 숫자 4 */
};


/* ==================================================
 * 3. 일반 이벤트 LED 상태 변수
 * ================================================== */

/*
 * 현재 LED에 표시하고 있는 이벤트 플래그
 *
 * EVENT_NONE  = 0
 * EVENT_SHOCK = 1 = 001
 * EVENT_SOUND = 2 = 010
 * EVENT_LIGHT = 4 = 100
 *
 * 복합 이벤트는 OR 연산으로 조합한다.
 *
 * SHOCK + SOUND = 3 = 011
 * SHOCK + LIGHT = 5 = 101
 * SOUND + LIGHT = 6 = 110
 * ALL           = 7 = 111
 */
static uint8_t s_active_flags;

/*
 * 현재 LED 점멸 상태
 *
 * true  : LED ON 구간
 * false : LED OFF 구간
 */
static bool s_led_is_on;

/*
 * 점멸 기준시간이 설정되었는지 확인
 *
 * false:
 * 새로운 이벤트가 발생했거나 점멸 시작 전
 *
 * true:
 * 점멸 시작 시간이 이미 설정됨
 */
static bool s_time_initialized;

/*
 * 마지막으로 LED 점멸 상태를 변경한 시각
 *
 * 시스템 타이머의 ms 단위를 사용한다.
 */
static uint32_t s_last_toggle_ms;


// 11번 변경부분 ① 시작

/*
 * 일반 이벤트 LED의 현재 점멸 간격
 *
 * 기존 LED_BLINK_INTERVAL_MS는 매크로이므로
 * 프로그램 실행 중 값을 변경할 수 없다.
 *
 * 따라서 변경 가능한 변수를 별도로 선언한다.
 *
 * 초기값: LED_BLINK_INTERVAL_MS = 250ms
 *
 * KEY2: 점멸 간격을 절반으로 감소
 * KEY3: 점멸 간격을 2배로 증가
 *
 * 최소 점멸 간격: 50ms
 * 최대 점멸 간격: 2000ms
 *
 * 주의:
 * 실제 보드 환경을 지정하는 #elif 내부가 아니라
 * #endif 이후의 공통 영역에 선언해야 한다.
 */
static uint32_t s_blink_interval_ms =
    LED_BLINK_INTERVAL_MS;

// 11번 변경부분 ① 끝


/* ==================================================
 * 4. 초기 측정 완료 LED 알림 상태
 * ================================================== */

/*
 * 초기 센서 보정 완료 LED 알림 진행 여부
 *
 * true이면 일반 이벤트 LED보다
 * 초기 준비 완료 LED 알림이 우선한다.
 */
static bool s_ready_active;

/*
 * 초기 준비 완료 LED 알림이 모두 끝났는지 확인
 *
 * main.c는 이 값을 확인하여
 * 다음 시작 단계로 이동할 수 있다.
 */
static bool s_ready_complete;

/* 초기 LED 알림 시작 시각 */
static uint32_t s_ready_start_ms;

/*
 * 초기 LED 점멸의 현재 구간 번호
 *
 * phase 0: ON
 * phase 1: OFF
 * phase 2: ON
 * phase 3: OFF
 * phase 4: ON
 * phase 5: OFF
 *
 * 총 3회 점멸
 */
static uint32_t s_ready_phase;


/* ==================================================
 * 5. HEX 출력 함수
 * ==================================================
 *
 * 이벤트 분류 코드를 HEX1~HEX0에 출력한다.
 *
 * 11번 문제는 LED 점멸 속도 변경 문제이므로
 * 이 함수는 기존 코드를 그대로 유지한다.
 */

static void write_hex_code(uint8_t display_code)
{
    /*
     * 배열 인덱스의 유효 범위를 검사한다.
     *
     * DISPLAY_MULTIPLE = 4
     *
     * 현재 배열에는 숫자 0~4만 존재하므로
     * 4보다 큰 값은 잘못된 코드로 처리한다.
     */
    if (display_code > DISPLAY_MULTIPLE)
    {
        display_code = DISPLAY_NONE;
    }

    /*
     * HEX1에 숫자 0 출력
     * HEX0에 이벤트 분류 코드 출력
     *
     * 예: display_code = 2
     * 최종 화면: 02
     *
     * 상위 비트가 0이므로 HEX2~3은 OFF
     */
    *HEX30_REG =
        ((uint32_t)s_seven_segment[0] << 8) |
        (uint32_t)s_seven_segment[display_code];

    /* 사용하지 않는 HEX4~5는 모두 끈다. */
    *HEX54_REG = 0U;
}


/* ==================================================
 * 6. 일반 이벤트 LED 출력 함수
 * ==================================================
 *
 * 현재 LED 상태를 실제 하드웨어에 출력한다.
 *
 * 11번 문제에서는 점멸 시간만 변경하므로
 * 이 함수는 기존 코드를 그대로 유지한다.
 */

static void write_leds(void)
{
    /*
     * 현재 LED 점멸 상태가 ON이면
     * 이벤트 플래그를 그대로 레지스터에 기록한다.
     *
     * 예:
     * s_active_flags = 1 -> LED0 ON
     * s_active_flags = 2 -> LED1 ON
     * s_active_flags = 4 -> LED2 ON
     * s_active_flags = 3 -> LED0, LED1 ON
     *
     * 이벤트 플래그와 LED 비트 위치가 일치하므로
     * 별도의 변환 연산이 필요하지 않다.
     */
    if (s_led_is_on)
    {
        *LEDR_REG = (uint32_t)s_active_flags;
    }
    else
    {
        /* 점멸 OFF 구간에서는 모든 LED 끄기 */
        *LEDR_REG = 0U;
    }
}


/* ==================================================
 * 7. LED / HEX 모듈 초기화
 * ==================================================
 *
 * main.c에서 시스템 시작 시 호출한다.
 */

void led_hex_init(void)
{
    /* 현재 표시할 이벤트 없음 */
    s_active_flags = EVENT_NONE;

    /* 일반 이벤트 LED OFF */
    s_led_is_on = false;

    /* 아직 점멸 기준시간이 설정되지 않음 */
    s_time_initialized = false;

    /* 마지막 LED 점멸 시각 초기화 */
    s_last_toggle_ms = 0U;


    // 11번 변경부분 ② 시작

    /*
     * 시스템 초기화 시 기본 점멸 간격으로 복원한다.
     *
     * LED_BLINK_INTERVAL_MS = 250ms
     *
     * ON 250ms + OFF 250ms
     * 전체 점멸 주기 = 500ms
     */
    s_blink_interval_ms = LED_BLINK_INTERVAL_MS;

    // 11번 변경부분 ② 끝


    /* 초기 준비 완료 알림 진행 상태 초기화 */
    s_ready_active = false;

    /* 아직 준비 완료 알림이 끝나지 않음 */
    s_ready_complete = false;

    /* 초기 LED 알림 시작 시각 초기화 */
    s_ready_start_ms = 0U;

    /* 초기 LED 점멸 구간 번호 초기화 */
    s_ready_phase = 0U;

    /*
     * 현재 s_led_is_on이 false이므로
     * write_leds()는 전체 LED를 끈다.
     */
    write_leds();

    /*
     * DISPLAY_NONE은 0이므로
     * HEX1~0에 00을 표시한다.
     */
    write_hex_code(DISPLAY_NONE);
}


/* ==================================================
 * 8. 초기 센서 측정 완료 LED 알림 시작
 * ==================================================
 *
 * 초기 센서 평균값 계산이 끝나면 호출한다.
 *
 * 원본 알림 방식:
 * LEDR0~9 전체를 3회 점멸
 *
 * 150ms ON + 150ms OFF = 300ms
 * 300ms * 3회 = 총 900ms
 *
 * 11번 문제는 일반 이벤트 LED 점멸만 변경하므로
 * 초기 준비 완료 LED 속도는 기존대로 유지한다.
 */

void led_hex_ready_start(uint32_t timestamp_ms)
{
    /* 이전 일반 이벤트 LED와 HEX 표시 제거 */
    led_hex_clear();

    /* 준비 완료 알림 시작 */
    s_ready_active = true;

    /* 아직 알림이 완료되지 않음 */
    s_ready_complete = false;

    /* 준비 완료 알림 시작 시각 저장 */
    s_ready_start_ms = timestamp_ms;

    /* 첫 번째 ON 구간부터 시작 */
    s_ready_phase = 0U;

    /*
     * LEDR0~9 전체를 즉시 켠다.
     *
     * 이후 led_hex_update()에서
     * 시간에 따라 ON/OFF 상태를 변경한다.
     */
    *LEDR_REG = ALL_LEDS_MASK;
}


/* ==================================================
 * 9. 초기 준비 완료 LED 알림 종료 확인
 * ================================================== */

bool led_hex_ready_is_complete(void)
{
    /*
     * true이면 초기 준비 완료 LED 알림 종료
     * false이면 아직 알림 진행 중이거나 시작 전
     */
    return s_ready_complete;
}


/* ==================================================
 * 10. 이벤트 발생 시 LED / HEX 표시
 * ==================================================
 *
 * main.c에서 이벤트가 발생했을 때 호출한다.
 *
 * event_flags:
 * 실제 센서 이벤트의 비트마스크
 */

void led_hex_show(uint8_t event_flags)
{
    /*
     * 유효한 이벤트 플래그만 결합한다.
     *
     * 001 | 010 | 100 = 111
     * valid_mask = 7
     */
    const uint8_t valid_mask =
        (uint8_t)(
            EVENT_SHOCK |
            EVENT_SOUND |
            EVENT_LIGHT
        );

    /*
     * AND 연산을 통해 유효한 하위 이벤트 비트만
     * 남기고 나머지 잘못된 비트는 제거한다.
     */
    const uint8_t flags =
        (uint8_t)(event_flags & valid_mask);

    /*
     * 초기 준비 완료 LED 알림이 진행 중이면
     * 일반 이벤트 표시를 실행하지 않는다.
     */
    if (s_ready_active)
    {
        return;
    }

    /*
     * 유효한 이벤트 플래그가 하나도 없으면
     * 기존 LED 및 HEX 표시를 초기화한다.
     */
    if (flags == EVENT_NONE)
    {
        led_hex_clear();
        return;
    }

    /*
     * 새로운 이벤트 종류가 발생했는지 확인한다.
     *
     * 기존 SHOCK(1)
     * 새로운 SHOCK + SOUND(3)
     *
     * 플래그가 변경되었으므로
     * LED 점멸을 처음부터 다시 시작한다.
     *
     * 같은 플래그가 다시 전달되면
     * 기존 점멸 타이밍을 유지한다.
     */
    if (flags != s_active_flags)
    {
        /* 현재 표시할 이벤트 플래그 저장 */
        s_active_flags = flags;

        /* 새로운 이벤트 LED를 즉시 ON */
        s_led_is_on = true;

        /*
         * 다음 led_hex_update()에서
         * 점멸 시작 기준시간을 다시 설정하도록 함
         */
        s_time_initialized = false;
    }

    /* 현재 이벤트 LED 상태를 하드웨어에 출력 */
    write_leds();

    /*
     * 기존 HEX 이벤트 번호 출력
     *
     * SHOCK(1) -> 1
     * SOUND(2) -> 2
     * LIGHT(4) -> 3
     * MULTIPLE(3, 5, 6, 7) -> 4
     *
     * 11번 문제에서는 HEX 출력 방식은 유지한다.
     */
    write_hex_code(event_classify(flags));
}


/* ==================================================
 * 11. LED 점멸 시간 갱신
 * ==================================================
 *
 * main.c의 while(1)에서 반복 호출한다.
 *
 * timestamp_ms:
 * 현재 시스템 시간(ms)
 *
 * delay()로 기다리지 않고 경과시간을 검사하므로
 * LED가 점멸하는 중에도 센서 측정과 KEY 입력,
 * VGA 갱신, 오디오 출력이 계속 가능하다.
 */

void led_hex_update(uint32_t timestamp_ms)
{
    /* ==============================================
     * A. 초기 측정 완료 LED 알림
     * ==============================================
     *
     * 이 부분은 11번 문제에서 수정하지 않는다.
     *
     * READY_LED_BLINK_INTERVAL_MS:
     * 초기 준비 완료 LED 점멸 간격
     *
     * s_blink_interval_ms:
     * 일반 이벤트 LED 점멸 간격
     *
     * 두 종류의 점멸 간격은 서로 독립적이다.
     */

    /*
     * 초기 준비 완료 LED 알림이 활성화되어 있으면
     * 일반 이벤트 LED 처리보다 우선 실행한다.
     */
    if (s_ready_active)
    {
        /*
         * 초기 알림 시작 이후 경과시간 계산
         *
         * unsigned 빼기 연산을 사용하여
         * 타이머 값이 오버플로하는 경우도 고려한다.
         */
        const uint32_t elapsed =
            timestamp_ms - s_ready_start_ms;

        /*
         * 전체 준비 완료 LED 알림 시간
         *
         * ON과 OFF가 각각 한 구간이므로 2를 곱한다.
         *
         * 기본 설정:
         * 2 * 150ms * 3회 = 900ms
         */
        const uint32_t total_duration =
            2U *
            READY_LED_BLINK_INTERVAL_MS *
            READY_LED_BLINK_COUNT;

        /*
         * 전체 알림 시간이 끝났는지 확인
         */
        if (elapsed >= total_duration)
        {
            /* 초기 알림 종료 후 LED 전체 OFF */
            *LEDR_REG = 0U;

            /* 초기 LED 알림 진행 상태 해제 */
            s_ready_active = false;

            /* 초기 LED 알림 완료 표시 */
            s_ready_complete = true;

            /*
             * 이번 update에서는
             * 일반 이벤트 LED 처리 없이 종료
             */
            return;
        }

        /*
         * 현재 몇 번째 점멸 구간인지 계산
         *
         * 기본 간격 150ms:
         *
         *   0~149ms: phase 0
         * 150~299ms: phase 1
         * 300~449ms: phase 2
         * 450~599ms: phase 3
         * 600~749ms: phase 4
         * 750~899ms: phase 5
         */
        const uint32_t phase =
            elapsed / READY_LED_BLINK_INTERVAL_MS;

        /*
         * 점멸 구간이 변경된 경우에만
         * 실제 레지스터를 갱신한다.
         */
        if (phase != s_ready_phase)
        {
            /* 현재 점멸 구간 저장 */
            s_ready_phase = phase;

            /*
             * phase & 1U:
             * phase의 가장 오른쪽 비트만 확인
             *
             * 짝수: 최하위 비트 0
             * 홀수: 최하위 비트 1
             *
             * 짝수 구간에서는 ON
             * 홀수 구간에서는 OFF
             */
            if ((phase & 1U) == 0U)
            {
                *LEDR_REG = ALL_LEDS_MASK;
            }
            else
            {
                *LEDR_REG = 0U;
            }
        }

        /*
         * 초기 LED 알림이 진행 중이므로
         * 아래 일반 이벤트 LED 처리를 건너뛴다.
         */
        return;
    }


    /* ==============================================
     * B. 일반 이벤트 LED 점멸
     * ==============================================
     *
     * [11번 문제 핵심 수정 위치]
     *
     * 아래 점멸 시간 계산에서 사용하던
     * LED_BLINK_INTERVAL_MS를
     * s_blink_interval_ms로 변경한다.
     *
     * 총 3곳을 변경해야 한다.
     */

    /*
     * 현재 표시할 이벤트가 없다면
     * LED 점멸 처리를 수행하지 않는다.
     */
    if (s_active_flags == EVENT_NONE)
    {
        return;
    }

    /*
     * 새로운 이벤트가 발생했거나
     * 버튼으로 점멸 속도를 변경한 경우
     * 현재 시간을 새로운 기준시간으로 설정한다.
     *
     * led_hex_speed_up()과 led_hex_speed_down()에서
     * s_time_initialized를 false로 변경하므로
     * 버튼 입력 후에도 새로운 기준시간을 사용한다.
     */
    if (!s_time_initialized)
    {
        s_last_toggle_ms = timestamp_ms;
        s_time_initialized = true;

        /*
         * 최초 호출에서는 기준시간만 설정한다.
         *
         * LED는 led_hex_show()에서 이미 ON 상태이다.
         * 속도 변경 직후에는 기존 ON/OFF 상태를 유지한다.
         */
        return;
    }

    /* 마지막 점멸 이후 경과한 시간 */
    const uint32_t elapsed =
        timestamp_ms - s_last_toggle_ms;


    // 11번 변경부분 ③ 시작
    // 첫 번째 상수 변경

    /*
     * 지정된 LED 점멸 간격에 도달했는지 확인한다.
     *
     * 기존에는 250ms라는 고정값을 사용했다.
     *
     * 이제는 버튼으로 변경할 수 있는
     * s_blink_interval_ms를 사용한다.
     *
     * 예:
     *
     * 기본값: 250ms
     * KEY2 입력 후: 125ms
     * KEY3 입력 후: 500ms
     *
     * 위 예시는 각각 기본값에서 한 번 누른 경우이다.
     */

    // 기존 코드:
    // if (elapsed < LED_BLINK_INTERVAL_MS)

    if (elapsed < s_blink_interval_ms)
    {
        return;
    }

    // 11번 변경부분 ③ 끝


    // 11번 변경부분 ④ 시작
    // 두 번째 상수 변경

    /*
     * 경과시간 동안 몇 번의 점멸 구간이
     * 지나갔는지 계산한다.
     *
     * 기본 속도일 때:
     * elapsed = 750ms
     * interval = 250ms
     * periods = 750 / 250 = 3
     *
     * 2배 빠른 속도일 때:
     * elapsed = 750ms
     * interval = 125ms
     * periods = 750 / 125 = 6
     *
     * 점멸 간격이 짧아졌으므로
     * 같은 시간 동안 더 많이 점멸한다.
     */

    // 기존 코드:
    // const uint32_t periods =
    //     elapsed / LED_BLINK_INTERVAL_MS;

    const uint32_t periods =
        elapsed / s_blink_interval_ms;

    // 11번 변경부분 ④ 끝


    // 11번 변경부분 ⑤ 시작
    // 세 번째 상수 변경

    /*
     * 지나간 점멸 구간만큼 기준시간을 증가시킨다.
     *
     * 변경된 점멸 간격을 사용해야
     * 실제 점멸 속도와 기준시간이 일치한다.
     *
     * timestamp_ms를 그대로 대입하지 않는 이유:
     * 처리 지연으로 인한 시간 오차가
     * 계속 누적되는 것을 줄이기 위해서이다.
     */

    // 기존 코드:
    // s_last_toggle_ms +=
    //     periods * LED_BLINK_INTERVAL_MS;

    s_last_toggle_ms +=
        periods * s_blink_interval_ms;

    // 11번 변경부분 ⑤ 끝


    /*
     * 홀수 번 반전하면 현재 상태와 반대가 되고
     * 짝수 번 반전하면 원래 상태와 같아진다.
     *
     * 따라서 홀수 구간이 지나갔을 때만
     * 실제 LED 상태를 반전하면 된다.
     *
     * 이 부분은 기존 코드를 그대로 유지한다.
     */
    if ((periods & 1U) != 0U)
    {
        /*
         * true -> false
         * false -> true
         *
         * 논리 NOT 연산으로 ON/OFF 상태 반전
         */
        s_led_is_on = !s_led_is_on;

        /* 변경된 LED 상태를 하드웨어에 기록 */
        write_leds();
    }
}


/* ==================================================
 * 12. 버튼을 이용한 LED 점멸 속도 조절
 * ==================================================
 *
 * 11번 문제에서 새롭게 추가하는 함수이다.
 *
 * KEY2: led_hex_speed_up()
 * KEY3: led_hex_speed_down()
 *
 * main.c에서 해당 버튼 입력을 확인한 뒤
 * 이 함수들을 호출하도록 수정한다.
 */


// 11번 변경부분 ⑥ 시작

/*
 * LED 점멸 속도를 2배 증가시키는 함수
 *
 * 점멸 속도를 증가시키려면
 * 점멸 간격은 반대로 감소시켜야 한다.
 *
 * 기본값: 250ms
 *
 * KEY2 1회: 250 / 2 = 125ms
 * KEY2 2회: 125 / 2 = 62ms
 * KEY2 3회: 62 / 2 = 31ms
 *
 * 단, 최소값이 50ms이므로
 * 실제 세 번째 입력에서는 50ms로 제한한다.
 */

void led_hex_speed_up(void)
{
    /*
     * 현재 점멸 간격이 최소값보다 큰 경우에만
     * 속도를 증가시킨다.
     *
     * 계속 나누어서 점멸 간격이 0이 되면
     * led_hex_update()의 나눗셈 연산에서
     * 문제가 발생할 수 있다.
     */
    if (s_blink_interval_ms > 50U)
    {
        /*
         * 점멸 간격을 절반으로 감소시킨다.
         *
         * 예:
         * 250ms -> 125ms
         *
         * 기존 ON/OFF 각각 250ms에서
         * ON/OFF 각각 125ms로 변경된다.
         */
        s_blink_interval_ms /= 2U;

        /*
         * 계산 결과가 50ms보다 작으면
         * 최소값인 50ms로 제한한다.
         *
         * 예:
         * 62ms / 2 = 31ms
         * 최종값은 50ms
         */
        if (s_blink_interval_ms < 50U)
        {
            s_blink_interval_ms = 50U;
        }

        /*
         * 기존 점멸 기준시간을 그대로 사용하지 않고
         * 다음 led_hex_update()에서
         * 새로운 기준시간을 설정하도록 한다.
         */
        s_time_initialized = false;
    }
}

// 11번 변경부분 ⑥ 끝


// 11번 변경부분 ⑦ 시작

/*
 * LED 점멸 속도를 절반으로 감소시키는 함수
 *
 * 점멸 속도를 느리게 하려면
 * 점멸 간격을 증가시켜야 한다.
 *
 * 기본값: 250ms
 *
 * KEY3 1회: 250 * 2 = 500ms
 * KEY3 2회: 500 * 2 = 1000ms
 * KEY3 3회: 1000 * 2 = 2000ms
 *
 * 이후에는 최대값인 2000ms를 유지한다.
 */

void led_hex_speed_down(void)
{
    /*
     * 현재 점멸 간격이 최대값보다 작은 경우에만
     * 점멸 속도를 감소시킨다.
     */
    if (s_blink_interval_ms < 2000U)
    {
        /*
         * 점멸 간격을 2배 증가시킨다.
         *
         * 예:
         * 250ms -> 500ms
         *
         * LED를 켜고 끄는 시간이 길어지므로
         * 점멸 속도가 느려진다.
         */
        s_blink_interval_ms *= 2U;

        /*
         * 계산 결과가 최대값을 초과하면
         * 2000ms로 제한한다.
         *
         * 예:
         * 1600ms * 2 = 3200ms
         * 최종값은 2000ms
         */
        if (s_blink_interval_ms > 2000U)
        {
            s_blink_interval_ms = 2000U;
        }

        /*
         * 변경된 점멸 속도를 적용하기 위해
         * 다음 led_hex_update()에서
         * 새로운 기준시간을 설정한다.
         */
        s_time_initialized = false;
    }
}

// 11번 변경부분 ⑦ 끝


/* ==================================================
 * 13. LED / HEX 이벤트 표시 초기화
 * ==================================================
 *
 * 주로 KEY1 입력 시 main.c에서 호출한다.
 *
 * 주의:
 * 이 함수는 LED와 HEX 표시만 초기화한다.
 * Event History와 Event Record는 삭제하지 않는다.
 *
 * 11번 문제에서는 사용자가 변경한 점멸 속도를
 * 계속 유지해야 하므로
 * s_blink_interval_ms는 초기화하지 않는다.
 */

void led_hex_clear(void)
{
    /* 현재 표시하는 이벤트 플래그 제거 */
    s_active_flags = EVENT_NONE;

    /* 일반 이벤트 LED OFF 상태 설정 */
    s_led_is_on = false;

    /* 점멸 시간 초기화 */
    s_time_initialized = false;
    s_last_toggle_ms = 0U;

    /*
     * 초기 준비 완료 LED 알림이 진행 중인 경우
     * 일반 LED를 초기화하더라도
     * 초기 알림의 전체 LED 점멸은 방해하지 않는다.
     */
    if (!s_ready_active)
    {
        /* 일반 이벤트 LED 전체 OFF */
        write_leds();
    }

    /* HEX1~0에 00 표시 */
    write_hex_code(DISPLAY_NONE);
}



//led_hex.h 추가
/*
 * LED 점멸 속도 2배 증가
 * 점멸 간격을 절반으로 감소
 */
//void led_hex_speed_up(void);

/*
 * LED 점멸 속도 1/2배 감소
 * 점멸 간격을 2배로 증가
 */
//void led_hex_speed_down(void);


//main.c
//key2
//검색어: if ((keys & KEY_EVENT_VIEW_LIVE) != 0U)

// 11번 변경부분 - KEY2

/*
 * KEY2를 누를 때마다
 * LED 점멸 속도를 2배 증가시킨다.
 */
//if ((keys & KEY_EVENT_VIEW_LIVE) != 0U)
//{
    /* LED 점멸 간격을 절반으로 감소 */
//    led_hex_speed_up();

    /* UART에 버튼 실행 결과 출력 */
//    uart_print("[KEY2] LED speed up\n");
//}

//key3
//검색어: if ((keys & KEY_EVENT_VIEW_HISTORY) != 0U)
// 11번 변경부분 - KEY3

/*
 * KEY3를 누를 때마다
 * LED 점멸 속도를 절반으로 감소시킨다.
 */
//if ((keys & KEY_EVENT_VIEW_HISTORY) != 0U)
//{
    /* LED 점멸 간격을 2배로 증가 */
//    led_hex_speed_down();

    /* UART에 버튼 실행 결과 출력 */
//    uart_print("[KEY3] LED speed down\n");
//}
