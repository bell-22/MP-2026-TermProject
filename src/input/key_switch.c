
#include "../../include/key_switch.h"
#include "../../include/system_config.h"

#include <stdbool.h>
#include <stdint.h>


/* ==================================================
 * 1. Nios II 인터럽트 제어 설정
 * ==================================================
 *
 * __nios2_arch__는 Nios II 환경에서 컴파일할 때
 * 정의되는 전처리 매크로이다.
 *
 * 실제 보드에서만 Nios II CPU의
 * 제어 레지스터 접근 기능을 사용한다.
 *
 * PC 단위 테스트에서는 해당 부분을 제외한다.
 */

#if defined(__nios2_arch__)

#include "../../include/nios2_ctrl_reg_macros.h"

#endif


/* ==================================================
 * 2. KEY 개수 및 상태 변수
 * ================================================== */

/*
 * DE1-SoC 보드의 Push Button 개수
 *
 * KEY0
 * KEY1
 * KEY2
 * KEY3
 */
#define KEY_COUNT 4U


/*
 * 아직 main.c에서 처리하지 않은 KEY 이벤트
 *
 * 8비트 자료형을 사용하며
 * 하위 4비트가 각 버튼에 대응한다.
 *
 * KEY0: 0001 = 1
 * KEY1: 0010 = 2
 * KEY2: 0100 = 4
 * KEY3: 1000 = 8
 *
 * 예:
 *
 * s_pending_events = 0b0101
 *
 * KEY0과 KEY2의 입력이 발생했으며
 * 아직 main.c에서 처리하지 않았다는 의미이다.
 *
 * volatile을 사용하는 이유:
 * 해당 변수는 Interrupt Service Routine(ISR)에서
 * 비동기적으로 변경될 수 있기 때문이다.
 *
 * 주의:
 * 비트마스크에는 버튼별 발생 여부만 저장한다.
 * 같은 버튼이 여러 번 눌렸다는 횟수나 순서는
 * 별도로 저장하지 않는다.
 */
static volatile uint8_t s_pending_events;


/*
 * 각 KEY의 마지막 유효 입력 시간
 *
 * s_last_key_ms[0]: KEY0의 마지막 입력 시각
 * s_last_key_ms[1]: KEY1의 마지막 입력 시각
 * s_last_key_ms[2]: KEY2의 마지막 입력 시각
 * s_last_key_ms[3]: KEY3의 마지막 입력 시각
 *
 * 디바운싱 시간 비교에 사용한다.
 *
 * [시험 대비]
 * 더블클릭 감지처럼 버튼 입력 사이의
 * 시간 간격을 검사하는 문제에서 중요한 변수이다.
 */
static uint32_t s_last_key_ms[KEY_COUNT];


/*
 * 각 KEY의 유효 입력 이력 존재 여부
 *
 * false:
 * 아직 해당 버튼이 한 번도 입력되지 않음
 *
 * true:
 * 해당 버튼의 이전 유효 입력 기록이 존재함
 *
 * 이 변수를 사용하는 이유:
 *
 * 시스템 실행 직후에는 s_last_key_ms가 0이다.
 * 만약 마지막 시각과 현재 시각만 비교하면
 * 실행 직후 50ms 안에 발생한 최초 버튼 입력이
 * 무시될 수 있다.
 *
 * 따라서 최초 입력은 시간 조건과 관계없이 허용한다.
 */
static bool s_seen_key[KEY_COUNT];


/* ==================================================
 * 3. KEY 입력 모듈 초기화
 * ==================================================
 *
 * main.c에서 시스템 초기화 시 호출한다.
 *
 * 실제 KEY 인터럽트를 활성화하기 전에
 * 호출해야 한다.
 */

void key_init(void)
{
    uint32_t i;

    /*
     * 아직 처리하지 않은 버튼 이벤트 없음
     *
     * KEY_EVENT_NONE = 0
     */
    s_pending_events = KEY_EVENT_NONE;

    /*
     * KEY0~KEY3의 상태를 각각 초기화한다.
     *
     * i = 0, 1, 2, 3 순서로 반복
     */
    for (i = 0U; i < KEY_COUNT; i++)
    {
        /* 해당 KEY의 마지막 입력 시각 초기화 */
        s_last_key_ms[i] = 0U;

        /* 해당 KEY의 이전 입력 기록 없음 */
        s_seen_key[i] = false;
    }
}


