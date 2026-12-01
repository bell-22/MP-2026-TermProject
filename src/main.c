/*
 * DE1-SoC Sensor Blackbox
 *
 * Sensor sampling: 10ms
 * Sensor console output: 1 second
 * Initial calibration: 5 seconds
 * VGA update: 1 second
 *
 * Ring Buffer: latest 500 samples
 * Event Record: Pre 500 + Post 500
 * Event History: latest 10 events
 *
 * KEY0: Alarm stop
 * KEY1: Alarm stop + LED/HEX clear
 * KEY2: VGA real-time monitoring
 * KEY3: VGA event history
 *
 * KEY1 does NOT delete stored data.
 *
 * A: calibration
 * B: event monitoring
 *  C: ring buffer update
 *  D: sensor output
 *  no.5-7 공통 처리
 */

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "../include/interrupt.h"
#include "../include/timer.h"
#include "../include/sensor_manager.h"
#include "../include/project_types.h"
#include "../include/system_config.h"

#include "../include/event_detector.h"
#include "../include/event_classifier.h"
#include "../include/risk_level.h"

#include "../include/key_switch.h"

#include "../include/led_hex.h"
#include "../include/alarm.h"
#include "../include/alarm_audio_driver.h"
#include "../include/vga.h"

#include "../include/ring_buffer.h"
#include "../include/event_record.h"
#include "../include/event_history.h"

/* =====================================
 * Configuration
 * ===================================== */

#define JTAG_UART_BASE 0xFF201000U

#define JTAG_UART_DATA \
    (*(volatile uint32_t *)(uintptr_t)(JTAG_UART_BASE + 0x00U))

#define JTAG_UART_CONTROL \
    (*(volatile uint32_t *)(uintptr_t)(JTAG_UART_BASE + 0x04U))

#define SENSOR_PRINT_INTERVAL_MS 1000U
#define HISTORY_PRINT_INTERVAL_MS 10000U

/* Record 100개마다 대표 센서값 출력 */
#define RECORD_PRINT_STEP 100U

/* =====================================
 * Startup State
 * ===================================== */

typedef enum
{
    STARTUP_CALIBRATING = 0,
    STARTUP_READY_SIGNAL,
    STARTUP_MONITORING
} StartupState;

/* =====================================
 * VGA Screen Selection
 * ===================================== */

typedef enum
{
    UI_SCREEN_REALTIME = 0,
    UI_SCREEN_HISTORY = 1
} UiScreen;

/* =====================================
 * JTAG UART Output
 * ===================================== */

static void uart_print(const char *str)
{
    if (str == NULL)
    {
        return;
    }

    while (*str != '\0')
    {
        uint32_t timeout = 1000000U;

        while (((JTAG_UART_CONTROL >> 16) & 0xFFFFU) == 0U)
        {
            if (--timeout == 0U)
            {
                return;
            }
        }

        JTAG_UART_DATA = (uint32_t)(uint8_t)*str;
        str++;
    }
}

/* =====================================
 * Event Flags Name
 * ===================================== */

static const char *event_flags_name(uint8_t flags)
{
    switch (flags)
    {
    case EVENT_SHOCK:
        return "SHOCK";

    case EVENT_SOUND:
        return "SOUND";

    case EVENT_LIGHT:
        return "LIGHT";

    case (EVENT_SHOCK | EVENT_SOUND):
        return "SHOCK+SOUND";

    case (EVENT_SHOCK | EVENT_LIGHT):
        return "SHOCK+LIGHT";

    case (EVENT_SOUND | EVENT_LIGHT):
        return "SOUND+LIGHT";

    case (EVENT_SHOCK | EVENT_SOUND | EVENT_LIGHT):
        return "ALL";

    default:
        return "UNKNOWN";
    }
}

/* =====================================
 * Delta Calculation
 * ===================================== */

/* 두 측정값의 절댓값 차이 */
static uint16_t abs_delta_u16(
    uint16_t a,
    uint16_t b)
{
    if (a >= b)
    {
        return (uint16_t)(a - b);
    }

    return (uint16_t)(b - a);
}

/*
 * 이벤트 발생 당시 변화량 계산
 *
 * 기준:
 * 초기 5초 평균값 대비 절댓값 변화량
 *
 * 단일 이벤트:
 * 해당 센서의 변화량
 *
 * 복합 이벤트:
 * 해당하는 센서들의 변화량 중 최대값
 */
