E-01. KEY0으로 센서 측정 Start/Stop ★
예상 문제: KEY0을 누르면 센서 측정을 중지하고 다시 누르면 센서 측정을 재개하시오. 측정 중지 상태에서도 VGA 및 버튼 입력은 정상 동작해야 한다.
수정 ① main() 내부 변수 추가
/*
 * 센서 측정 활성화 여부
 *
 * true  : 정상적으로 센서 샘플링 수행
 * false : 센서 샘플링 중지
 *
 * 최초에는 측정이 활성화된 상태로 시작한다.
 */
bool monitoring_enabled = true;


수정 ② 기존 KEY0 처리 블록 교체
if ((keys & KEY_EVENT_STOP) != 0U)
{
    /*
     * 초기 기준값 측정 및 준비 완료 LED 알림 중에는
     * Start/Stop 기능을 실행하지 않는다.
     */
    if (startup_state == STARTUP_MONITORING)
    {
        /*
         * 현재 측정 상태 반전
         * true -> false: STOP
         * false -> true: START
         */
        monitoring_enabled = !monitoring_enabled;

        if (monitoring_enabled)
        {
            /*
             * 이전 기준값은 유지하면서
             * 이벤트 감지 상태만 초기화한다.
             *
             * 연속 감지 횟수, 래치 및 쿨다운 정보가
             * 측정 중지 이전 상태로 남는 것을 방지한다.
             */
            event_detector_set_baseline(
                vibration_average,
                light_average,
                sound_average
            );

            /*
             * 위험도 판정 상태 초기화
             *
             * 중지된 시간이 이상 상태의 지속시간으로
             * 계산되는 것을 방지한다.
             */
            risk_level_set_baseline(
                vibration_average,
                light_average,
                sound_average
            );

            current_risk = RISK_NORMAL;

            uart_print("[KEY0] Monitoring START\n");
        }
        else
        {
            /* 측정 중지 시 출력 중인 경고음 제거 */
            alarm_stop();

            /* 이벤트 LED 및 HEX 초기화 */
            led_hex_clear();

            uart_print("[KEY0] Monitoring STOP\n");
        }
    }
}


수정 ③ 701행 부근 센서 샘플링 조건 변경
/*
 * timer_take_sample_tick()을 먼저 호출한다.
 *
 * 측정 중지 상태에서도 샘플링 요청은 소비하여
 * pending_samples가 계속 누적되는 것을 방지한다.
 *
 * 실제 센서 측정은 monitoring_enabled가
 * true인 경우에만 실행한다.
 */
if (timer_take_sample_tick() &&
    monitoring_enabled)
{
    /* 기존 센서 측정 및 이벤트 처리 코드 유지 */
}


동작 차이
기능	START	STOP
10ms 센서 샘플 생성	O	X
이벤트 감지	O	X
위험 단계 갱신	O	X
Ring Buffer 저장	O	X
History 저장	O	X
Event Record 수집	O	X
VGA 화면 선택	O	O
KEY 입력	O	O
시스템 타이머	O	O
Audio-in FIFO Polling	O	O

측정이 중지된 동안에는 VGA에 기존 Ring Buffer의 마지막 센서값이 계속 표시돼.
변형 A. 센서 측정은 유지하고 이벤트 감지만 중지
교수님이 센서 측정 자체를 중지하라고 하지 않고 이벤트 감지만 중지하라고 하면 샘플링 조건은 변경하지 않아.

대신 736행 부근을 변경해.
/*
 * 센서 측정 및 Ring Buffer 저장은 계속 수행한다.
 *
 * 모니터링 상태이고 감지 기능이 활성화되었을 때만
 * 이벤트 감지 및 위험도 계산 블록을 실행한다.
 */
else if (startup_state == STARTUP_MONITORING &&
         monitoring_enabled)
{
    /* 기존 B. Event Monitoring 코드 유지 */
}


현재 구조에서는 Record의 후속 샘플 수집도 이 블록 안에 있으므로 함께 중지돼. Record 수집은 계속해야 한다면 이벤트 감지 부분에만 조건을 적용해야 해.
변형 B. VGA에 STOPPED 상태 표시
vga.c 전역변수 추가.
/* 현재 센서 측정 활성화 상태 */
static bool s_monitoring_enabled = true;


함수 추가.
void vga_set_monitoring(bool enabled)
{
    /*
     * 측정 상태가 변경되었을 때만
     * 즉시 화면 갱신을 요청한다.
     */
    if (s_monitoring_enabled != enabled)
    {
        s_monitoring_enabled = enabled;
        s_have_update = false;
    }
}


live_update()의 UPTIME 출력 뒤에 추가.
/*
 * 실시간 화면 상단에 현재 측정 상태 출력
 * 기존 문자가 남지 않도록 text_field() 사용
 */