/* ==================================================
 * 4. KEY 인터럽트 이벤트 수신
 * ==================================================
 *
 * pressed_mask:
 * 인터럽트 처리부에서 전달한 KEY 입력 비트마스크
 *
 * timestamp_ms:
 * 버튼 이벤트가 발생한 현재 시스템 시간
 *
 * 이 함수에서는 실제 버튼 기능을 실행하지 않는다.
 *
 * 디바운싱을 수행한 뒤 유효한 입력을 저장하여
 * main.c가 나중에 처리할 수 있도록 한다.
 *
 * [시험 대비]
 * 버튼 입력 디바운싱 변경
 * 더블클릭 감지
 * 여러 버튼 입력 처리
 */

void key_irq_notify(uint8_t pressed_mask,
                    uint32_t timestamp_ms)
{
    uint32_t i;

    /*
     * 현재 프로젝트에서 사용 가능한
     * 모든 KEY 이벤트를 OR 연산으로 결합한다.
     *
     * KEY_EVENT_STOP         = 0001
     * KEY_EVENT_CLEAR        = 0010
     * KEY_EVENT_VIEW_LIVE    = 0100
     * KEY_EVENT_VIEW_HISTORY = 1000
     *
     * OR 결과 = 1111 = 15
     *
     * 하위 4비트만 유효한 버튼 입력이다.
     */
    const uint8_t valid_mask =
        (uint8_t)(
            KEY_EVENT_STOP |
            KEY_EVENT_CLEAR |
            KEY_EVENT_VIEW_LIVE |
            KEY_EVENT_VIEW_HISTORY
        );

    /*
     * 입력받은 pressed_mask에서
     * 유효한 버튼 비트만 남긴다.
     *
     * 예:
     * pressed_mask = 10110001
     * valid_mask   = 00001111
     *
     * AND 결과    = 00000001
     *
     * 즉, KEY0 입력만 남는다.
     */
    const uint8_t pressed =
        (uint8_t)(pressed_mask & valid_mask);


    /* ==============================================
     * A. KEY0~KEY3 각각 확인
     * ============================================== */

    for (i = 0U; i < KEY_COUNT; i++)
    {
        /*
         * 현재 검사할 KEY의 비트마스크 생성
         *
         * 1U << i
         *
         * i = 0: 0001 = KEY0
         * i = 1: 0010 = KEY1
         * i = 2: 0100 = KEY2
         * i = 3: 1000 = KEY3
         */
        const uint8_t key_bit =
            (uint8_t)(1U << i);

        /*
         * AND 연산으로 현재 검사하는 KEY의
         * 입력이 포함되어 있는지 확인한다.
         *
         * 결과가 0이면 해당 버튼 입력 없음
         *
         * continue를 실행하면 현재 반복의
         * 나머지 코드를 건너뛰고 다음 KEY를 검사한다.
         */
        if ((pressed & key_bit) == 0U)
        {
            continue;
        }


        /* ==========================================
         * B. 버튼 디바운싱
         * ==========================================
         *
         * 실제 버튼은 한 번 눌러도
         * 짧은 순간 여러 입력 신호가 발생할 수 있다.
         *
         * 이를 접점 바운스라고 한다.
         *
         * 따라서 동일 버튼의 유효 입력 사이에
         * 최소 시간 간격을 적용한다.
         *
         * KEY_DEBOUNCE_MS = 기본 50ms
         *
         * 다음 두 조건 중 하나라도 참이면
         * 정상 버튼 입력으로 인정한다.
         *
         * 조건 1:
         * 해당 버튼의 최초 입력
         *
         * 조건 2:
         * 마지막 유효 입력 이후 50ms 이상 경과
         *
         * ||는 논리 OR 연산이다.
         */

        if (!s_seen_key[i] ||
            (uint32_t)(
                timestamp_ms - s_last_key_ms[i]
            ) >= KEY_DEBOUNCE_MS)
        {
            /*
             * 정상적인 KEY 입력으로 인정되었으므로
             * pending 이벤트에 현재 KEY 비트를 추가한다.
             *
             * 대입만 하는 것이 아니라
             * 기존 이벤트와 OR 연산을 수행한다.
             *
             * 예:
             *
             * 기존 pending = 0001 (KEY0)
             * 새로운 입력   = 0100 (KEY2)
             *
             * OR 결과       = 0101
             *
             * 이전 KEY0 이벤트를 지우지 않고
             * 새로운 KEY2 이벤트도 함께 저장한다.
             */
            s_pending_events =
                (uint8_t)(
                    s_pending_events | key_bit
                );

            /*
             * 현재 유효한 버튼 입력 시각을 저장한다.
             *
             * 이후 동일 버튼의 디바운싱 검사에서
             * 기준시간으로 사용한다.
             */
            s_last_key_ms[i] = timestamp_ms;

            /*
             * 해당 버튼의 이전 입력 기록이
             * 존재한다는 상태를 저장한다.
             */
            s_seen_key[i] = true;
        }

        /*
         * 디바운싱 조건을 만족하지 않으면
         * 해당 KEY 입력은 무시한다.
         *
         * 마지막 유효 입력 시간도 갱신하지 않는다.
         */
    }
}