static uint16_t event_delta(
    const SensorSample *sample,
    uint8_t flags,
    uint16_t base_v,
    uint16_t base_l,
    uint16_t base_s)
{
    uint16_t max_delta = 0U;
    uint16_t delta;

    if (sample == NULL)
    {
        return 0U;
    }

    /* 충격 이벤트 */
    if ((flags & EVENT_SHOCK) != 0U)
    {
        delta = abs_delta_u16(
            sample->vibration,
            base_v);

        if (delta > max_delta)
        {
            max_delta = delta;
        }
    }

    /* 소음 이벤트 */
    if ((flags & EVENT_SOUND) != 0U)
    {
        delta = abs_delta_u16(
            sample->sound_level,
            base_s);

        if (delta > max_delta)
        {
            max_delta = delta;
        }
    }

    /* 조도 이벤트 */
    if ((flags & EVENT_LIGHT) != 0U)
    {
        delta = abs_delta_u16(
            sample->light,
            base_l);

        if (delta > max_delta)
        {
            max_delta = delta;
        }
    }

    return max_delta;
}

/* =====================================
 * Sensor Sample Output
 * ===================================== */

static void print_sensor_sample(
    const char *prefix,
    const SensorSample *sample)
{
    char msg[160];

    if (prefix == NULL || sample == NULL)
    {
        return;
    }

    (void)snprintf(
        msg,
        sizeof(msg),
        "%s %lu ms | V:%u L:%u S:%u\n",
        prefix,
        (unsigned long)sample->timestamp_ms,
        (unsigned)sample->vibration,
        (unsigned)sample->light,
        (unsigned)sample->sound_level);

    uart_print(msg);
}

/* =====================================
 * Event History Output
 *
 * 오래된 이벤트 -> 최신 이벤트
 * 시간 오름차순
 *
 * VGA 화면은 최신순으로 표시하지만
 * JTAG UART는 기존 출력 순서를 유지한다.
 * ===================================== */

static void print_event_history(void)
{
    char msg[160];

    uint32_t count = event_history_count();

    uart_print(
        "\n========== EVENT HISTORY ==========\n");

    (void)snprintf(
        msg,
        sizeof(msg),
        "Stored Events: %lu / 10\n",
        (unsigned long)count);

    uart_print(msg);

    if (count == 0U)
    {
        uart_print("[HISTORY] Empty\n");
    }

    /*
     * event_history_get(0)은 가장 최신 이벤트.
     *
     * 오래된 이벤트부터 출력하기 위해
     * index를 역순으로 조회한다. (0이 최신. 역순일 시 인덱스 i부터 시작)
     */
    for (uint32_t i = 0U; i < count; i++)
    {
        EventHistoryEntry entry;

        uint32_t index = count - 1U - i;

        if (event_history_get(index, &entry))
        {
            (void)snprintf(
                msg,
                sizeof(msg),
                "[%02lu] %lu ms | Flags:%u | %s | Delta:%u\n",
                (unsigned long)(i + 1U),
                (unsigned long)entry.timestamp_ms,
                (unsigned)entry.event_flags,
                event_flags_name(entry.event_flags),
                (unsigned)entry.delta);

            uart_print(msg);
        }
    }

    uart_print(
        "===================================\n");
}

/* =====================================
 * Record BEFORE Output
 *
 * 이벤트 이전 500개 중
 * 100개 간격 대표 샘플 출력
 * ===================================== */

static void print_record_before(
    uint32_t pre_count,
    uint8_t flags)
{
    char msg[160];
    SensorSample stored;

    (void)snprintf(
        msg,
        sizeof(msg),
        "[RECORD] %s | BEFORE (%lu samples)\n",
        event_flags_name(flags),
        (unsigned long)pre_count);

    uart_print(msg);

    if (pre_count == 0U)
    {
        uart_print("  No previous samples\n");
        return;
    }

    for (uint32_t i = 0U;
         i < pre_count;
         i += RECORD_PRINT_STEP)
    {
        if (event_record_get_sample(i, &stored))
        {
            print_sensor_sample("  ", &stored);
        }
    }
}

/* =====================================
 * Record AFTER Output
 *
 * Post 100, 200, 300, 400, 500
 * ===================================== */