text_field(
    40U, 10U, 20U,
    s_monitoring_enabled
        ? "RUNNING"
        : "STOPPED"
);


vga.h에 추가.
#include <stdbool.h>

/* 측정 활성화 상태를 VGA 모듈에 전달 */
void vga_set_monitoring(bool enabled);


main.c의 KEY0 상태 반전 직후에 추가.
/* 변경된 측정 상태를 VGA에 전달 */
vga_set_monitoring(monitoring_enabled);


주의: E-01의 기본 구현은 측정 정지 전후의 Record와 Ring Buffer를 보존하는 방식이야. 정지 전후 데이터를 연속적인 10ms 샘플로 취급하면 안 된다는 조건이 있다면 진행 중인 Record 수집을 취소하고 Ring Buffer를 다시 채우는 처리도 필요해.

E-02. KEY1으로 History까지 초기화 ★
너희가 처음 예상했던 문제야. 실제 코드에 이미 삭제 함수가 있으므로 가장 간단하게 변경할 수 있는 유형이야.

main.c의 기존 KEY1 블록 전체 교체.
if ((keys & KEY_EVENT_CLEAR) != 0U)
{
    /* 현재 출력 중인 경고음 즉시 중단 */
    alarm_stop();

    /* 일반 이벤트 LED 및 HEX 초기화 */
    led_hex_clear();

    /*
     * 저장된 Event History 전체 초기화
     *
     * event_history_clear()는 내부의
     * history_head와 history_count를 0으로 설정한다.
     *
     * 초기 센서 기준값과 Ring Buffer는 유지한다.
     */
    event_history_clear();

    /*
     * 현재 History 화면을 보고 있다면
     * 즉시 화면 갱신을 요청한다.
     *
     * 갱신 후 STORED: 0 / 10으로 표시된다.
     */
    if (selected_screen == UI_SCREEN_HISTORY)
    {
        vga_set_screen(VGA_SCREEN_HISTORY);
    }

    uart_print("[KEY1] History cleared\n");
}


History를 지우기 위해 event_history.c의 저장 배열을 직접 수정할 필요는 없어.

E-03. KEY1으로 History와 Record 모두 초기화
main.c의 기존 KEY1 처리 블록 교체.
if ((keys & KEY_EVENT_CLEAR) != 0U)
{
    /* 기존 경고음 중지 */
    alarm_stop();

    /* LED 및 HEX 초기화 */
    led_hex_clear();

    /* 저장된 이벤트 History 전체 삭제 */
    event_history_clear();

    /* 이벤트 발생 전후의 상세 Record 삭제 */
    event_record_clear();

    /*
     * main.c가 관리하는 Record 수집 상태도 초기화한다.
     *
     * Record만 삭제하고 이 상태를 유지하면
     * 삭제된 기록의 후속 샘플 개수를 계산하거나
     * 기존 수집 상태를 계속 참조할 수 있다.
     */
    record_collecting = false;
    record_pre_count = 0U;
    record_post_count = 0U;

    /* History 화면이 선택되어 있다면 즉시 갱신 */
    if (selected_screen == UI_SCREEN_HISTORY)
    {
        vga_set_screen(VGA_SCREEN_HISTORY);
    }

    uart_print("[KEY1] History and Record cleared\n");
}


Ring Buffer까지 삭제하라는 조건이면 다음을 추가할 수 있어.
/*
 * 최근 500개의 센서 샘플 저장 영역 초기화
 *
 * 초기 평균값 자체는 별도의 변수에 저장되어 있으므로
 * 이 함수만 호출한다고 기준값이 변경되지는 않는다.
 */
ring_buffer_init();


다만 Ring Buffer를 삭제하면 이후 이벤트의 발생 전 5초 기록이 즉시 확보되지 않으므로, 교수님이 Ring Buffer 삭제를 요구하지 않았다면 유지하는 것이 좋아.
E-04. 버튼 기능 서로 교환
예상 문제: KEY0은 History까지 초기화하고, KEY1은 경고음만 중지하도록 기존 역할을 변경하시오.

main.c에서 처리하는 방법:
/*
 * KEY0의 역할을 전체 이벤트 초기화로 변경한다.
 * 매크로 이름과 실제 기능이 달라지므로 주의한다.
 */
if ((keys & KEY_EVENT_STOP) != 0U)
{
    alarm_stop();
    led_hex_clear();
    event_history_clear();

    uart_print("[KEY0] History cleared\n");
}

/* KEY1의 역할은 경고음 중지로 변경 */
if ((keys & KEY_EVENT_CLEAR) != 0U)
{
    alarm_stop();

    uart_print("[KEY1] Alarm stopped\n");
}