/* ==================================================
 * 5. main.c에서 KEY 이벤트 가져오기
 * ==================================================
 *
 * main.c의 while(1)에서 반복 호출한다.
 *
 * 예:
 *
 * uint8_t keys = key_take_events();
 *
 * if ((keys & KEY_EVENT_STOP) != 0U)
 * {
 *     alarm_stop();
 * }
 *
 * 이 함수는 누적된 버튼 입력을 반환하고
 * 내부 pending 변수를 초기화한다.
 */

uint8_t key_take_events(void)
{
    /* 이번에 main.c로 반환할 KEY 이벤트 */
    uint8_t events;


    /* ==============================================
     * A. 인터럽트 상태 저장 및 잠시 비활성화
     * ============================================== */

#if defined(__nios2_arch__)

    /* 현재 CPU Status Register 값을 저장할 변수 */
    uint32_t saved_status;

    /*
     * 현재 CPU 인터럽트 상태를 읽어 저장한다.
     *
     * 이벤트 처리가 끝나면 원래 상태를 복원해야 한다.
     */
    NIOS2_READ_STATUS(saved_status);

    /*
     * CPU Status Register의 bit 0을 0으로 변경한다.
     *
     * bit 0:
     * PIE(Processor Interrupt Enable)
     *
     * ~1U:
     * 11111111 ... 11111110
     *
     * AND 연산으로 bit 0만 0으로 만들고
     * 나머지 상태 비트는 유지한다.
     *
     * 이벤트 읽기와 초기화 사이에
     * 새로운 Interrupt가 실행되어
     * KEY 이벤트가 유실되는 것을 방지한다.
     */
    NIOS2_WRITE_STATUS(saved_status & ~1U);

#endif


    /* ==============================================
     * B. 누적 KEY 이벤트 읽기 및 초기화
     * ============================================== */

    /*
     * ISR에서 저장한 KEY 이벤트를
     * 지역변수 events에 복사한다.
     */
    events = s_pending_events;

    /*
     * 현재 이벤트는 main.c로 전달할 예정이므로
     * pending 변수를 초기화한다.
     *
     * 이 코드가 없다면 동일 버튼 이벤트를
     * 메인 루프에서 계속 처리하게 된다.
     *
     * 이 함수 호출 한 번에 누적 이벤트를 소비한다.
     */
    s_pending_events = KEY_EVENT_NONE;


    /* ==============================================
     * C. 기존 인터럽트 상태 복원
     * ============================================== */

#if defined(__nios2_arch__)

    /*
     * 인터럽트 차단 이전의 CPU 상태를 복원한다.
     *
     * 무조건 인터럽트를 활성화하는 것이 아니라
     * 원래 상태 그대로 복원해야 안전하다.
     */
    NIOS2_WRITE_STATUS(saved_status);

#endif


    /* ==============================================
     * D. main.c에 KEY 이벤트 반환
     * ============================================== */

    /*
     * main.c에서는 반환된 이벤트의 각 비트를
     * AND 연산으로 검사하여 버튼 기능을 수행한다.
     */
    return events;
}
