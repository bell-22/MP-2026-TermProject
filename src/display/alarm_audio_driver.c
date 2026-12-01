
#include "../../include/alarm_audio_driver.h"
#include <stdint.h>

//실제 파형을 생성하는 파일
/* ==================================================
 * 1. Audio Core 하드웨어 레지스터 선언
 * ==================================================
 *
 * DE1-SoC Audio Core의 시작 주소는
 * 0xFF203040이다.
 *
 * Audio Core는 다음 4개 레지스터를 사용한다.
 *
 * BASE + 0x00: Control Register
 * BASE + 0x04: FIFO Space Register
 * BASE + 0x08: Left Data Register
 * BASE + 0x0C: Right Data Register
 *
 * 각 레지스터는 32비트 크기이다.
 */

#define AUDIO_BASE 0xFF203040U

/*
 * Audio 제어 레지스터
 *
 * 주소: 0xFF203040
 *
 * Audio-in/out FIFO 초기화,
 * 인터럽트 활성화 등에 사용한다.
 *
 * 매크로 자체에 *가 포함되어 있으므로
 * AUDIO_CONTROL = 값; 형태로 바로 접근한다.
 */
#define AUDIO_CONTROL \
    (*(volatile uint32_t *)(uintptr_t)(AUDIO_BASE + 0x00U))

/*
 * Audio FIFO 상태 레지스터
 *
 * 주소: 0xFF203044
 *
 * bit 31~24: Left Write FIFO Space
 * bit 23~16: Right Write FIFO Space
 * bit 15~8 : Left Read FIFO Available
 * bit 7~0  : Right Read FIFO Available
 *
 * 현재 드라이버는 스피커 출력을 담당하므로
 * 상위 16비트의 Write FIFO 공간을 사용한다.
 */
#define AUDIO_FIFOSPACE \
    (*(volatile uint32_t *)(uintptr_t)(AUDIO_BASE + 0x04U))

/*
 * 왼쪽 채널 오디오 데이터 레지스터
 *
 * 주소: 0xFF203048
 *
 * PCM 샘플을 기록하면
 * 왼쪽 스피커의 출력 FIFO에 데이터가 추가된다.
 */
#define AUDIO_LEFTDATA \
    (*(volatile uint32_t *)(uintptr_t)(AUDIO_BASE + 0x08U))

/*
 * 오른쪽 채널 오디오 데이터 레지스터
 *
 * 주소: 0xFF20304C
 *
 * PCM 샘플을 기록하면
 * 오른쪽 스피커의 출력 FIFO에 데이터가 추가된다.
 */
#define AUDIO_RIGHTDATA \
    (*(volatile uint32_t *)(uintptr_t)(AUDIO_BASE + 0x0CU))


/* ==================================================
 * 2. Audio 출력 설정값
 * ================================================== */

/*
 * Audio Control Register의 출력 FIFO 초기화 비트
 *
 * 0x08 = 00001000
 *      = 1U << 3
 *
 * bit 3을 1로 설정하면
 * 좌우 채널의 Write FIFO를 초기화한다.
 *
 * Audio-in FIFO는 초기화하지 않는다.
 */
#define AUDIO_CLEAR_WRITE 0x08U

/*
 * Audio CODEC의 기본 샘플링 주파수
 *
 * 48000Hz:
 * 1초 동안 오디오 샘플 48000개를 출력한다.
 *
 * 주의:
 * 센서 샘플링 주기 10ms와는 전혀 다른 값이다.
 *
 * 이 값은 실제 CODEC 설정과 일치해야 한다.
 * 매크로만 변경한다고 하드웨어의 실제
 * 샘플링 주파수가 바뀌는 것은 아니다.
 */
#define AUDIO_SAMPLE_RATE_HZ 48000U