단순히 기존 KEY0과 KEY1의 역할만 서로 교환하는 문제라면 key_switch.h의 매크로 비트를 서로 바꾸는 방법도 있어.
/*
 * KEY1이 경고음 중지 이벤트를 전달하도록 변경
 */
#define KEY_EVENT_STOP (1U << 1)

/*
 * KEY0이 표시 초기화 이벤트를 전달하도록 변경
 */
#define KEY_EVENT_CLEAR (1U << 0)


매크로를 변경하는 방식에서는 main.c의 UART 안내 문구도 실제 버튼 번호에 맞게 수정해야 해.
E-05. 버튼 디바운싱 시간을 변경
system_config.h 수정.
/*
 * 동일 버튼의 입력이 인정되기 위한 최소 간격
 *
 * 기존: 50ms
 * 변경: 100ms
 */
#define KEY_DEBOUNCE_MS 100U


기존 key_irq_notify()는 아래 조건을 사용하고 있어.
/*
 * 최초 버튼 입력인 경우에는 바로 인정한다.
 *
 * 이전 입력이 존재한다면 마지막 유효 입력 이후
 * 지정된 디바운싱 시간이 지나야 인정한다.
 */
if (!s_seen_key[i] ||
    (uint32_t)(timestamp_ms - s_last_key_ms[i])
        >= KEY_DEBOUNCE_MS)
{
    /*
     * 현재 버튼 이벤트를 기존 이벤트에 추가
     *
     * OR 연산을 사용하므로 다른 버튼의 이벤트는
     * 지워지지 않고 유지된다.
     */
    s_pending_events =
        (uint8_t)(s_pending_events | key_bit);

    /* 마지막 유효 입력 시간 갱신 */
    s_last_key_ms[i] = timestamp_ms;

    /* 최초 입력 기록 완료 */
    s_seen_key[i] = true;
}


변형: 버튼마다 디바운싱 시간을 다르게 설정
key_switch.c 전역변수 추가.
/*
 * 각 버튼에 적용할 디바운싱 시간
 *
 * KEY0: 50ms
 * KEY1: 100ms
 * KEY2: 150ms
 * KEY3: 200ms
 */
static const uint32_t s_debounce_ms[KEY_COUNT] = {
    50U,
    100U,
    150U,
    200U
};


key_irq_notify()의 기존 조건 변경.
/*
 * 현재 검사하는 버튼 i에 해당하는
 * 개별 디바운싱 시간을 사용한다.
 */
if (!s_seen_key[i] ||
    (uint32_t)(timestamp_ms - s_last_key_ms[i])
        >= s_debounce_ms[i])
{
    /* 기존 이벤트 저장 및 시간 갱신 코드 유지 */
}



E-06. 더블클릭으로 특정 기능 실행 ★
Lab 6 PLUS에서 출제했던 유형이므로 우선적으로 준비해야 해.

예상 문제: KEY1을 한 번 누르면 LED/HEX를 초기화하고, 2초 이내에 두 번 누르면 History까지 초기화하시오.
main() 내부 변수 추가
/*
 * 첫 번째 클릭을 이미 받은 상태인지 여부
 *
 * false: 새로운 첫 번째 클릭 대기
 * true : 두 번째 클릭 대기
 */
bool key1_first_click = false;

/* 첫 번째 클릭이 발생한 시스템 시간 */
uint32_t key1_first_ms = 0U;


기존 KEY1 처리 블록 교체
if ((keys & KEY_EVENT_CLEAR) != 0U)
{
    /*
     * 단일 클릭에 해당하는 기존 기능은
     * 버튼을 누를 때마다 즉시 수행한다.
     */
    alarm_stop();
    led_hex_clear();

    /*
     * 다음 두 조건을 모두 만족하면 더블클릭
     *
     * 1. 이전에 첫 번째 클릭이 존재
     * 2. 첫 번째 클릭 이후 2000ms 이하 경과
     */
    if (key1_first_click &&
        (uint32_t)(now_ms - key1_first_ms)
            <= 2000U)
    {
        /*
         * 더블클릭 전용 기능
         * 저장된 History 전체 초기화
         */
        event_history_clear();

        /* History 화면을 보고 있다면 즉시 갱신 */
        if (selected_screen == UI_SCREEN_HISTORY)
        {
            vga_set_screen(VGA_SCREEN_HISTORY);
        }

        /*
         * 더블클릭 처리가 끝났으므로
         * 다음 입력은 새로운 첫 번째 클릭으로 처리
         */
        key1_first_click = false;

        uart_print("[KEY1] Double click: History cleared\n");
    }
    else
    {
        /*
         * 최초 클릭이거나 제한시간을 초과한 경우
         *
         * 현재 클릭을 새로운 첫 번째 클릭으로 저장한다.
         */
        key1_first_click = true;
        key1_first_ms = now_ms;

        uart_print("[KEY1] First click\n");
    }
}


