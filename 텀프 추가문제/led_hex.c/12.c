
#include "../../include/led_hex.h"
#include "../../include/event_classifier.h"
#include "../../include/project_types.h"
#include "../../include/system_config.h"
/* 위험 단계 자료형을 사용하기 위한 헤더 */
#include "../../include/risk_level.h"

/* main.c에서 전달받은 현재 위험 단계 */
static RiskLevel s_risk = RISK_NORMAL;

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
 *
 * [시험 대비]
 * 전체 LED 점멸 문제에 사용 가능
 */
#define ALL_LEDS_MASK 0x3FFU


/*
 * [시험 대비] 7-Segment 숫자 패턴
 *
 * 7-Segment의 각 비트는 다음에 대응한다.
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
 *
 * 실제 이벤트 플래그 0~7을 표시하려면
 * 숫자 5, 6, 7에 해당하는 패턴을 추가해야 한다.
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
 * [시험 대비]
 * HEX에 실제 이벤트 플래그 표시
 * HEX 출력 위치 변경
 * 숫자 출력 방식 변경
 * 위험 단계 또는 이벤트 횟수 출력
 *
 * 위와 같은 문제에서 수정할 핵심 함수이다.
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
     *
     * 배열 범위를 벗어나면 잘못된 메모리를
     * 읽을 수 있으므로 반드시 검사해야 한다.
     */
    if (display_code > DISPLAY_MULTIPLE)
    {
        display_code = DISPLAY_NONE;
    }

    /*
     * HEX1에 숫자 0 출력
     * HEX0에 이벤트 분류 코드 출력
     *
     * s_seven_segment[0] << 8:
     * 숫자 0의 패턴을 HEX1 위치로 이동
     *
     * s_seven_segment[display_code]:
     * 이벤트 코드에 해당하는 숫자를 HEX0에 배치
     *
     * OR 연산으로 두 HEX 패턴을 결합한다.
     *
     * 예: display_code = 2
     * HEX1 = 0
     * HEX0 = 2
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
 * [시험 대비]
 * LED 매핑 변경
 * 복합 이벤트 발생 시 전체 LED 점멸
 * 특정 LED만 켜기
 *
 * 이런 문제는 이 함수를 수정하면 된다.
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
 * [시험 대비]
 * 초기 LED 점멸 횟수 변경
 * 초기 LED 점멸 속도 변경
 * LED 순차 점등 기능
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
 *
 * [시험 대비]
 * LED와 HEX의 출력 방식을 변경하는 핵심 함수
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
     *
     * 초기 LED 전체 점멸과 일반 이벤트 LED가
     * 서로 충돌하지 않도록 하는 조건이다.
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
     * 예:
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
     * [시험 대비] 실제 플래그 대신 분류 코드 출력
     *
     * event_classify()를 호출하면:
     *
     * SHOCK(1) -> 1
     * SOUND(2) -> 2
     * LIGHT(4) -> 3
     * MULTIPLE(3, 5, 6, 7) -> 4
     *
     * 따라서 기존 HEX에는 01~04가 표시된다.
     *
     * 실제 플래그 번호를 표시하는 문제에서는
     * 이 호출과 7-Segment 배열 범위를 변경한다.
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
     * ============================================== */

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
         *
         * [시험 대비]
         * READY_LED_BLINK_INTERVAL_MS:
         * 초기 LED 점멸 간격
         *
         * READY_LED_BLINK_COUNT:
         * 초기 LED 점멸 횟수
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
         *
         * 같은 구간에서 불필요한 레지스터 기록 방지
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


    /*
    * 위험 단계가 정상 또는 이벤트가 없는 경우
    * 이벤트 LED를 모두 끈다.
    *
    * 초기 준비 완료 LED 처리 블록은
    * 이 코드보다 앞에 그대로 유지한다.
    */
    if (s_risk == RISK_NORMAL ||
        s_active_flags == EVENT_NONE)
    {
        s_led_is_on = false;
        s_time_initialized = false;

        write_leds();
        return;
    }

    /* 현재 위험 단계에 맞는 점멸 간격 선택 */
    uint32_t interval_ms;

    if (s_risk == RISK_DANGER)
    {
        /* 위험: 빠르게 점멸 */
        interval_ms = 125U;
    }
    else
    {
        /* 주의: 느리게 점멸 */
        interval_ms = 500U;
    }

    /*
    * 최초 이벤트 또는 위험 단계 변경 시
    * 현재 시간을 점멸 기준시간으로 사용한다.
    */
    if (!s_time_initialized)
    {
        s_last_toggle_ms = timestamp_ms;
        s_time_initialized = true;

        /* 위험 단계가 시작되면 LED 즉시 ON */
        s_led_is_on = true;
        write_leds();

        return;
    }

    /* 마지막 점멸 이후 경과시간 계산 */
    const uint32_t elapsed =
        timestamp_ms - s_last_toggle_ms;

    /* 아직 점멸할 시간이 아니면 유지 */
    if (elapsed < interval_ms)
    {
        return;
    }

    /* 경과한 점멸 구간 수 계산 */
    const uint32_t periods =
        elapsed / interval_ms;

    /* 점멸 기준시간을 실제 경과 구간만큼 이동 */
    s_last_toggle_ms += periods * interval_ms;

    /* 홀수 구간이 지났으면 ON/OFF 상태 반전 */
    if ((periods & 1U) != 0U)
    {
        s_led_is_on = !s_led_is_on;
        write_leds();
    }
}


/* ==================================================
 * 12. LED / HEX 이벤트 표시 초기화
 * ==================================================
 *
 * 주로 KEY1 입력 시 main.c에서 호출한다.
 *
 * 주의:
 * 이 함수는 LED와 HEX 표시만 초기화한다.
 * Event History와 Event Record는 삭제하지 않는다.
 *
 * History까지 삭제하는 문제에서는 main.c의
 * KEY1 처리 부분에 event_history_clear()를 추가한다.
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
void led_hex_set_risk(RiskLevel risk)
{
    /*
     * 위험 단계가 변경된 경우에만
     * 점멸 기준시간을 초기화한다.
     *
     * 매번 초기화하면 경과시간이 누적되지 않아
     * LED가 정상적으로 점멸하지 못한다.
     */
    if (s_risk != risk)
    {
        s_risk = risk;
        s_time_initialized = false;
    }
}




//led_hex.h
//#include "risk_level.h"

/* 현재 위험 단계를 LED 모듈에 전달 */
//void led_hex_set_risk(RiskLevel risk);

//main.c led_hex_update(now_ms); 바로 위에 추가
/* 마지막 센서 샘플에서 계산한 위험 단계 전달 */
//led_hex_set_risk(current_risk);

/* 위험 단계에 따른 LED 점멸 갱신 */
//led_hex_update(now_ms);