/*
 * [시험 대비] 스피커 출력 진폭
 *
 * 기존: 0x10000000
 *
 * PCM 파형의 양수/음수 최대값에 사용한다.
 *
 * 값을 크게 하면 신호 진폭이 증가하고,
 * 값을 작게 하면 신호 진폭이 감소한다.
 *
 * 주파수는 변하지 않는다.
 *
 * 진폭 2배: 0x20000000
 * 진폭 절반: 0x08000000
 */
#define AUDIO_OUTPUT_AMPLITUDE 0x10000000

/*
 * 좌우 Audio FIFO의 최대 공간
 *
 * 각 채널은 최대 128개의 샘플을 저장한다.
 *
 * 한 번의 update에서 기록하는 샘플 수가
 * 하드웨어 FIFO 용량을 초과하지 않도록 제한한다.
 */
#define AUDIO_FIFO_CAPACITY 128U


/* ==================================================
 * 3. Audio 파형 생성 상태 변수
 * ================================================== */

/*
 * 현재 출력해야 하는 경고음의 주파수
 *
 * 0Hz    : 무음
 * 600Hz  : 복합 이벤트의 낮은 음
 * 800Hz  : 일반 이벤트 경고음
 * 1200Hz : 복합 이벤트의 높은 음
 *
 * alarm.c에서 이 값을 설정한다.
 */
static uint32_t s_frequency_hz = 0U;

/*
 * 구형파 생성용 위상 누적 변수
 *
 * 0~47999 범위에서 반복한다.
 *
 * 샘플 하나를 생성할 때마다
 * s_frequency_hz만큼 증가한다.
 *
 * 예: 800Hz 경고음
 *
 * 48000 / 800 = 60
 *
 * 60개의 샘플마다 파형이 한 주기 반복된다.
 *
 * 전반부 30개 샘플: 양수 진폭
 * 후반부 30개 샘플: 음수 진폭
 *
 * 결과적으로 800Hz 구형파가 만들어진다.
 */
static uint32_t s_phase = 0U;


/* ==================================================
 * 4. Audio-out FIFO 초기화
 * ================================================== */

static void clear_output_fifo(void)
{
    /*
     * Control Register의 bit 3을 1로 설정하여
     * 기존 출력 FIFO에 남아 있는 데이터를 제거한다.
     */
    AUDIO_CONTROL = AUDIO_CLEAR_WRITE;

    /*
     * 초기화 비트를 다시 0으로 설정한다.
     *
     * 1인 상태로 유지하면 FIFO 초기화 상태가
     * 지속될 수 있으므로 다시 해제해야 한다.
     *
     * 원본은 Audio IRQ를 사용하지 않는
     * Polling 방식이므로 제어 레지스터를 0으로 설정한다.
     */
    AUDIO_CONTROL = 0U;
}


/* ==================================================
 * 5. Audio-out 드라이버 초기화
 * ================================================== */

void alarm_audio_init(void)
{
    /* 최초 상태에서는 출력할 경고음이 없음 */
    s_frequency_hz = 0U;

    /* 파형 위상 초기화 */
    s_phase = 0U;

    /*
     * 프로그램 실행 전 FIFO에 남아 있을 수 있는
     * 출력 데이터를 제거한다.
     *
     * Audio-in FIFO는 유지한다.
     */
    clear_output_fifo();
}


/* ==================================================
 * 6. 경고음 주파수 설정
 * ==================================================
 *
 * alarm.c의 output_frequency()에서 호출한다.
 *
 * frequency_hz:
 * 새롭게 출력할 경고음의 주파수
 *
 * 이 함수는 출력할 주파수만 설정한다.
 * 실제 샘플 생성은 alarm_audio_update()에서 수행한다.
 */