첫 클릭과 두 번째 클릭 사이의 시간1.5초
0.1s
2s
4s





판정

더블클릭 성공

LED / HEX 초기화

실행

History 삭제

실행


다른 더블클릭 문제로 응용하는 방법
위 코드에서 더블클릭 성공 시 실행되는 부분만 변경하면 돼.
/* 더블클릭으로 경고음 활성화 상태 전환: B-09 필요 */
alarm_toggle_enabled();


/* 더블클릭으로 LED 점멸 속도 증가: C-11 필요 */
led_hex_speed_up();


/* 더블클릭으로 VGA 갱신 속도 증가: D-03 필요 */
vga_speed_up();


단일 클릭과 더블클릭을 완전히 배타적으로 실행하라는 문제라면 첫 클릭의 기능을 즉시 실행하면 안 돼. 2초 동안 두 번째 클릭을 기다린 뒤 단일 클릭인지 확정하는 별도의 처리가 필요해.

또한 기존 key_take_events()는 같은 버튼 입력 여러 개를 하나의 비트로 합칠 수 있으므로, 메인 루프가 장시간 지연되는 상황까지 정확히 처리하려면 key_irq_notify() 내부에서 클릭 시간을 비교하는 방식이 더 적합해.

E-07. Long Press로 특정 기능 실행 ★
Lab 7 PLUS에서 출제된 유형이야.

예상 문제: KEY1을 짧게 누르면 기존 기능을 실행하고 3초 이상 길게 누르면 History까지 초기화하시오.

기존 key_take_events()만으로는 버튼을 얼마나 오래 누르고 있는지 알 수 없어. 버튼의 현재 물리적 상태를 읽어야 해.
수정 ① main.c 상단에 KEY 레지스터 추가
/*
 * DE1-SoC Pushbutton Data Register
 *
 * Edge Capture Register:
 * 버튼 입력 이벤트 발생 여부 확인
 *
 * Data Register:
 * 현재 버튼이 눌려 있는지 확인
 */
#define KEY_DATA_REG \
    (*(volatile uint32_t *)(uintptr_t)0xFF200050U)

/*
 * 버튼의 입력 극성 설정
 *
 * 1: 버튼을 누르면 Data Register의 비트가 1
 * 0: 버튼을 누르면 Data Register의 비트가 0
 *
 * 현재 사용하는 FPGA 시스템에 맞게 확인한다.
 */
#define KEY_PRESSED_HIGH 1

/*
 * 현재 눌린 버튼의 비트마스크 반환
 * 반환값은 눌린 버튼이 항상 1이 되도록 통일한다.
 */
static uint32_t read_pressed_keys(void)
{
#if KEY_PRESSED_HIGH
    return KEY_DATA_REG & 0xFU;
#else
    return (~KEY_DATA_REG) & 0xFU;
#endif
}


수정 ② main() 변수 추가
/* KEY1을 현재 누르고 있는 상태인지 여부 */
bool key1_holding = false;

/* 현재 누르는 동안 Long Press를 처리했는지 여부 */
bool key1_long_done = false;

/* KEY1을 누르기 시작한 시각 */
uint32_t key1_start_ms = 0U;


수정 ③ 기존 KEY1 처리 블록 교체
/*
 * KEY1의 현재 물리적 입력 상태 확인
 *
 * KEY_EVENT_CLEAR는 bit1이므로
 * 해당 비트만 검사하면 된다.
 */
bool key1_pressed =
    (read_pressed_keys() & KEY_EVENT_CLEAR) != 0U;

/* KEY1을 현재 누르고 있는 경우 */
if (key1_pressed)
{
    /*
     * 이전 루프에서는 누르고 있지 않았다면
     * 새로운 버튼 누름이 시작된 것으로 판단한다.
     */
    if (!key1_holding)
    {
        key1_holding = true;

        /* 현재 누름의 Long Press 처리 기록 초기화 */
        key1_long_done = false;

        /* 버튼 누름 시작 시각 저장 */
        key1_start_ms = now_ms;
    }

    /*
     * 아직 Long Press를 실행하지 않았고
     * 버튼을 누른 지 3000ms 이상 경과한 경우
     */
    if (!key1_long_done &&
        (uint32_t)(now_ms - key1_start_ms)
            >= 3000U)
    {
        /* 기존 출력 초기화 기능 */
        alarm_stop();
        led_hex_clear();

        /* Long Press 전용 History 삭제 기능 */
        event_history_clear();

        /* History 화면 즉시 갱신 */
        if (selected_screen == UI_SCREEN_HISTORY)
        {
            vga_set_screen(VGA_SCREEN_HISTORY);
        }

        /*
         * 현재 누름에서는 Long Press를 처리했음을 기록
         *
         * 버튼을 계속 누르고 있어도
         * History가 반복적으로 삭제되지 않도록 한다.
         */
        key1_long_done = true;

        uart_print("[KEY1] Long press\n");
    }
}