static void print_record_after(
    uint32_t post_count,
    const SensorSample *sample)
{
    if (sample == NULL)
    {
        return;
    }

    if (post_count > 0U &&
        (post_count % RECORD_PRINT_STEP) == 0U)
    {
        print_sensor_sample("  ", sample);
    }
}

/* =====================================
 * Record Completion Output
 * ===================================== */

static void print_record_saved(uint32_t pre_count)
{
    EventInfo info;
    char msg[160];

    if (!event_record_get_info(&info))
    {
        uart_print("[RECORD] Empty\n");
        return;
    }

    uint32_t total = event_record_get_count();
    uint32_t post = total - pre_count;

    (void)snprintf(
        msg,
        sizeof(msg),
        "\n[RECORD] Pre:%lu | Post:%lu | Total:%lu\n",
        (unsigned long)pre_count,
        (unsigned long)post,
        (unsigned long)total);

    uart_print(msg);

    uart_print("[RECORD] SAVED\n\n");
}

/* =====================================
 * Main
 * ===================================== */

int main(void)
{
    SensorSample sample;
    char msg[160];

    StartupState startup_state =
        STARTUP_CALIBRATING;

    /* 기본 VGA 화면: 실시간 모니터링 */
    UiScreen selected_screen =
        UI_SCREEN_REALTIME;

    /* 현재 위험 단계 */
    RiskLevel current_risk =
        RISK_NORMAL;

    uint32_t calibration_start_ms = 0U;
    uint32_t last_sensor_print_ms = 0U;
    uint32_t last_history_print_ms = 0U;

    /* 현재 Event Record 상태 */
    uint32_t record_pre_count = 0U;
    uint32_t record_post_count = 0U;

    bool record_collecting = false;
    bool monitoring_enabled = true;

    /* =====================================
     * Calibration Variables
     * ===================================== */

    uint64_t vibration_sum = 0U;
    uint64_t light_sum = 0U;
    uint64_t sound_sum = 0U;

    uint32_t baseline_count = 0U;

    uint16_t vibration_average = 0U;
    uint16_t light_average = 0U;
    uint16_t sound_average = 0U;

    /* =====================================
     * 1. Startup
     * ===================================== */

    uart_print(
        "\n=== Sensor Blackbox with VGA ===\n");

    uart_print("[BOOT] main entered\n");

    /* =====================================
     * 2. Module Initialization
     * ===================================== */

    key_init();
    uart_print("[INIT] KEY OK\n");

    event_detector_init();
    uart_print("[INIT] Event detector OK\n");

    risk_level_init();
    uart_print("[INIT] Risk level OK\n");

    led_hex_init();
    uart_print("[INIT] LED/HEX OK\n");

    sensor_manager_init();
    uart_print("[INIT] Sensor Manager OK\n");

    ring_buffer_init();
    uart_print("[INIT] Ring Buffer OK\n");

    event_record_init();
    uart_print("[INIT] Event Record OK\n");

    event_history_init();
    uart_print("[INIT] Event History OK\n");

    /* VGA 초기화 */
    vga_init();
    uart_print("[INIT] VGA OK\n");

    alarm_audio_init();
    uart_print("[INIT] Audio driver init returned\n");

    alarm_init();
    uart_print("[INIT] Alarm OK\n");

    /* =====================================
     * 3. Timer / Interrupt Initialization
     * ===================================== */

    if (!interrupt_init())
    {
        uart_print(
            "[ERROR] Interrupt init failed\n");

        return 1;
    }

    uart_print("[INIT] Interrupt OK\n");

    if (!timer_init())
    {
        uart_print(
            "[ERROR] Timer init failed\n");

        return 1;
    }

    uart_print("[INIT] Timer OK\n");

    interrupt_enable();

    uart_print("[INFO] Interrupts enabled\n");

    uart_print("[INFO] KEY0: Alarm stop\n");
    uart_print("[INFO] KEY1: Alarm/LED/HEX clear\n");
    uart_print("[INFO] KEY2: VGA Real-time\n");
    uart_print("[INFO] KEY3: VGA History\n");

    // 초기 보정 시작 시각 저장 (시스템 시작 이후 경과시간 ms)
    calibration_start_ms = timer_get_ms();

    // 센서값 출력 시간 기준점
    // 마지막 센서값을 출력한 시간을 시작 시각으로 설정
    last_sensor_print_ms =
        calibration_start_ms;

    uart_print(
        "[CAL] Baseline calibration started\n");

    uart_print(
        "[CAL] Keep sensors stable for 5 seconds\n");

    /* =====================================
     * 4. Main Loop
     * ===================================== */

    /* 메인 반복 루프. 센서 입력은 지속
     KEY 처리/LED/Alarm/VGA 갱신 -> 샘플링과 별개로 실행
    */
    while (1)
    {
        uint32_t now_ms;
        uint8_t keys;

        /* =================================
         * Audio-in FIFO 처리
         * ================================= */

        sensor_manager_poll();

        // 경과시간
        now_ms = timer_get_ms();

        /* =================================
         * KEY Handling
         * ================================= */

        /* KEY 커스텀 KEY0~KEY3 입력 비트
            if(keys & KEY_EVENT_*) 분기에 따라 버튼 기능 교체
            디바운싱 -> src/input/key_switch.c
        */
        keys = key_take_events();

        /* ---------------------------------
         * KEY0: 경고음 중지
         * --------------------------------- */

        /* START/STOP
        main() 지역변수 bool monitoring_enabled=true
        !monitoring_enabled 토글.
        event_detect() 결과 -> EVENT_NONE (차단)
        KEY0 기본 경고음 중지 기능 유지?
        */
        if ((keys & KEY_EVENT_STOP) != 0U)
        {
            alarm_stop();
            monitoring_enabled = !monitoring_enabled;

            uart_print(
                "[KEY0] Alarm stopped\n");
        }

        /* ---------------------------------
         * KEY1: 경고 및 표시 초기화
         *
         * 저장된 데이터는 삭제하지 않음
         * --------------------------------- */

        /*
        event_history_clear()
        Event Record: event_record_clear()
        record_collecting/record_pre_count/record_post_count 초기화
        */
        if ((keys & KEY_EVENT_CLEAR) != 0U)
        {
            alarm_stop();
            led_hex_clear();

            /*
             * 아래 데이터 유지
             *
             * Ring Buffer
             * Event Record
             * Event History
             *
             * 초기화 함수는 호출 X
             */

            uart_print(
                "[KEY1] Alarm and display cleared\n");
        }

        /* ---------------------------------
         * KEY2: VGA 실시간 모니터링
         * --------------------------------- */

        /* KEY 화면 연결
        vga_set_screen(VGA_SCREEN_REALTIME)을 HISTORY로 바꾸면 KEY2 기능 변경.
        실제 표시 내용: src/display/vga.c
         */
        if ((keys & KEY_EVENT_VIEW_LIVE) != 0U)
        {
            /*
             * 같은 화면에서 KEY2를 다시 눌러도
             * 화면 갱신 요청을 전달한다.
             */
            vga_set_screen(
                VGA_SCREEN_REALTIME);

            if (selected_screen !=
                UI_SCREEN_REALTIME)
            {
                selected_screen =
                    UI_SCREEN_REALTIME;

                // 이미 REALTIME 화면인 경우 if문 실행 안 됨 (출력도 X)
                uart_print(
                    "[KEY2] VGA Real-time screen\n");
            }
        }

        /* ---------------------------------
         * KEY3: VGA 과거 이벤트 화면
         * --------------------------------- */

        /* KEY 화면 연결
        KEY3: VGA 화면 선택
        */
        if ((keys & KEY_EVENT_VIEW_HISTORY) != 0U)
        {
            /*
             * 같은 화면에서 KEY3을 다시 눌러도
             * 최신 History를 다시 조회한다.
             *
             * 이때 새로운 이벤트를 저장하지 않는다.
             */
            vga_set_screen(
                VGA_SCREEN_HISTORY);

            if (selected_screen !=
                UI_SCREEN_HISTORY)
            {
                selected_screen =
                    UI_SCREEN_HISTORY;

                uart_print(
                    "[KEY3] VGA History screen\n");
            }
        }

        /* =================================
         * LED / Alarm Update
         * ================================= */

        // 현재 시간 기준으로 led, hex, alarm 신호 갱신
        led_hex_update(now_ms);

        alarm_update(now_ms);

        // 실제 소리 데이터 출력
        alarm_audio_update();

        /* =================================
         * Ready Signal Completion
         * ================================= */

        // 현재 시스템 상태
        if (startup_state ==
            STARTUP_READY_SIGNAL)
        {
            if (led_hex_ready_is_complete())
            {
                startup_state =
                    STARTUP_MONITORING; // 이벤트 감시

                // 마지막 Event History 자동 출력 기준 시간 (10초 간격)
                last_history_print_ms =
                    now_ms;

                uart_print(
                    "[READY] LED signal completed\n");

                uart_print(
                    "[INFO] Start monitoring\n");
            }
        }

        /* =================================
         * 10ms Sensor Sampling
         * ================================= */

        if (timer_take_sample_tick()) // 샘플을 수집할 시간이 됐나?
        {
            // 현재 시간과 저장할 변수를 인자로 받아 데이터 수집
            if (!sensor_manager_sample(
                    timer_get_ms(),
                    &sample))
            {
                uart_print(
                    "[ERROR] Sensor sampling failed\n");

                continue;
            }

            /* =============================
             * A. Calibration
             * ============================= */

            if (startup_state ==
                STARTUP_CALIBRATING)
            {
                // 기준값 측정 중 -> 센서값 누적
                vibration_sum +=
                    (uint64_t)sample.vibration;

                light_sum +=
                    (uint64_t)sample.light;

                sound_sum +=
                    (uint64_t)sample.sound_level;

                // 수집한 샘플 개수 (1초(++)에 100개씩)
                // baseline = vibration_sum / baseline_count
                baseline_count++;
            }

            /* =============================
             * B. Event Monitoring
             * ============================= */

            else if (startup_state ==
                     STARTUP_MONITORING)
            {
                uint8_t flags; // 이벤트 종류 플래그

                /* -------------------------
                 * 이벤트 감지
                 *
                 * 실제 센서 측정값을 사용
                 * 경고음 출력 중에도 SOUND
                 * 이벤트 감지를 허용
                 * ------------------------- */

                /* 이벤트 Flags
                원본 sample을 그대로 event_detect에 전달
                EVENT_NONE=0, SHOCK=1, SOUND=2, LIGHT=4
                특정 센서 이벤트 무시는 호출 직후 flags 비트를 마스킹
                감지 내부 래치/쿨다운 변경은 event_detector.c에서 수정
                 */
                flags = event_detect(&sample); // 현재 센서값으로 이벤트 발생

                /* 위험 단계 계산 후 VGA용으로 보존 */
                /* RiskLevel을 계산한 결과를 출력 조건(LED/VGA/Alarm)에 연결 가능
                판정 알고리즘은 src/event/risk_level.c에서 수정
                 */
                current_risk =
                    risk_level_update(&sample); // 센서값으로 위험도 계산

                /* -------------------------
                 * 1. Event Detection / Save
                 * ------------------------- */

                /* 새로운 이벤트가 있을 때만 실행되는 분기
                UART 이벤트 로그/History/Record/LED/Alarm 개별 호출을 분리해 커스텀
                감지와 저장·출력의 역할을 구별해야함 */
                if (flags != EVENT_NONE)
                {
                    EventInfo event;
                    EventInfo previous;       // 기존 레코드 이벤트 정보
                    EventHistoryEntry latest; // 가장 최근 history 정보

                    bool upgraded = false;       // 복합 이벤트 확장 성공
                    bool history_saved = false;  // history 저장 성공
                    bool record_started = false; // record 수집 시작 성공

                    uint16_t delta;

                    event.timestamp_ms =
                        sample.timestamp_ms;

                    event.event_flags =
                        flags;

                    /*
                     * 이벤트 발생 당시 변화량 계산.
                     *
                     * 초기 평균 대비 변화량.
                     * 복합 이벤트는 최대 변화량.
                     */
                    delta = event_delta(
                        &sample,
                        flags,
                        vibration_average,
                        light_average,
                        sound_average);

                    /* ---------------------
                     * 복합 이벤트 확장 확인
                     *
                     * 기존 Record 수집 중
                     * 새로운 이벤트가
                     * 기존 플래그를 포함하면서
                     * 새로운 플래그가 추가된 경우
                     *
                     * 최초 이벤트 발생 후 500ms 이내인
                     * 경우에만 복합 이벤트 확장을 허용한다.
                     *
                     * 시간적으로 떨어진 독립 이벤트가
                     * 기존 이벤트에 합쳐지는 것을 방지한다.
                     * --------------------- */

                    if (record_collecting &&                // 레코드 수집 중
                        !event_record_is_saved() &&         // 레코드가 저장 완료 되기 전인가 (!)
                        event_record_get_info(&previous) && // 기존 레코드에 저장된 정보
                        event_history_get(0U, &latest) &&   // 가장 최근 history 정보
                        previous.timestamp_ms ==
                            latest.timestamp_ms && // 레코드와 history 발생 시간 일치
                        previous.event_flags ==
                            latest.event_flags &&        // 발생 플래그 일치
                        flags != previous.event_flags && // 새로운 플래그인지
                        (uint8_t)(flags & previous.event_flags) ==
                            previous.event_flags && // 새로운 플래그가 기존 플래그들을 포함하는지
                                                    // & 연산: 기존에 있던 것과 새로 생긴 것에 둘 다 포함하면 그대로 남겨짐

                        /* 복합 이벤트 확장 허용 시간 검사 (추가) */
                        (uint32_t)(sample.timestamp_ms -
                                   previous.timestamp_ms) <= EVENT_COMBINE_WINDOW_MS) // 확장 허용 시간 (500ms)
                    {
                        /*
                         * Record의 이벤트 종류만 갱신.
                         * 이전/이후 센서 데이터 유지.
                         */
                        if (event_record_upgrade(
                                previous.timestamp_ms, // 기존 이벤트 발생 시각
                                flags))                // 새로운 복합 플래그
                        {
                            /*
                             * History의 최신 항목 갱신.
                             *
                             * 이벤트 개수는 증가하지 않고
                             * DELTA는 더 큰 값으로 갱신.
                             */
                            upgraded =
                                event_history_upgrade_latest_with_delta(
                                    previous.timestamp_ms,
                                    flags,
                                    delta);
                        }
                    }

                    /* ---------------------
                     * 새로운 독립 이벤트
                     * --------------------- */

                    // 복합이 아니어서 확장이 되지 않은 경우엔 독립 이벤트로 간주
                    if (!upgraded)
                    {
                        /*
                         * 최근 10개 History 저장
                         *
                         * 10개를 초과하면
                         * 가장 오래된 항목 덮어쓰기.
                         */
                        /* History 기록 조건
                        특정 이벤트만 저장 -> if문 사용
                        이력 최대 10건 및 최신순 조회는 src/storage/event_history.c에서 처리 */
                        history_saved =
                            event_history_push_with_delta(
                                sample.timestamp_ms,
                                flags,
                                delta);

                        /*
                         * 최신 Event Record 생성
                         *
                         * 이전 최대 500개와
                         * 이후 500개 저장.
                         */
                        /* Record 재시작 정책
                        새 독립 이벤트일 때 Record 시작하는 부분
                        ACTIVE 동안 기존 기록을 보존하려면 if(!record_collecting): 수집 중이 아닐 때만 새 레코드 시작
                        History 저장은 독립적으로 유지 가능 */
                        record_started = // 성공 여부
                            event_record_trigger(
                                &event); // 새로운 이벤트 정보 기반으로 레코드 수집 시작

                        // 레코드 저장 시작 성공
                        if (record_started)
                        {
                            /*
                             * Trigger 직후 Record에는
                             * 이전 데이터만 저장됨.
                             */
                            record_pre_count =
                                event_record_get_count(); // 현재 레코드에 저장된 전체 샘플 개수 반환 = BEFORD 샘플 개수 (시작 했을 떄 시점이니)

                            record_post_count = 0U; // AFTER 샘플 개수 초기화 -> 뒤쪽 코드에서 AFTER 샘플 카운트 시작

                            record_collecting = true; // 수집 중
                        }
                        else
                        {
                            record_collecting = false;
                        }
                    }

                    /* ---------------------
                     * LED / HEX / Alarm
                     * --------------------- */

                    /* LED/HEX: 이벤트 플래그를 출력 모듈로 전달
                     LED 비트 위치·고정/점멸·HEX 숫자 변환은 src/display/led_hex.c 수정
                     LED 레지스터를 main에서 직접 쓰면 주기적 led_hex_update()가 덮어쓸 수 있음 */
                    led_hex_show(flags);

                    /*  event_classify(flags)로 분류한 코드를 Alarm에 전달
                     특정 이벤트만 울리려면 호출을 조건부로 변경 -> if (flags & EVENT_###)
                     음높이/패턴: src/display/alarm.c 수정 */
                    alarm_start(
                        event_classify(flags)); //  출력 제어용 코드로 변환

                    /* ---------------------
                     * EVENT 즉시 출력
                     * --------------------- */

                    (void)snprintf(
                        msg,
                        sizeof(msg),
                        "\n[EVENT] %lu ms | Flags:%u | %s | Delta:%u\n",
                        (unsigned long)sample.timestamp_ms,
                        (unsigned)flags,
                        event_flags_name(flags), // 문자열
                        (unsigned)delta);

                    uart_print(msg);

                    /* ---------------------
                     * HISTORY / RECORD 출력
                     * --------------------- */

                    if (upgraded)
                    {
                        /*
                         * 복합 이벤트 확장 성공
                         *
                         * History 개수 증가 없음.
                         * Record 수집 초기화 없음.
                         */
                        uart_print(
                            "[HISTORY] Updated latest flags/delta\n");

                        uart_print(
                            "[RECORD] Flags updated (capture continues)\n");
                    }
                    else
                    {
                        /* 새로운 History 항목 저장 */
                        if (history_saved)
                        {
                            (void)snprintf(
                                msg,
                                sizeof(msg),
                                "[HISTORY] Saved (%lu/10)\n",
                                (unsigned long)event_history_count());

                            uart_print(msg);
                        }

                        /* 새로운 Record 이전 데이터 출력 */
                        if (record_started)
                        {
                            print_record_before(
                                record_pre_count,
                                flags);

                            (void)snprintf(
                                msg,
                                sizeof(msg),
                                "[RECORD] %s | AFTER\n",
                                event_flags_name(flags));

                            uart_print(msg);
                        }
                    }
                }

                /* -------------------------
                 * 2. Event Record Update
                 * ------------------------- */

                /*
                 * 일반 샘플도 Post에 저장.
                 *
                 * 복합 이벤트 확장 시
                 * 기존 Record에 이어서 저장.
                 *
                 * 새로운 독립 이벤트 발생 시
                 * 최신 Record로 교체 후 저장.
                 */
                /* Record AFTER */
                event_record_update(&sample); // 현재 센서 샘플을 레코드에 추가
                                              // event_record_trigger가 BEFORE 데이터를 준비했으면 update 될 때 마다 AFTER 샘플 하나씩 추가

                /* -------------------------
                 * 3. AFTER Sample Output
                 * ------------------------- */

                if (record_collecting) // AFTER 수집 중
                {
                    uint32_t total =
                        event_record_get_count();

                    if (total >= record_pre_count) // BEFORE 샘플 개수보다 많아지면
                    {
                        uint32_t new_post_count =
                            total - record_pre_count; // 전체 - BEFORE = AFTER

                        /*
                         * 새로운 샘플이
                         * 실제로 추가된 경우
                         */
                        if (new_post_count >
                            record_post_count)
                        {
                            record_post_count =
                                new_post_count; // AFTER 샘플이 추가된 경우에만 진행 상황 출력

                            /*
                             * 100, 200, 300,
                             * 400, 500번째 출력
                             */
                            print_record_after(
                                record_post_count,
                                &sample);
                        }
                    }

                    /* ---------------------
                     * 4. Record Saved
                     * --------------------- */

                    /* 저장 완료 로그 외에 LED/HEX/알람을 트리거 가능 -> alarm_start(DISPLAY_###)
                    단, 다음 루프에서 출력 모듈이 상태를 덮어쓰지 않도록 정책 조절 */
                    if (event_record_is_saved())
                    {
                        record_collecting = false; // 수집 중 해제

                        print_record_saved(
                            record_pre_count);
                    }
                }
            }

            /* =============================
             * C. Ring Buffer Update
             * ============================= */
            // 10ms 샘플 수집 성공 시 과거 샘플 저장

            /*
             * Calibration / Ready / Monitoring
             * 모든 상태에서 샘플 저장
             * Record 처리 이후 실행 (trigger, update) -> 안 하면 현재 샘플까지 BEFORE에 포함 가능
             */
            ring_buffer_push(&sample);

            /* =============================
             * D. Sensor Output
             * ============================= */
            // 샘플 수집 성공 + 출력 간격 경과 -> 로그 출력
            /*
             * 약 1초마다 실제 센서값 출력.
             * Record 수집 중에도 유지.
             */
            if ((uint32_t)(sample.timestamp_ms -
                           last_sensor_print_ms) >= SENSOR_PRINT_INTERVAL_MS) // 현재 시간 - 마지막 출력 시간 >= 출력 간격
            {
                last_sensor_print_ms =
                    sample.timestamp_ms; // 마지막 출력 시간 갱신

                print_sensor_sample(
                    "[SENSOR]",
                    &sample);
            }
        }

        /* =================================
         * 5. Baseline Calibration Complete
         * ================================= */

        // 초기값 보정이 끝남 -> (sum 가지고) baseline 계산 + 준비 신호
        if (startup_state ==
            STARTUP_CALIBRATING)
        {
            uint32_t elapsed_ms =
                (uint32_t)(timer_get_ms() -
                           calibration_start_ms); // 보정 시작 후 경과시간

            if (elapsed_ms >=
                    BASELINE_CALIBRATION_MS && // 5초
                ring_buffer_count() >=
                    PRE_EVENT_SAMPLES) // 500개
            {
                if (baseline_count == 0U) // 안전장치
                {
                    uart_print(
                        "[ERROR] No baseline samples\n");

                    alarm_stop();
                    led_hex_clear();

                    return 1;
                }

                /* ---------------------
                 * Baseline Average
                 * --------------------- */

                vibration_average =
                    (uint16_t)(vibration_sum / baseline_count);

                light_average =
                    (uint16_t)(light_sum / baseline_count);

                sound_average =
                    (uint16_t)(sound_sum / baseline_count);

                /* ---------------------
                 * Baseline Output
                 * --------------------- */

                (void)snprintf(
                    msg,
                    sizeof(msg),
                    "[CAL] Samples:%lu | V:%u L:%u S:%u\n",
                    (unsigned long)baseline_count,
                    (unsigned)vibration_average,
                    (unsigned)light_average,
                    (unsigned)sound_average);

                uart_print(msg);

                /* ---------------------
                 * Event Detector Baseline
                 * --------------------- */
                // 기준값을 event detector에게 전달
                event_detector_set_baseline(
                    vibration_average,
                    light_average,
                    sound_average);

                /* ---------------------
                 * Risk Level Baseline
                 * --------------------- */
                // 기준값을 risk level에 전달
                risk_level_set_baseline(
                    vibration_average,
                    light_average,
                    sound_average);

                /* ---------------------
                 * VGA Baseline
                 *
                 * 실시간 화면의 LIMIT와
                 * EXCESS 계산에 사용.
                 * --------------------- */

                vga_set_baseline(
                    vibration_average,
                    light_average,
                    sound_average);

                /* ---------------------
                 * Ready LED Signal
                 * --------------------- */

                led_hex_ready_start(
                    timer_get_ms()); // 현재 시간을 전달해서 LED 점멸 시작 시점 설정 -> led_hex_update() 반복

                /* 기존 Audio-out 테스트 유지 */
                alarm_start(DISPLAY_LIGHT);

                uart_print(
                    "[AUDIO TEST] Alarm started\n");

                startup_state =
                    STARTUP_READY_SIGNAL;

                uart_print(
                    "[READY] LEDR0~9 blinking 3 times\n");
            }
        }

        /* =================================
         * 6. Automatic History Output
         * ================================= */
        // 감시 중 + 10초 경과 -> history 출력
        /*
         * 모니터링 시작 후
         * 10초마다 최근 10건 출력.
         *
         * 오래된 -> 최신 순서.
         *
         * VGA History 화면은
         * 별도로 1초마다 다시 조회
         */
        if (startup_state ==
            STARTUP_MONITORING)
        {
            uint32_t current_ms =
                timer_get_ms();

            if ((uint32_t)(current_ms -
                           last_history_print_ms) >= HISTORY_PRINT_INTERVAL_MS)
            {
                last_history_print_ms =
                    current_ms;

                print_event_history();
            }
        }

        /* =================================
         * 7. VGA Display Update
         * ================================= */

        /*
         * VGA 화면 갱신은 센서 측정과 분리.
         *
         * sensor sampling: 10ms
         * VGA refresh: 1000ms
         *
         * KEY2: Real-time screen
         * KEY3: History screen
         *
         * History 화면을 보고 있는 동안에도
         * 최근 이벤트 10개를 주기적으로
         * 다시 읽어 표시한다.
         *
         * 기존 이벤트 데이터를
         * 삭제하거나 중복 저장하지 않는다.
         */
        vga_update(
            timer_get_ms(),
            current_risk); // 현재 위험도 정보
    }

    return 0;
}