void alarm_audio_set_frequency(uint32_t frequency_hz)
{
    /*
     * Nyquist 조건에 따라
     * 샘플링 주파수의 절반 이상인 주파수는 제한한다.
     *
     * 48000 / 2 = 24000Hz
     *
     * 지원하지 않는 높은 주파수는
     * 무음인 0Hz로 변경한다.
     */
    if (frequency_hz >= (AUDIO_SAMPLE_RATE_HZ / 2U))
    {
        frequency_hz = 0U;
    }

    /*
     * 기존 주파수와 새로운 주파수가 같다면
     * 아무것도 변경하지 않는다.
     *
     * 같은 주파수를 매번 설정하면서
     * 위상을 0으로 초기화하는 것을 방지한다.
     */
    if (frequency_hz == s_frequency_hz)
    {
        return;
    }

    /* 새롭게 요청된 주파수 저장 */
    s_frequency_hz = frequency_hz;

    /*
     * 주파수가 변경되었으므로
     * 새로운 파형을 위상 0부터 시작한다.
     */
    s_phase = 0U;

    /*
     * 출력 주파수가 0Hz라면 경고음 중지
     *
     * 기존 FIFO에 남아 있던 PCM 샘플도
     * 제거해야 소리가 빠르게 멈춘다.
     *
     * [시험 대비]
     * 모든 주파수 변경 시 FIFO 초기화 문제는
     * 이 조건문을 수정하면 된다.
     */
    if (frequency_hz == 0U)
    {
        clear_output_fifo();
    }
}


/* ==================================================
 * 7. Audio-out FIFO 갱신 및 실제 파형 출력
 * ==================================================
 *
 * main.c의 while(1)에서 계속 호출한다.
 *
 * Interrupt나 delay()를 사용하지 않는다.
 *
 * 처리 순서:
 *
 * 1. 출력할 주파수 확인
 * 2. FIFO의 남은 공간 확인
 * 3. 좌우 채널의 공통 출력 가능 개수 계산
 * 4. PCM 구형파 샘플 생성
 * 5. 좌우 채널에 샘플 기록
 * 6. 다음 샘플의 위상 계산
 */