/* KEY1에서 손을 뗀 경우 */
else
{
    /*
     * 이전 루프까지 버튼을 누르고 있었다면
     * 버튼 해제 시점으로 판단한다.
     */
    if (key1_holding)
    {
        /* 실제 버튼을 누른 시간 계산 */
        uint32_t held_ms =
            now_ms - key1_start_ms;

        /*
         * 아직 Long Press가 실행되지 않은 경우만
         * 버튼 해제 시점의 동작을 처리한다.
         */
        if (!key1_long_done)
        {
            /*
             * 메인 루프 처리 지연으로 인해
             * 3초 시점을 놓친 경우에도 Long Press 처리
             */
            if (held_ms >= 3000U)
            {
                alarm_stop();
                led_hex_clear();
                event_history_clear();

                if (selected_screen == UI_SCREEN_HISTORY)
                {
                    vga_set_screen(VGA_SCREEN_HISTORY);
                }
            }

            /*
             * 50ms 이상, 3초 미만 누른 경우
             * 일반적인 Short Press로 처리
             *
             * 너무 짧은 신호는 노이즈로 간주한다.
             */
            else if (held_ms >= KEY_DEBOUNCE_MS)
            {
                alarm_stop();
                led_hex_clear();

                uart_print("[KEY1] Short press\n");
            }
        }

        /* 다음 버튼 입력을 받을 수 있도록 초기화 */
        key1_holding = false;
        key1_long_done = false;
    }
}


버튼을 누른 시간	실행 결과
50ms 미만	무시
50ms~3초 미만	경고음 및 LED/HEX 초기화
3초 이상	History까지 초기화
3초 이후 계속 누름	추가 실행하지 않음

주의: 이 예제는 KEY1의 현재 상태를 Polling하는 시험용 구현이야. 누름·해제 신호 모두에 대한 완전한 디바운싱은 추가 구현이 필요해. 교수님이 기존 Lab 7과 동일하게 TIMER2 및 Interrupt 사용을 지정하면 그 조건까지 만족해야 해.

버튼의 실제 입력 극성은 첨부된 key_switch.c에 명시되어 있지 않으므로 보드에서 반드시 확인해야 해.
E-08. 두 버튼을 동시에 누르면 기능 실행
예상 문제: KEY0과 KEY1을 동시에 누르면 History와 Record를 모두 초기화하시오.
방법 1. 동일 메인 루프에서 받은 이벤트 검사
keys = key_take_events(); 바로 뒤에 추가.
/*
 * KEY0과 KEY1의 비트를 OR 연산으로 결합
 *
 * KEY0 = 0001
 * KEY1 = 0010
 * mask = 0011
 */
const uint8_t both_keys =
    KEY_EVENT_STOP | KEY_EVENT_CLEAR;

/*
 * 두 버튼 이벤트가 모두 포함되어 있는지 확인
 *
 * & 연산 결과가 both_keys와 같으면
 * 두 비트가 모두 1이라는 의미이다.
 */
if ((keys & both_keys) == both_keys)
{
    /* 경고 및 표시 초기화 */
    alarm_stop();
    led_hex_clear();

    /* 저장된 데이터 전체 초기화 */
    event_history_clear();
    event_record_clear();

    /* Record 수집 상태 초기화 */
    record_collecting = false;
    record_pre_count = 0U;
    record_post_count = 0U;

    /*
     * 이미 두 버튼의 기능을 처리했으므로
     * 기존 KEY0 및 KEY1 처리 블록에서
     * 중복 실행하지 않도록 해당 비트를 제거한다.
     */
    keys = (uint8_t)(keys & ~both_keys);

    uart_print("[KEY0+KEY1] All events cleared\n");
}


이 방법은 두 버튼의 이벤트가 메인 루프에서 읽히기 전에 함께 누적된 경우에만 인식해.
방법 2. 실제 두 버튼을 함께 누르고 있는 상태 검사
E-07의 read_pressed_keys() 함수를 사용해.

main() 변수 선언 부분:
/* 현재 동시 누름을 이미 처리했는지 여부 */
bool combo_done = false;


메인 루프의 KEY 처리 부분에 추가:
/* 동시 누름으로 검사할 KEY0과 KEY1 비트 */
const uint32_t combo_mask =
    KEY_EVENT_STOP | KEY_EVENT_CLEAR;

/* 실제 물리적으로 눌린 버튼 상태 */
uint32_t pressed = read_pressed_keys();

/* 두 버튼이 모두 눌려 있는 경우 */
if ((pressed & combo_mask) == combo_mask)
{
    /* 현재 동시 누름에서 아직 처리하지 않은 경우 */
    if (!combo_done)
    {
        alarm_stop();
        led_hex_clear();

        event_history_clear();
        event_record_clear();

        record_collecting = false;
        record_pre_count = 0U;
        record_post_count = 0U;

        /* 한 번만 실행되도록 상태 기록 */
        combo_done = true;
    }

    /* 기존 개별 버튼 이벤트의 중복 처리 방지 */
    keys = (uint8_t)(keys & ~combo_mask);
}
else
{
    /*
     * 버튼 중 하나라도 해제되면
     * 다음 동시 누름을 처리할 수 있도록 초기화
     */
    combo_done = false;
}


두 번째 방법이 물리적으로 동시에 누르고 있는 상태를 판단하는 데 더 적합해. 다만 첫 번째 버튼을 먼저 눌렀을 때 개별 기능이 이미 실행되는 것을 막으려면 별도의 동시 입력 대기시간이 필요해.
E-09. 버튼을 누르고 있는 동안 반복 실행
예상 문제: KEY2를 누르면 LED 점멸 속도가 증가하고, 버튼을 계속 누르면 500ms마다 속도가 추가로 증가하도록 하시오.

이 문제는 C-11의 led_hex_speed_up()과 E-07의 read_pressed_keys()가 구현되어 있다는 전제야.
main() 변수 추가
/* KEY2를 이전 루프에서도 누르고 있었는지 확인 */
bool key2_holding = false;

/* 마지막 반복 기능 실행 시간 */
uint32_t key2_repeat_ms = 0U;


기존 KEY2 처리 블록 교체
/* 현재 KEY2의 물리적 입력 상태 확인 */
bool key2_pressed =
    (read_pressed_keys() & KEY_EVENT_VIEW_LIVE)
        != 0U;

if (key2_pressed)
{
    /* 최초 버튼 입력인 경우 */
    if (!key2_holding)
    {
        key2_holding = true;

        /* 최초 입력 시 즉시 LED 점멸 속도 증가 */
        led_hex_speed_up();

        /* 반복 실행 기준시간 설정 */
        key2_repeat_ms = now_ms;
    }

    /*
     * 최초 실행 또는 마지막 반복 실행 이후
     * 500ms가 경과한 경우
     */
    else if ((uint32_t)(now_ms - key2_repeat_ms)
             >= 500U)
    {
        /* LED 점멸 속도를 추가로 증가 */
        led_hex_speed_up();

        /* 다음 반복 실행 기준시간 갱신 */
        key2_repeat_ms = now_ms;
    }
}
else
{
    /*
     * 버튼에서 손을 떼면 반복 실행 중단
     * 다음 누름에서 최초 입력부터 다시 처리
     */
    key2_holding = false;
}


led_hex_speed_up() 대신 vga_speed_up()이나 alarm_audio_volume_up()을 호출하면 각각 VGA 갱신 속도 및 음량 반복 조절 문제로 응용할 수 있어.
E-10. SW로 센서별 이벤트 감지 ON/OFF
예상 문제: SW0은 SHOCK, SW1은 SOUND, SW2는 LIGHT의 감지 활성화 여부를 제어하시오. 실제 센서값은 계속 측정하고 저장한다.
main.c 상단 추가
/*
 * DE1-SoC 슬라이드 스위치 Data Register
 *
 * bit0: SW0
 * bit1: SW1
 * bit2: SW2
 */
#define SW_DATA_REG \
    (*(volatile uint32_t *)(uintptr_t)0xFF200040U)


기존 이벤트 감지 및 위험도 계산 부분 교체
/* 현재 슬라이드 스위치 상태 조회 */
uint32_t switches = SW_DATA_REG;

/*
 * 실제 센서 측정값을 별도 변수로 복사
 *
 * 원본 sample은 Ring Buffer와 Event Record,
 * VGA의 실제 센서값 표시에서 사용한다.
 *
 * detect_sample은 이벤트 감지에만 사용한다.
 */
SensorSample detect_sample = sample;

/*
 * SW0이 OFF이면 SHOCK 감지를 비활성화
 *
 * 진동 측정값을 초기 평균값으로 대체하여
 * 감지 로직에서 진동 변화량이 0이 되도록 한다.
 */
if ((switches & (1U << 0U)) == 0U)
{
    detect_sample.vibration = vibration_average;
}