void alarm_audio_update(void)
{
    /* FIFO 상태 레지스터의 전체 값 */
    uint32_t fifo_space;

    /* 왼쪽 출력 FIFO의 남은 공간 */
    uint32_t left_space;

    /* 오른쪽 출력 FIFO의 남은 공간 */
    uint32_t right_space;

    /* 현재 좌우에 함께 기록 가능한 샘플 개수 */
    uint32_t available;

    /*
     * 출력할 주파수가 0Hz인 경우
     * 새로운 PCM 샘플을 공급하지 않고 종료한다.
     *
     * 주파수가 0Hz로 변경되는 시점에
     * 기존 출력 FIFO는 이미 초기화된다.
     */
    if (s_frequency_hz == 0U)
    {
        return;
    }

    /*
     * 현재 Audio FIFO의 공간 상태를 읽는다.
     *
     * 이 레지스터 하나에 좌우 채널의
     * 입력 및 출력 FIFO 상태가 함께 들어 있다.
     */
    fifo_space = AUDIO_FIFOSPACE;

    /*
     * bit 31~24 추출
     *
     * >> 24U: 상위 8비트를 하위 위치로 이동
     * & 0xFFU: 하위 8비트만 남김
     *
     * 왼쪽 Write FIFO의 남은 공간을 얻는다.
     */
    left_space = (fifo_space >> 24U) & 0xFFU;

    /*
     * bit 23~16 추출
     *
     * 오른쪽 Write FIFO의 남은 공간을 얻는다.
     */
    right_space = (fifo_space >> 16U) & 0xFFU;

    /*
     * 두 채널 중 남은 공간이 더 작은 값을 선택한다.
     *
     * 예:
     * left_space  = 100
     * right_space = 80
     *
     * available = 80
     *
     * 양쪽에 같은 개수의 PCM 샘플을 기록하여
     * 좌우 채널의 동기화를 유지한다.
     *
     * 삼항 연산자:
     * 조건 ? 참일 때 값 : 거짓일 때 값
     */
    available = (left_space < right_space)
                    ? left_space
                    : right_space;

    /*
     * 하드웨어 FIFO 용량을 초과하지 않도록 제한
     *
     * 정상적인 레지스터 값이라면
     * 최대 128개를 초과하지 않아야 한다.
     */
    if (available > AUDIO_FIFO_CAPACITY)
    {
        available = AUDIO_FIFO_CAPACITY;
    }

    /*
     * 현재 기록 가능한 공간만큼 PCM 샘플을 생성한다.
     *
     * FIFO 공간이 0이 되면 즉시 종료하므로
     * 공간이 생길 때까지 기다리지 않는다.
     *
     * 따라서 다른 센서 및 UI 기능을 방해하는
     * 불필요한 Blocking 동작을 줄일 수 있다.
     */
    while (available > 0U)
    {
        /*
         * 현재 생성할 PCM 오디오 샘플
         *
         * 양수와 음수를 모두 표현해야 하므로
         * signed 32bit 자료형을 사용한다.
         */
        int32_t pcm_sample;

        /* ==========================================
         * A. 구형파 생성
         * ==========================================
         *
         * [시험 대비]
         * 출력 진폭 변경
         * Duty Cycle 변경
         * 삼각파 및 다른 파형으로 변경
         *
         * 위상 범위: 0~47999
         *
         * 0~23999:
         * 양수 진폭 출력
         *
         * 24000~47999:
         * 음수 진폭 출력
         *
         * 전반부와 후반부의 길이가 동일하므로
         * 기본 50% Duty Cycle 구형파를 생성한다.
         */

        if (s_phase < (AUDIO_SAMPLE_RATE_HZ / 2U))
        {
            /* 파형의 전반부: 양수 진폭 */
            pcm_sample = AUDIO_OUTPUT_AMPLITUDE;
        }
        else
        {
            /* 파형의 후반부: 음수 진폭 */
            pcm_sample = -AUDIO_OUTPUT_AMPLITUDE;
        }


        /* ==========================================
         * B. 좌우 채널 PCM 샘플 출력
         * ==========================================
         *
         * [시험 대비]
         * 왼쪽 스피커만 출력
         * 오른쪽 스피커만 출력
         * 좌우 스피커 교대 출력
         *
         * 기존에는 좌우에 동일한 샘플을 출력한다.
         *
         * uint32_t로 변환해 레지스터에 기록하더라도
         * signed PCM의 32비트 패턴은 유지된다.
         */

        /* 왼쪽 스피커에 PCM 샘플 출력 */
        AUDIO_LEFTDATA = (uint32_t)pcm_sample;

        /* 오른쪽 스피커에 동일한 PCM 샘플 출력 */
        AUDIO_RIGHTDATA = (uint32_t)pcm_sample;


        /* ==========================================
         * C. 다음 PCM 샘플의 위상 계산
         * ==========================================
         *
         * 샘플 하나를 출력할 때마다
         * 주파수만큼 위상을 증가시킨다.
         *
         * 주파수가 높을수록 위상이 빠르게 증가하여
         * 더 짧은 시간에 파형 한 주기를 완성한다.
         */

        s_phase += s_frequency_hz;

        /*
         * 위상이 48000 이상이 되면
         * 한 주기가 끝난 것으로 판단한다.
         *
         * 48000을 빼서 다음 주기로 이동한다.
         *
         * 나머지 위상값을 유지하므로
         * 48000을 주파수로 정확하게 나눌 수 없는
         * 경우에도 평균 주파수를 유지할 수 있다.
         */
        if (s_phase >= AUDIO_SAMPLE_RATE_HZ)
        {
            s_phase -= AUDIO_SAMPLE_RATE_HZ;
        }

        /*
         * 좌우에 PCM 샘플 한 쌍을 기록했으므로
         * 남은 기록 가능 개수를 1 감소시킨다.
         */
        available--;
    }
}