/*
 * SW1이 OFF이면 SOUND 감지를 비활성화
 * 소음 변화량을 0으로 처리한다.
 */
if ((switches & (1U << 1U)) == 0U)
{
    detect_sample.sound_level = sound_average;
}

/*
 * SW2가 OFF이면 LIGHT 감지를 비활성화
 * 조도 변화량을 0으로 처리한다.
 */
if ((switches & (1U << 2U)) == 0U)
{
    detect_sample.light = light_average;
}

/* 활성화된 센서의 변화량을 바탕으로 이벤트 감지 */
flags = event_detect(&detect_sample);

/*
 * 현재 활성화된 센서만 위험 단계 판정에 반영
 *
 * 위험도는 실제 모든 센서를 반영해야 한다면
 * 여기서는 &sample을 그대로 사용한다.
 */
current_risk = risk_level_update(&detect_sample);


[x] SHOCK
감지 ON

[x] SOUND
감지 ON

[x] LIGHT
감지 ON



활성 센서 마스크

111


이 방법은 기존 감지 함수 내부를 수정하지 않아도 된다는 장점이 있어. 다만 감지 모듈의 기존 래치 및 쿨다운 이력까지 즉시 제거하지는 않으므로, 스위치 전환 시 감지 상태도 초기화하라는 조건은 추가로 처리해야 해.
E-11. SW로 전체 센서 측정 Start/Stop
예상 문제: SW0이 ON일 때만 센서를 측정하도록 변경하시오.

E-10의 SW 레지스터 정의를 추가하고 main.c의 기존 센서 측정 조건을 변경해.
/*
 * 초기 보정 및 준비 완료 단계에서는
 * SW0 상태와 관계없이 센서 측정 허용
 *
 * 모니터링 단계에서는 SW0이 ON일 때만
 * 센서 샘플링을 수행한다.
 */
bool sample_enabled =
    startup_state != STARTUP_MONITORING ||
    (SW_DATA_REG & (1U << 0U)) != 0U;

/*
 * 타이머 샘플링 요청을 먼저 소비한다.
 * 실제 센서 측정은 활성화 상태에서만 실행한다.
 */
if (timer_take_sample_tick() && sample_enabled)
{
    /* 기존 센서 측정 및 이벤트 처리 코드 유지 */
}


중지 시 경고음을 제거하고 재개 시 감지 상태를 초기화하는 조건까지 있다면 E-01의 상태 전환 코드를 SW의 ON/OFF 상태가 변경되는 순간에 실행하면 돼.
E-12. 버튼으로 감지 민감도 조절
예상 문제: KEY2를 누르면 충격 감지 민감도가 높아지고 KEY3을 누르면 민감도가 낮아지도록 구현하시오.

관련 파일: system_config.h, event_detector.c, risk_level.c, main.c, vga.c
SHOCK 감지 임계값500
KEY2 · 감도 증가
KEY3 · 감도 감소

임계값이 낮으면 작은 변화에도 이벤트가 감지된다.
수정 ① system_config.h에 추가
#include <stdint.h>

/*
 * 실행 중 변경 가능한 충격 감지 임계값
 *
 * extern은 다른 C 파일에 정의된 변수를
 * 현재 파일에서도 사용할 수 있도록 선언하는 것이다.
 */
extern uint32_t shock_threshold;


수정 ② event_detector.c 전역변수 추가
/*
 * 초기 충격 임계값은 기존 매크로 사용
 * 현재 프로젝트에서는 기본값 500
 */
uint32_t shock_threshold =
    SHOCK_CHANGE_THRESHOLD;


기존 SHOCK_CHANGE_THRESHOLD를 사용하는 실제 감지 비교식 두 곳을 변경해.
/*
 * 고정 매크로 대신 버튼으로 변경할 수 있는
 * 현재 충격 감지 임계값을 사용한다.
 */
vibration_diff >= shock_threshold


수정 ③ risk_level.c 변경
/*
 * 위험 단계 판정에서도 변경된 충격 임계값 사용
 * 이벤트 감지 기준과 위험도 기준을 일치시킨다.
 */
shock = vibration_diff >= shock_threshold;


강한 이상 판정 조건도 변경.
/*
 * 변경된 임계값의 2배 이상인 경우
 * 강한 진동 이상 상태로 판정한다.
 */
(shock &&
 vibration_diff >=
     RISK_SEVERE_MULTIPLIER * shock_threshold)


수정 ④ vga.c 변경
background_for_screen()의 THRESHOLD 표시 부분 수정.
/*
 * 실행 중 변경된 충격 감지 임계값 출력
 * SOUND 및 LIGHT 임계값은 기존 값 유지
 */
(void)snprintf(
    th,
    sizeof(th),
    "THRESHOLD: V%u S%u L%u",
    (unsigned)shock_threshold,
    (unsigned)SOUND_CHANGE_THRESHOLD,
    (unsigned)LIGHT_CHANGE_THRESHOLD
);

/* 화면 하단에 현재 임계값 표시 */
text_at(3U, 57U, th);


수정 ⑤ main.c의 기존 KEY2 및 KEY3 블록 교체
/* KEY2 또는 KEY3으로 임계값을 변경했는지 확인 */
bool threshold_changed = false;

/* KEY2: 감도 증가 */
if ((keys & KEY_EVENT_VIEW_LIVE) != 0U)
{
    /*
     * 임계값을 절반으로 낮춰
     * 작은 충격도 감지할 수 있도록 한다.
     */
    if (shock_threshold > 125U)
    {
        shock_threshold /= 2U;

        /* 임계값 최소값 제한 */
        if (shock_threshold < 125U)
        {
            shock_threshold = 125U;
        }

        threshold_changed = true;
    }
}

/* KEY3: 감도 감소 */
if ((keys & KEY_EVENT_VIEW_HISTORY) != 0U)
{
    /*
     * 임계값을 2배 높여
     * 더 큰 충격에서만 이벤트가 발생하도록 한다.
     */
    if (shock_threshold < 2000U)
    {
        shock_threshold *= 2U;

        /* 임계값 최대값 제한 */
        if (shock_threshold > 2000U)
        {
            shock_threshold = 2000U;
        }

        threshold_changed = true;
    }
}

/*
 * 기준값 측정이 완료되었고
 * 임계값이 실제로 변경된 경우 상태 초기화
 */
if (threshold_changed &&
    startup_state == STARTUP_MONITORING)
{
    /*
     * 기존 기준값은 그대로 전달한다.
     *
     * 이전 임계값으로 계산한 연속 감지 및
     * 쿨다운 정보를 초기화한다.
     */
    event_detector_set_baseline(
        vibration_average,
        light_average,
        sound_average
    );

    /* 이전 위험도 계산 상태 초기화 */
    risk_level_set_baseline(
        vibration_average,
        light_average,
        sound_average
    );

    current_risk = RISK_NORMAL;

    /*
     * VGA 전체 다시 그리기 요청
     *
     * THRESHOLD 문자열은 background_for_screen()에서
     * 출력하므로 단순 데이터 갱신만으로는 바뀌지 않는다.
     *
     * vga_set_baseline()을 다시 호출하여
     * 기존 평균값 유지 및 전체 화면 갱신을 요청한다.
     */
    vga_set_baseline(
        vibration_average,
        light_average,
        sound_average
    );
}


이 문제는 실제 감지 기능뿐만 아니라 위험도와 VGA 표시까지 일치시켜야 해서 수정 범위가 비교적 넓어.

교수님이 이벤트 감지 임계값만 변경하라고 한다면 risk_level.c와 vga.c 변경은 생략할 수 있어. 또한 공용 변수 정의를 추가했으므로 기존 모듈별 단위 테스트에서는 해당 변수를 함께 링크해야 할 수 있어.
E-13. 버튼을 눌렀을 때만 UART에 History 출력
예상 문제: 기존 10초마다 History를 자동 출력하는 기능을 제거하고 KEY3을 눌렀을 때만 UART에 출력하시오.
수정 ① 기존 KEY3 처리 블록에 추가
if ((keys & KEY_EVENT_VIEW_HISTORY) != 0U)
{
    /* 기존 VGA History 화면 선택 */
    vga_set_screen(VGA_SCREEN_HISTORY);

    /* main.c의 화면 선택 상태 갱신 */
    selected_screen = UI_SCREEN_HISTORY;

    /*
     * 현재 저장된 Event History를 UART에 출력
     *
     * 이미 구현되어 있는 함수를 사용하므로
     * 새로운 출력 함수 작성은 필요하지 않다.
     */
    print_event_history();

    uart_print("[KEY3] History printed\n");
}


수정 ② 자동 출력 블록 제거
main.c 1168~1195행 부근의 6. Automatic History Output 블록을 삭제해.
/*
 * 기존에 존재하는 다음 자동 출력 기능을 제거한다.
 *
 * if (startup_state == STARTUP_MONITORING)
 * {
 *     ...
 *     print_event_history();
 * }
 *
 * 이제 KEY3 입력으로만 주기적 History 전체 조회를
 * 대신 수행한다.
 */


자동 출력에만 사용되는 last_history_print_ms와 관련 초기화 코드도 제거할 수 있어.

단, 원본 코드의 이벤트 발생 직후 UART 출력은 별도로 존재하므로 모든 자동 이벤트 출력까지 금지하라는 조건이라면 해당 부분도 추가로 변경해야 해.