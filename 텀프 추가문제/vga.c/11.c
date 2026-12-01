
#include "../../include/vga.h"
#include "../../include/project_types.h"
#include "../../include/system_config.h"
#include "../../include/ring_buffer.h"
#include "../../include/event_history.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdint.h>


/* ==================================================
 * 1. VGA Hardware Configuration
 * ==================================================
 *
 * VGA는 두 종류의 메모리 버퍼를 사용한다.
 *
 * Pixel Buffer:
 * 픽셀 단위로 색상을 출력한다.
 *
 * Character Buffer:
 * ASCII 문자열을 문자 단위로 출력한다.
 */

/*
 * [시험 대비] VGA Pixel Buffer 시작 주소
 *
 * RGB565 형식의 픽셀 색상을 기록한다.
 * 픽셀 하나는 16비트(2바이트)이다.
 */
#define VGA_PIXEL_BASE 0x08000000U

/*
 * VGA Character Buffer 시작 주소
 *
 * ASCII 문자 하나당 1바이트를 사용한다.
 */
#define VGA_CHAR_BASE 0x09000000U

/* 픽셀 버퍼의 가로 및 세로 해상도 */
#define VGA_PIXEL_W 320U
#define VGA_PIXEL_H 240U

/* 문자 버퍼의 가로 및 세로 해상도 */
#define VGA_CHAR_W 80U
#define VGA_CHAR_H 60U

/*
 * [시험 대비] VGA 화면 데이터 갱신 간격
 *
 * 1000ms = 1초
 *
 * 센서는 10ms마다 측정되지만
 * VGA 화면은 1초마다 갱신된다.
 *
 * VGA 갱신 속도 변경 문제는 이 값을 사용한다.
 */
#define VGA_REFRESH_INTERVAL_MS 1000U


/* ==================================================
 * 2. RGB565 색상 정의
 * ==================================================
 *
 * RGB565는 16비트로 색상을 표현한다.
 *
 * Red   : bit 15~11 (5bit)
 * Green : bit 10~5  (6bit)
 * Blue  : bit 4~0   (5bit)
 *
 * [시험 대비]
 * VGA 배경색이나 위험 단계 색상 변경 시 사용
 */

#define C_BG      0x0023U  /* 기본 배경색 */
#define C_LINE    0x5AEBU  /* 구분선 색상 */
#define C_GREEN   0x07E0U  /* 녹색: NORMAL */
#define C_YELLOW  0xFFE0U  /* 노란색: CAUTION */
#define C_RED     0xF800U  /* 빨간색: DANGER */

/*
 * History 화면 필터
 *
 * 0: 전체 이벤트
 * 1: SHOCK 포함 이벤트
 * 2: SOUND 포함 이벤트
 * 4: LIGHT 포함 이벤트
 */
static uint8_t s_history_filter = EVENT_NONE;

/* ==================================================
 * 3. VGA 내부 상태 변수
 * ================================================== */

/*
 * 현재 표시하고 있는 화면의 종류
 *
 * VGA_SCREEN_REALTIME:
 * 실시간 센서 측정 화면
 *
 * VGA_SCREEN_HISTORY:
 * 저장된 이벤트 History 화면
 */
static VgaScreen s_screen;

/*
 * 전체 화면을 다시 그려야 하는지 여부
 *
 * true:
 * 픽셀 배경, 제목, 구분선, 데이터 전체 재출력
 *
 * false:
 * 기존 화면의 센서값 또는 History 데이터만 갱신
 *
 * 화면 전환이나 기준값 설정 시 true로 변경한다.
 */
static bool s_full_redraw;

/*
 * 이전 데이터 갱신 기록이 있는지 여부
 *
 * false이면 갱신 주기를 기다리지 않고
 * 다음 vga_update()에서 데이터를 즉시 갱신한다.
 *
 * [시험 대비]
 * 강제 새로고침 및 VGA 갱신 속도 제어
 */
static bool s_have_update;

/* 마지막 VGA 데이터 갱신 시각(ms) */
static uint32_t s_last_update_ms;

/*
 * 초기 센서 평균값이 설정되었는지 여부
 *
 * false:
 * 초기 보정 전 또는 보정 진행 중
 *
 * true:
 * 초기 평균값을 사용하여 DELTA 계산 가능
 */
static bool s_have_baseline;

/*
 * 초기 센서 평균값 저장
 *
 * v: vibration(진동)
 * l: light(조도)
 * s: sound(소음)
 *
 * VGA의 LIMIT 열에 사용한다.
 *
 * 주의:
 * LIMIT은 이벤트 감지 임계값이 아니라
 * 초기 5초 동안 측정한 평균값이다.
 */
static uint16_t s_base_v;
static uint16_t s_base_l;
static uint16_t s_base_s;


/* ==================================================
 * 4. 픽셀 하나 출력
 * ==================================================
 *
 * x, y: 픽셀 좌표
 * color: RGB565 색상
 */

static void pixel_write(uint32_t x,
                        uint32_t y,
                        uint16_t color)
{
    /* 16비트 픽셀 메모리를 가리키는 포인터 */
    volatile uint16_t *addr;

    /*
     * 화면 범위를 벗어나는 좌표는 무시한다.
     *
     * 유효한 x: 0~319
     * 유효한 y: 0~239
     */
    if (x >= VGA_PIXEL_W || y >= VGA_PIXEL_H)
    {
        return;
    }

    /*
     * 실제 픽셀 메모리 주소 계산
     *
     * VGA_PIXEL_BASE:
     * 픽셀 버퍼 시작 주소
     *
     * y << 10:
     * y * 1024
     * 메모리상 한 행의 간격이 1024바이트이다.
     *
     * x << 1:
     * x * 2
     * 픽셀 하나는 2바이트이다.
     *
     * 주의:
     * 실제 화면 너비는 320픽셀이지만
     * 메모리 한 행의 주소 간격은 1024바이트이다.
     * y * 320 * 2로 계산하면 안 된다.
     */
    addr = (volatile uint16_t *)(uintptr_t)(
        VGA_PIXEL_BASE +
        (y << 10) +
        (x << 1)
    );

    /* 계산된 픽셀 위치에 RGB565 색상 기록 */
    *addr = color;
}


/* ==================================================
 * 5. 사각형 영역 색상 채우기
 * ==================================================
 *
 * x0, y0: 시작 좌표
 * x1, y1: 종료 경계 좌표
 *
 * x1, y1은 실제 출력 범위에 포함되지 않는다.
 *
 * 예:
 * pixels_rect(0, 0, 10, 10, C_RED);
 *
 * 가로 10픽셀, 세로 10픽셀의 빨간색 사각형
 *
 * [시험 대비]
 * 배경색 변경, 막대그래프, 구분선,
 * 기존 색상 글자 삭제에 활용한다.
 */

static void pixels_rect(uint32_t x0,
                        uint32_t y0,
                        uint32_t x1,
                        uint32_t y1,
                        uint16_t color)
{
    uint32_t x;
    uint32_t y;

    /* 종료 x좌표가 화면 너비를 초과하지 않도록 제한 */
    if (x1 > VGA_PIXEL_W)
    {
        x1 = VGA_PIXEL_W;
    }

    /* 종료 y좌표가 화면 높이를 초과하지 않도록 제한 */
    if (y1 > VGA_PIXEL_H)
    {
        y1 = VGA_PIXEL_H;
    }

    /*
     * 바깥쪽 for문은 세로 방향으로 이동한다.
     * 안쪽 for문은 가로 방향으로 이동한다.
     *
     * 지정된 사각형 영역의 모든 픽셀을 채운다.
     */
    for (y = y0; y < y1; ++y)
    {
        for (x = x0; x < x1; ++x)
        {
            pixel_write(x, y, color);
        }
    }
}


/* ==================================================
 * 6. Character Buffer에 문자열 출력
 * ==================================================
 *
 * x, y: 문자 좌표
 *
 * 픽셀 좌표와는 다르다.
 *
 * 픽셀 화면: 320 x 240
 * 문자 화면: 80 x 60
 *
 * 일반적인 화면 제목과 숫자 출력에 사용한다.
 */

static void text_at(uint32_t x,
                    uint32_t y,
                    const char *text)
{
    /*
     * 문자열이 없거나 y좌표가
     * 문자 버퍼 범위를 벗어나면 종료한다.
     */
    if (text == NULL || y >= VGA_CHAR_H)
    {
        return;
    }

    /*
     * 문자열의 마지막 '\0'에 도달하거나
     * 화면 오른쪽 경계에 도달할 때까지 반복
     */
    while (*text && x < VGA_CHAR_W)
    {
        /*
         * 문자 버퍼의 실제 메모리 주소 계산
         *
         * y << 7:
         * y * 128
         *
         * 문자 버퍼는 메모리상 한 줄의 간격이
         * 128바이트이다.
         *
         * ASCII 문자는 1바이트이므로
         * x를 그대로 더한다.
         */
        volatile uint8_t *addr =
            (volatile uint8_t *)(uintptr_t)(
                VGA_CHAR_BASE +
                (y << 7) +
                x
            );

        /*
         * 현재 문자열의 문자 하나를 기록하고
         * text 포인터를 다음 문자로 이동한다.
         */
        *addr = (uint8_t)*text++;

        /* 다음 문자 출력 위치로 이동 */
        ++x;
    }
}


/* ==================================================
 * 7. 지정된 폭의 문자 영역 갱신
 * ==================================================
 *
 * text_at()과 달리 지정된 영역을 끝까지 갱신한다.
 *
 * 예:
 * 기존 문자열: 12345
 * 새로운 문자열: 120
 *
 * text_at() 사용 시:
 * 12045
 *
 * text_field() 사용 시:
 * 120 + 공백 두 칸
 *
 * [시험 대비]
 * 센서 숫자, 상태, 이벤트 이름이 변경될 때
 * 기존 문자가 남는 문제를 방지한다.
 */

static void text_field(uint32_t x,
                       uint32_t y,
                       uint32_t width,
                       const char *text)
{
    uint32_t i;

    /* 시작 위치가 화면 범위를 벗어나면 종료 */
    if (y >= VGA_CHAR_H || x >= VGA_CHAR_W)
    {
        return;
    }

    /*
     * width개의 문자를 기록한다.
     *
     * 단, 문자 버퍼의 오른쪽 경계를
     * 넘어가지 않도록 제한한다.
     */
    for (i = 0U;
         i < width && x + i < VGA_CHAR_W;
         ++i)
    {
        /* 현재 출력할 문자 메모리 위치 계산 */
        volatile uint8_t *addr =
            (volatile uint8_t *)(uintptr_t)(
                VGA_CHAR_BASE +
                (y << 7) +
                x + i
            );

        /*
         * 아직 유효한 문자열이 남아 있으면
         * 해당 문자를 출력한다.
         *
         * 문자열이 끝났다면 공백을 출력하여
         * 이전 문자열의 잔상을 제거한다.
         */
        *addr =
            (text != NULL && text[i] != '\0')
                ? (uint8_t)text[i]
                : (uint8_t)' ';

        /*
         * 문자열 종료 문자를 확인했으면
         * 이후 영역은 계속 공백으로 채운다.
         *
         * 배열 범위를 벗어난 문자 접근을 방지한다.
         */
        if (text != NULL && text[i] == '\0')
        {
            text = NULL;
        }
    }
}


/* ==================================================
 * 8. Character Buffer 전체 초기화
 * ==================================================
 *
 * 문자 버퍼 전체를 공백으로 채운다.
 *
 * 주로 실시간 화면과 History 화면이
 * 서로 전환될 때 호출한다.
 */

static void chars_clear(void)
{
    uint32_t x;
    uint32_t y;

    /* 문자 버퍼의 전체 60행을 반복 */
    for (y = 0U; y < VGA_CHAR_H; ++y)
    {
        /* 각 행의 전체 80열을 반복 */
        for (x = 0U; x < VGA_CHAR_W; ++x)
        {
            /* 현재 문자 메모리의 주소 계산 */
            volatile uint8_t *addr =
                (volatile uint8_t *)(uintptr_t)(
                    VGA_CHAR_BASE +
                    (y << 7) +
                    x
                );

            /* 기존 문자를 공백으로 변경 */
            *addr = (uint8_t)' ';
        }
    }
}


/* ==================================================
 * 9. 색상 글자 출력을 위한 5x7 글꼴
 * ==================================================
 *
 * Character Buffer는 일반 ASCII 문자를 출력한다.
 *
 * 하지만 NORMAL, CAUTION, DANGER처럼
 * 색상을 가진 글자를 표시하기 위해서는
 * Pixel Buffer에 직접 글자 모양을 그린다.
 *
 * 배열의 첫 번째 값:
 * 해당 ASCII 문자
 *
 * 이후 7개 값:
 * 5비트로 표현한 각 행의 픽셀 모양
 *
 * 예: A
 *
 * 0x0E = 01110
 * 0x11 = 10001
 * 0x11 = 10001
 * 0x1F = 11111
 * 0x11 = 10001
 * 0x11 = 10001
 * 0x11 = 10001
 *
 * 1인 위치에 색상 픽셀을 출력한다.
 *
 * [시험 대비]
 * color_word()에서 새로운 글자를 사용하려면
 * 해당 문자의 글꼴이 배열에 존재해야 한다.
 */

static const uint8_t font_letters[][8] = {
    {'A', 0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},
    {'C', 0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
    {'D', 0x1E,0x11,0x11,0x11,0x11,0x11,0x1E},
    {'E', 0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
    {'G', 0x0F,0x10,0x10,0x17,0x11,0x11,0x0E},
    {'H', 0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    {'I', 0x1F,0x04,0x04,0x04,0x04,0x04,0x1F},
    {'L', 0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    {'M', 0x11,0x1B,0x15,0x15,0x11,0x11,0x11},
    {'N', 0x11,0x19,0x15,0x13,0x11,0x11,0x11},
    {'O', 0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
    {'R', 0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    {'S', 0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
    {'T', 0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    {'U', 0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
    {'V', 0x11,0x11,0x11,0x11,0x0A,0x0A,0x04},
    {'Y', 0x11,0x11,0x0A,0x04,0x04,0x04,0x04}
};


/* ==================================================
 * 10. 색상 문자열 출력
 * ==================================================
 *
 * x, y: 시작 픽셀 좌표
 * word: 출력할 문자열
 * color: RGB565 색상
 *
 * 각 글자는 5x7 글꼴을 2배 확대하여
 * 가로 10픽셀, 세로 14픽셀로 출력한다.
 *
 * 글자 사이 간격: 2픽셀
 *
 * 따라서 다음 글자는
 * 이전 글자 위치에서 12픽셀 이동한다.
 */

static void color_word(uint32_t x,
                       uint32_t y,
                       const char *word,
                       uint16_t color)
{
    /* 현재 출력하는 문자열의 글자 번호 */
    uint32_t char_index = 0U;

    /* 문자열이 없다면 종료 */
    if (word == NULL)
    {
        return;
    }

    /* 문자열 끝에 도달할 때까지 한 글자씩 처리 */
    while (*word != '\0')
    {
        /*
         * 현재 문자에 해당하는
         * 5x7 글꼴 배열을 가리킬 포인터
         */
        const uint8_t *glyph = NULL;

        uint32_t i;
        uint32_t px;
        uint32_t py;

        /*
         * font_letters 배열에서
         * 현재 문자에 해당하는 글꼴을 검색한다.
         *
         * sizeof(font_letters):
         * 전체 배열 크기
         *
         * sizeof(font_letters[0]):
         * 글꼴 하나의 크기
         *
         * 전체 크기 / 요소 크기 = 글꼴 개수
         */
        for (i = 0U;
             i < sizeof(font_letters) /
                     sizeof(font_letters[0]);
             ++i)
        {
            /* 배열의 첫 번째 요소는 ASCII 문자 */
            if (font_letters[i][0] == (uint8_t)*word)
            {
                /* 현재 글꼴의 주소 저장 */
                glyph = font_letters[i];

                /* 글꼴을 찾았으므로 검색 종료 */
                break;
            }
        }

        /* 현재 문자에 해당하는 글꼴이 있는 경우 */
        if (glyph != NULL)
        {
            /* 글꼴의 세로 7개 행 처리 */
            for (py = 0U; py < 7U; ++py)
            {
                /* 글꼴의 가로 5개 열 처리 */
                for (px = 0U; px < 5U; ++px)
                {
                    /*
                     * glyph[0]은 ASCII 문자이다.
                     *
                     * glyph[py + 1]부터
                     * 실제 글꼴 픽셀 데이터이다.
                     *
                     * 1U << (4 - px):
                     * 현재 열의 비트를 검사할 마스크
                     *
                     * 해당 비트가 1이면
                     * 현재 픽셀 위치에 색상 출력
                     */
                    if ((glyph[py + 1U] &
                        (1U << (4U - px))) != 0U)
                    {
                        /*
                         * 글꼴 픽셀 하나를
                         * 가로 2 x 세로 2픽셀로 확대한다.
                         *
                         * char_index * 12:
                         * 현재 글자의 가로 시작 위치
                         *
                         * 2 * px, 2 * py:
                         * 글꼴 내부의 확대된 픽셀 위치
                         */
                        pixels_rect(
                            x + char_index * 12U + 2U * px,
                            y + 2U * py,
                            x + char_index * 12U +
                                2U * px + 2U,
                            y + 2U * py + 2U,
                            color
                        );
                    }
                }
            }
        }

        /*
         * 다음 문자 위치로 이동한다.
         *
         * 등록되지 않은 글꼴은 그리지 않고
         * 해당 글자 공간만큼 이동한다.
         */
        ++char_index;
        ++word;
    }
}


/* ==================================================
 * 11. 센서 변화량 계산
 * ==================================================
 *
 * DELTA = VALUE - LIMIT
 *
 * VALUE: 현재 센서 측정값
 * LIMIT: 초기 5초 평균값
 *
 * [시험 대비]
 * DELTA 절댓값 표시
 * DELTA 백분율 표시
 * 변화량 계산 방식 변경
 */

static int32_t signed_delta_u16(uint16_t value,
                                uint16_t limit)
{
    /*
     * 두 센서값은 unsigned 16bit 자료형이다.
     *
     * 음수 변화량도 표현해야 하므로
     * signed 32bit로 변환한 후 뺄셈한다.
     *
     * 예:
     * 800 - 1220 = -420
     * 1250 - 1220 = +30
     */
    return (int32_t)value - (int32_t)limit;
}
//VGA의 SENSOR MONITOR 화면을 변경하는 문제가 출제되면 수정해야 하는 핵심 영역

/* ==================================================
 * 12. 현재 화면의 기본 레이아웃 출력
 * ==================================================
 *
 * 화면 전체를 다시 그릴 때만 호출한다.
 *
 * 수행하는 작업:
 *
 * 1. 픽셀 버퍼 배경색 초기화
 * 2. 문자 버퍼 초기화
 * 3. 선택된 화면의 제목 및 표 헤더 출력
 * 4. 구분선 및 화면 상태 글자 출력
 *
 * [시험 대비]
 * 화면 배경색 변경
 * 센서 이름 변경
 * 새로운 표시 항목 추가
 * 화면의 글자 위치 변경
 */

static void background_for_screen(void)
{
    /*
     * 픽셀 화면 전체를 기본 배경색으로 채운다.
     *
     * x: 0~319
     * y: 0~239
     */
    pixels_rect(
        0U, 0U,
        VGA_PIXEL_W, VGA_PIXEL_H,
        C_BG
    );

    /*
     * 이전 화면에 출력된 ASCII 문자를
     * 전부 공백으로 초기화한다.
     */
    chars_clear();


    /* ==============================================
     * A. 실시간 SENSOR MONITOR 화면
     * ============================================== */

    if (s_screen == VGA_SCREEN_REALTIME)
    {
        /*
         * 센서별 이벤트 임계값 안내 문구를
         * 만들기 위한 문자열 배열
         */
        char th[80];

        /*
         * 화면 제목
         *
         * text_at()의 좌표는 문자 좌표이다.
         */
        text_at(3U, 4U, "SENSOR MONITOR");

        /* 시스템 실행 시간 제목 */
        text_at(3U, 10U, "UPTIME:");

        /*
         * 센서 표의 열 제목
         *
         * SENSOR: 센서 종류
         * VALUE : 현재 센서 측정값
         * LIMIT : 초기 센서 평균값
         * DELTA : VALUE - LIMIT
         */
        text_at(3U, 17U, "SENSOR");
        text_at(26U, 17U, "VALUE");
        text_at(44U, 17U, "LIMIT");
        text_at(62U, 17U, "DELTA");

        /*
         * 센서별 행 제목 및 위치
         *
         * 진동: 24행
         * 소음: 34행
         * 조도: 44행
         */
        text_at(3U, 24U, "VIBRATION");
        text_at(3U, 34U, "SOUND");
        text_at(3U, 44U, "LIGHT");

        /* 화면 하단 위험 단계 제목 */
        text_at(3U, 53U, "RISK:");

        /*
         * 이벤트 감지 임계값을 하나의 문자열로 변환
         *
         * snprintf():
         * 문자열 배열 크기를 초과하지 않도록
         * 제한하면서 문자열을 생성한다.
         *
         * %u:
         * unsigned 정수를 십진수로 출력한다.
         *
         * V: 진동 변화량 임계값
         * S: 소음 변화량 임계값
         * L: 조도 변화량 임계값
         *
         * 주의:
         * LIMIT과 THRESHOLD는 다른 값이다.
         *
         * LIMIT:
         * 초기 센서 평균값
         *
         * THRESHOLD:
         * 이벤트 감지를 위한 변화량 기준
         *
         * [시험 대비]
         * 감지 임계값을 버튼으로 변경하는 문제에서는
         * 이 표시값도 실제 임계값과 일치시켜야 한다.
         */
        (void)snprintf(
            th,
            sizeof(th),
            "THRESHOLD: V%u S%u L%u",
            (unsigned)SHOCK_CHANGE_THRESHOLD,
            (unsigned)SOUND_CHANGE_THRESHOLD,
            (unsigned)LIGHT_CHANGE_THRESHOLD
        );

        /* 임계값 안내 문구를 화면 하단에 출력 */
        text_at(3U, 57U, th);

        /* DELTA 계산 방식 안내 */
        text_at(
            3U,
            59U,
            "DELTA=VALUE-LIMIT"
        );

        /*
         * 상단 구분선 출력
         *
         * 가로: x=8~311
         * 세로: y=56
         *
         * 종료 좌표는 포함하지 않으므로
         * 두께 1픽셀의 구분선이 만들어진다.
         */
        pixels_rect(
            8U, 56U,
            312U, 57U,
            C_LINE
        );

        /* 센서 표 아래쪽 구분선 */
        pixels_rect(
            8U, 194U,
            312U, 195U,
            C_LINE
        );

        /*
         * 오른쪽 상단에 현재 화면 상태 출력
         *
         * color_word()는 픽셀 좌표를 사용한다.
         *
         * LIVE를 녹색 글자로 출력한다.
         */
        color_word(
            258U, 12U,
            "LIVE", C_GREEN
        );
    }


    /* ==============================================
     * B. LAST EVENT History 화면
     * ============================================== */

    else
    {
        /* History 화면 제목 */
        text_at(3U, 4U, "LAST EVENT");

        /*
         * History 표 열 제목
         *
         * NO.   : 표시 순번
         * TIME  : 이벤트 발생 시각
         * TYPE  : 이벤트 종류
         * DELTA : 저장된 절댓값 변화량
         */
        text_at(3U, 13U, "NO.");
        text_at(17U, 13U, "TIME");
        text_at(39U, 13U, "TYPE");
        text_at(62U, 13U, "DELTA");

        /*
         * History 조회 순서와 최대 저장 개수 안내
         *
         * [시험 대비]
         * 오래된 순서부터 표시하는 문제에서는
         * 이 안내 문구도 함께 변경해야 한다.
         */
        text_at(
            3U, 55U,
            "Newest first / Stores up to 10 events"
        );

        /* History 표 상단 구분선 */
        pixels_rect(
            8U, 43U,
            312U, 44U,
            C_LINE
        );

        /*
         * 오른쪽 상단에 HISTORY 표시
         *
         * HISTORY는 현재 화면의 종류를 의미한다.
         * 실제 데이터가 저장되었다는 의미가 아니다.
         *
         * 저장된 이벤트가 0개여도 항상 표시한다.
         *
         * 실제 저장 개수는 화면 하단의
         * STORED 항목에서 별도로 확인한다.
         */
        color_word(
            226U, 12U,
            "HISTORY", C_GREEN
        );
    }
}


/* ==================================================
 * 13. 실시간 센서 모니터링 화면 데이터 갱신
 * ==================================================
 *
 * now_ms: 현재 시스템 시간
 * risk  : main.c에서 계산한 현재 위험 단계
 *
 * 이 함수는 직접 센서를 측정하지 않는다.
 *
 * Ring Buffer에 이미 저장된 최신 센서 샘플을
 * 조회하여 VGA에 출력하는 역할만 수행한다.
 */

static void live_update(uint32_t now_ms,
                        RiskLevel risk)
{
    /* Ring Buffer에서 조회할 최신 센서 샘플 */
    SensorSample sample;

    /* 현재 Ring Buffer에 저장된 샘플 개수 */
    uint32_t count = ring_buffer_count();

    /* 숫자 및 상태를 문자열로 변환하기 위한 배열 */
    char msg[64];

    /*
     * 현재 센서값과 초기 기준값 저장 배열
     *
     * 인덱스 0: 진동
     * 인덱스 1: 소음
     * 인덱스 2: 조도
     *
     * 배열로 관리하면 for문 하나로
     * 세 센서의 데이터를 모두 출력할 수 있다.
     */
    uint16_t vals[3];
    uint16_t bases[3];

    /* 센서별 VGA 문자 행 위치 */
    uint32_t rows[3] = {
        24U, 34U, 44U
    };

    /* 센서 배열 반복용 인덱스 */
    uint32_t i;


    /* ==============================================
     * A. UPTIME 출력
     * ==============================================
     *
     * [시험 대비]
     * MM:SS 형식으로 변경
     * 밀리초 단위 표시
     * 실행 시간 출력 변경
     */

    /*
     * 현재 시스템 시간을
     * 밀리초에서 초 단위로 변환한다.
     *
     * 예:
     * now_ms = 15300
     * now_ms / 1000 = 15
     *
     * 결과 문자열: "15 s"
     */
    (void)snprintf(
        msg,
        sizeof(msg),
        "%lu s",
        (unsigned long)(now_ms / 1000U)
    );

    /* 기존 시간 표시의 잔상을 제거하며 갱신 */
    text_field(13U, 10U, 16U, msg);


    /* ==============================================
     * B. Ring Buffer 최신 센서 샘플 조회
     * ============================================== */

    /*
     * Ring Buffer에서 count - 1 위치는
     * 현재 저장된 가장 최신 샘플이다.
     *
     * 다음 중 하나라도 참이면 샘플 조회 실패:
     *
     * 1. 저장된 샘플이 0개
     * 2. ring_buffer_get() 함수가 false 반환
     *
     * ||의 Short Circuit 특성으로
     * count가 0이면 count - 1을 계산하는
     * 뒤쪽 함수는 호출되지 않는다.
     *
     * 따라서 unsigned 언더플로를 방지한다.
     */
    if (count == 0U ||
        !ring_buffer_get(count - 1U, &sample))
    {
        /*
         * 유효한 샘플이 없는 경우
         * 세 센서의 VALUE, LIMIT, DELTA를
         * 모두 "---"로 출력한다.
         */
        for (i = 0U; i < 3U; ++i)
        {
            /* VALUE 열 */
            text_field(
                26U, rows[i], 12U, "---"
            );

            /* LIMIT 열 */
            text_field(
                44U, rows[i], 12U, "---"
            );

            /* DELTA 열 */
            text_field(
                62U, rows[i], 15U, "---"
            );
        }

        /*
         * 이전에 출력했던 위험 단계 색상 글자 제거
         *
         * NORMAL, CAUTION, DANGER는
         * Pixel Buffer에 그려진 색상 글자이다.
         *
         * text_field()만 사용해서는 지울 수 없으므로
         * 배경색 사각형으로 해당 영역을 덮는다.
         */
        pixels_rect(
            100U, 204U,
            230U, 225U,
            C_BG
        );

        /*
         * 유효한 센서 샘플이 없다는 상태 출력
         *
         * 이 문구는 Character Buffer에 출력된다.
         */
        text_field(
            22U, 53U, 20U, "NO SAMPLE"
        );

        /*
         * 유효한 샘플이 없으므로
         * 이후 센서값 및 위험 단계 출력을 생략한다.
         */
        return;
    }


    /* ==============================================
     * C. 최신 센서값 VALUE 설정
     * ============================================== */

    /* 진동 센서의 현재값 */
    vals[0] = sample.vibration;

    /* 소음 센서의 현재값 */
    vals[1] = sample.sound_level;

    /* 조도 센서의 현재값 */
    vals[2] = sample.light;


    /* ==============================================
     * D. 초기 평균값 LIMIT 설정
     * ============================================== */

    /*
     * main.c에서 초기 보정이 완료되었을 때
     * vga_set_baseline()으로 전달한 값을 사용한다.
     *
     * vals[]와 bases[]의 센서 배열 순서는
     * 반드시 서로 일치해야 한다.
     */
    bases[0] = s_base_v;
    bases[1] = s_base_s;
    bases[2] = s_base_l;


    /* ==============================================
     * E. VALUE / LIMIT / DELTA 출력
     * ==============================================
     *
     * [시험 대비]
     * DELTA 절댓값 표시
     * DELTA 변화율 표시
     * 센서 최대값 표시
     * 센서 막대그래프 추가
     */

    for (i = 0U; i < 3U; ++i)
    {
        /* ------------------------------------------
         * 1. 현재 측정값 VALUE 출력
         * ------------------------------------------ */

        /*
         * 현재 센서 측정값을
         * unsigned 십진수 문자열로 변환한다.
         */
        (void)snprintf(
            msg,
            sizeof(msg),
            "%u",
            (unsigned)vals[i]
        );

        /* 해당 센서의 VALUE 열 출력 */
        text_field(
            26U, rows[i], 12U, msg
        );

        /*
         * 초기 센서 기준값이 설정된 경우에만
         * LIMIT 및 DELTA를 계산한다.
         */
        if (s_have_baseline)
        {
            /* 부호를 포함한 센서 변화량 */
            int32_t delta;

            /* --------------------------------------
             * 2. 초기 평균값 LIMIT 출력
             * -------------------------------------- */

            (void)snprintf(
                msg,
                sizeof(msg),
                "%u",
                (unsigned)bases[i]
            );

            text_field(
                44U, rows[i], 12U, msg
            );


            /* --------------------------------------
             * 3. DELTA 계산
             * --------------------------------------
             *
             * DELTA = VALUE - LIMIT
             *
             * 양수: 초기 평균보다 증가
             * 음수: 초기 평균보다 감소
             * 0   : 초기 평균과 동일
             *
             * 이벤트 감지 임계값을 차감하지 않는다.
             */

            delta = signed_delta_u16(
                vals[i],
                bases[i]
            );


            /* --------------------------------------
             * 4. DELTA 문자열 변환 및 출력
             * --------------------------------------
             *
             * %+ld:
             * long 자료형 정수를 부호와 함께 출력
             *
             * 양수이면 + 부호 표시
             * 음수이면 - 부호 표시
             *
             * 예:
             * +200
             * -420
             * +0
             */

            (void)snprintf(
                msg,
                sizeof(msg),
                "%+ld",
                (long)delta
            );

            /* 해당 센서의 DELTA 열 갱신 */
            text_field(
                62U, rows[i], 15U, msg
            );
        }
        else
        {
            /*
             * 초기 센서 평균값을 계산하는 중이라면
             * LIMIT에는 CAL...을 표시한다.
             *
             * 아직 기준값이 없으므로
             * DELTA는 계산하지 않고 "---" 표시한다.
             */
            text_field(
                44U, rows[i], 12U, "CAL..."
            );

            text_field(
                62U, rows[i], 15U, "---"
            );
        }
    }


    /* ==============================================
     * F. 위험 단계 색상 출력
     * ==============================================
     *
     * main.c에서 계산한 위험 단계에 따라
     * VGA에 NORMAL / CAUTION / DANGER를 표시한다.
     *
     * [시험 대비]
     * 위험 단계 색상 변경
     * 위험 단계별 배경색 변경
     * 위험 단계 출력 위치 변경
     */

    /*
     * 이전 위험 단계 색상 글자 제거
     *
     * 예:
     * 기존 DANGER -> 새로운 NORMAL
     *
     * 이전 글자를 지우지 않고 새로운 글자를 그리면
     * 두 글자의 픽셀이 겹칠 수 있다.
     */
    pixels_rect(
        100U, 204U,
        230U, 225U,
        C_BG
    );

    /*
     * Character Buffer에 남아 있을 수 있는
     * CALIBRATING 등의 상태 문자열도 제거한다.
     */
    text_field(22U, 53U, 17U, "");

    /* 초기 센서 평균값이 아직 설정되지 않은 경우 */
    if (!s_have_baseline)
    {
        text_at(
            22U, 53U,
            "CALIBRATING"
        );
    }

    /* 위험 단계가 DANGER인 경우 */
    else if (risk == RISK_DANGER)
    {
        /* 빨간색 DANGER 출력 */
        color_word(
            108U, 207U,
            "DANGER", C_RED
        );
    }

    /* 위험 단계가 CAUTION인 경우 */
    else if (risk == RISK_CAUTION)
    {
        /* 노란색 CAUTION 출력 */
        color_word(
            108U, 207U,
            "CAUTION", C_YELLOW
        );
    }

    /* 위 조건에 해당하지 않으면 NORMAL 표시 */
    else
    {
        /* 녹색 NORMAL 출력 */
        color_word(
            108U, 207U,
            "NORMAL", C_GREEN
        );
    }
}
//MULTIPLE → SHOCK+SOUND 문제는 이 부분에서 수정

/* ==================================================
 * 14. 이벤트 플래그를 문자열로 변환
 * ==================================================
 *
 * 실제 이벤트 플래그를 VGA History 화면에
 * 표시할 문자열로 변환하는 함수이다.
 *
 * 실제 이벤트 플래그:
 *
 * EVENT_NONE  = 0 = 000
 * EVENT_SHOCK = 1 = 001
 * EVENT_SOUND = 2 = 010
 * EVENT_LIGHT = 4 = 100
 *
 * 복합 이벤트:
 *
 * SHOCK + SOUND = 3 = 011
 * SHOCK + LIGHT = 5 = 101
 * SOUND + LIGHT = 6 = 110
 * ALL           = 7 = 111
 *
 * 주의:
 * event_classify()가 반환하는 분류 코드와
 * 실제 event_flags는 서로 다른 값이다.
 *
 * 예:
 * LIGHT의 실제 플래그는 4이지만
 * 분류 코드는 3이다.
 *
 * [시험 대비: D-01]
 * MULTIPLE 대신 SHOCK+SOUND 등으로
 * 상세 이벤트 종류를 출력하는 문제에서
 * 수정해야 하는 핵심 함수이다.
 */

static const char *event_type_name(uint8_t flags)
{
    /*
     * == 연산은 두 값이 완전히 동일한지 확인한다.
     *
     * flags == EVENT_SHOCK:
     * SHOCK만 발생한 단일 이벤트를 의미한다.
     *
     * SHOCK + SOUND인 flags = 3은
     * 이 조건을 만족하지 않는다.
     */
    if (flags == EVENT_SHOCK)
        return "SHOCK";

    /*
     * SOUND 단일 이벤트인지 확인한다.
     *
     * 실제 플래그 값: 2
     */
    if (flags == EVENT_SOUND)
        return "SOUND";

    /*
     * LIGHT 단일 이벤트인지 확인한다.
     *
     * 실제 플래그 값: 4
     */
    if (flags == EVENT_LIGHT)
        return "LIGHT";

    /*
     * 위의 단일 이벤트 조건에 해당하지 않으면
     * 원본 코드에서는 모두 MULTIPLE로 표시한다.
     *
     * 따라서 3, 5, 6, 7뿐만 아니라
     * 0이나 잘못된 플래그도 전달된다면
     * MULTIPLE로 처리된다.
     *
     * 정상적인 History 데이터에는
     * 유효한 이벤트 플래그가 전달된다고 가정한다.
     *
     * [시험 대비]
     * 복합 이벤트 이름을 구분하려면
     * 이 함수에 switch문 또는 조건문을 추가한다.
     */
    return "MULTIPLE";
}


/* ==================================================
 * 15. History 화면 데이터 갱신
 * ==================================================
 *
 * Event History에 저장된 이벤트를
 * 최신순으로 최대 10개까지 VGA에 출력한다.
 *
 * 이 함수는 이벤트를 직접 감지하거나
 * 새로운 이벤트를 저장하지 않는다.
 *
 * 이미 event_history 모듈에 저장된
 * 이벤트를 조회하여 화면에 출력한다.
 *
 * 출력 순서:
 *
 * 1. 현재 저장된 이벤트 개수 조회
 * 2. 화면 출력 행 결정
 * 3. 이벤트 표시 순번 출력
 * 4. 이벤트 발생 시간 출력
 * 5. 이벤트 종류 출력
 * 6. 이벤트 변화량 출력
 * 7. 실제 저장 개수 출력
 *
 * [시험 대비]
 *
 * D-02: 이벤트 플래그 번호 출력
 * D-09: History 출력 순서 변경
 * D-10: 최근 5개만 표시
 * D-11: 특정 센서 History만 표시
 */

 /*
 * 필터링 결과 중 index번째 이벤트를 조회한다.
 *
 * index = 0:
 * 필터 조건에 맞는 가장 최근 이벤트
 *
 * 실제 History 배열은 변경하지 않는다.
 */
static bool history_get_filtered(
    uint32_t index,
    EventHistoryEntry *out)
{
    uint32_t count = event_history_count();
    uint32_t matched = 0U;
    uint32_t i;

    EventHistoryEntry entry;

    /* 실제 저장된 이벤트를 최신순으로 순회 */
    for (i = 0U; i < count; ++i)
    {
        /* 조회에 실패한 항목은 건너뜀 */
        if (!event_history_get(i, &entry))
        {
            continue;
        }

        /*
         * 필터가 ALL이 아니고
         * 해당 센서 플래그가 없다면 건너뛴다.
         *
         * 예:
         * 필터 = SHOCK(1)
         * 이벤트 = SHOCK+SOUND(3)
         * 3 & 1 = 1 -> 출력 대상
         */
        if (s_history_filter != EVENT_NONE &&
            (entry.event_flags & s_history_filter) == 0U)
        {
            continue;
        }

        /*
         * 필터링된 목록에서 원하는 순서에
         * 도달했다면 해당 이벤트 반환
         */
        if (matched == index)
        {
            *out = entry;
            return true;
        }

        /* 필터 조건을 만족한 항목 개수 증가 */
        matched++;
    }

    /* 해당 순서에 표시할 이벤트가 없음 */
    return false;
}

static void history_update(void)
{
    /*
     * 현재 History에 저장된 이벤트 개수
     *
     * EVENT_HISTORY_CAPACITY는 최대 저장 용량이다.
     * 현재 프로젝트에서는 최대 10개이다.
     *
     * count는 실제 저장된 이벤트 개수이다.
     *
     * 예:
     * 이벤트가 3번 저장되었다면 count = 3
     * 최대 용량 10과 실제 개수 3은 서로 다르다.
     */
    uint32_t count = event_history_count();

    /*
     * History 반복문에서 사용하는 인덱스
     *
     * i = 0부터 시작한다.
     */
    uint32_t i;

    /*
     * 숫자 또는 시간 정보를 문자열로 변환하기 위한
     * 임시 문자 배열이다.
     *
     * snprintf()의 결과를 저장한 후
     * text_field()를 사용하여 VGA에 출력한다.
     */
    char msg[40];


    /* ==============================================
     * A. History 전체 표시 행 반복
     * ============================================== */

    /*
     * 실제 저장 개수가 아닌 최대 저장 용량만큼
     * 반복하는 것이 중요하다.
     *
     * count가 3이어도 총 10개 행을 처리한다.
     *
     * 이유:
     * 저장되지 않은 나머지 7개 행에
     * "---"를 출력하기 위해서이다.
     *
     * 만약 i < count까지만 반복하면
     * History가 삭제된 경우 이전 이벤트의
     * 문자 데이터가 화면에 남을 수 있다.
     *
     * [시험 대비: D-10]
     * VGA에 최근 5개만 표시하는 문제에서는
     * 이 반복 범위가 수정 대상이다.
     */
    for (i = 0U;
         i < EVENT_HISTORY_CAPACITY;
         ++i)
    {
        /*
         * 현재 이벤트를 출력할 문자 행 위치
         *
         * 첫 번째 이벤트: row = 18
         * 두 번째 이벤트: row = 21
         * 세 번째 이벤트: row = 24
         *
         * 계산식:
         * row = 18 + i * 3
         *
         * 이벤트 사이에 3행 간격을 두어
         * 화면의 가독성을 높인다.
         *
         * 마지막 이벤트:
         * i = 9
         * row = 18 + 9 * 3 = 45
         *
         * 주의:
         * row는 픽셀 좌표가 아니라 문자 좌표이다.
         */
        uint32_t row = 18U + i * 3U;

        /*
         * 현재 조회할 이벤트 정보를 저장하는 구조체
         *
         * 아래 코드에서 사용하는 주요 멤버:
         *
         * entry.timestamp_ms:
         * 이벤트 발생 시각
         *
         * entry.event_flags:
         * 이벤트 종류의 실제 비트 플래그
         *
         * entry.delta:
         * 이벤트 발생 시 저장된 절댓값 변화량
         *
         * event_history_get()을 호출하면
         * 조회 결과가 이 구조체에 저장된다.
         */
        EventHistoryEntry entry;


        /* ------------------------------------------
         * B. 이벤트 번호 NO. 출력
         * ------------------------------------------ */

        /*
         * 배열 인덱스는 0부터 시작하지만
         * 사용자에게는 1부터 표시한다.
         *
         * i = 0 -> NO. 1
         * i = 1 -> NO. 2
         * ...
         * i = 9 -> NO. 10
         *
         * %2lu:
         * unsigned long 정수를 최소 2자리 폭으로 출력
         *
         * 숫자가 한 자리인 경우 앞에 공백이 추가된다.
         *
         * 화면의 NO.는 이벤트 고유 ID가 아니라
         * 현재 화면에서의 표시 순번이다.
         */
        (void)snprintf(
            msg,
            sizeof(msg),
            "%2lu",
            (unsigned long)(i + 1U)
        );

        /*
         * NO. 열에 이벤트 표시 순번 출력
         *
         * x = 3
         * y = row
         * width = 4
         *
         * text_field()를 사용하므로
         * 기존에 출력했던 문자도 함께 정리된다.
         */
        text_field(3U, row, 4U, msg);


        /* ------------------------------------------
         * C. 실제 이벤트 데이터 조회
         * ------------------------------------------ */

        /*
         * 다음 두 조건을 모두 만족해야
         * 저장된 이벤트가 존재하는 것으로 처리한다.
         *
         * 조건 1: i < count
         *
         * 현재 인덱스가 실제 저장 개수보다
         * 작은지 먼저 검사한다.
         *
         * 예:
         * count = 3이면 유효 인덱스는 0, 1, 2이다.
         *
         * 조건 2: event_history_get(i, &entry)
         *
         * 해당 인덱스에 저장된 이벤트를 조회한다.
         *
         * 조회 성공: true 반환
         * 조회 실패: false 반환
         *
         * &entry는 entry 구조체의 주소이다.
         * 조회 함수가 해당 주소에 결과를 저장한다.
         *
         * event_history_get(0):
         * 가장 최근 이벤트
         *
         * event_history_get(1):
         * 두 번째로 최근에 발생한 이벤트
         *
         * event_history_get(count - 1):
         * 현재 저장된 이벤트 중 가장 오래된 이벤트
         *
         * && 연산의 Short Circuit 특성 때문에
         * i < count가 거짓이라면
         * event_history_get()은 호출하지 않는다.
         *
         * [시험 대비: D-09]
         * 오래된 이벤트부터 출력하려면
         * 조회 인덱스 i를 count - 1U - i로 변경한다.
         *
         * [시험 대비: D-11]
         * 특정 센서의 이벤트만 출력하려면
         * 이 부분에 이벤트 필터링 기능을 추가한다.
         */
        if (history_get_filtered(i, &entry))
        {
            /* ======================================
             * 1. TIME: 이벤트 발생 시각 출력
             * ====================================== */

            /*
             * timestamp_ms는 이벤트 발생 시각을
             * 밀리초 단위로 저장한 값이다.
             *
             * 초와 밀리초를 분리하여 표시한다.
             *
             * 초:
             * timestamp_ms / 1000
             *
             * 밀리초:
             * timestamp_ms % 1000
             *
             * 예:
             * timestamp_ms = 12345
             *
             * 12345 / 1000 = 12
             * 12345 % 1000 = 345
             *
             * 결과: "12.345 s"
             *
             * %lu:
             * unsigned long 십진수 출력
             *
             * %03lu:
             * 최소 3자리 폭으로 출력하고
             * 부족한 자리는 0으로 채운다.
             *
             * 예:
             * timestamp_ms = 12005
             * 결과: "12.005 s"
             *
             * 이 시각은 실제 시계의 시각이 아니라
             * 시스템 실행 이후 이벤트 발생 시각이다.
             */
            (void)snprintf(
                msg,
                sizeof(msg),
                "%lu.%03lu s",
                (unsigned long)(
                    entry.timestamp_ms / 1000U
                ),
                (unsigned long)(
                    entry.timestamp_ms % 1000U
                )
            );

            /*
             * TIME 열에 이벤트 발생 시각 출력
             *
             * x = 17
             * y = row
             * width = 18
             */
            text_field(
                17U, row, 18U, msg
            );


            /* ======================================
             * 2. TYPE: 이벤트 종류 출력
             * ====================================== */

            /*
             * History에 저장된 실제 이벤트 플래그를
             * event_type_name()에 전달한다.
             *
             * 예:
             *
             * entry.event_flags = 1
             * event_type_name(1) -> "SHOCK"
             *
             * entry.event_flags = 4
             * event_type_name(4) -> "LIGHT"
             *
             * entry.event_flags = 3
             * event_type_name(3) -> "MULTIPLE"
             *
             * 현재 원본에서는 복합 이벤트의
             * 세부 조합을 구분하지 않는다.
             *
             * TYPE 열의 출력 폭은 18문자이다.
             *
             * "SHOCK+SOUND"       : 11문자
             * "SHOCK+LIGHT"       : 11문자
             * "SOUND+LIGHT"       : 11문자
             * "SHOCK+SOUND+LIGHT" : 17문자
             *
             * 따라서 복합 이벤트 이름을 상세하게
             * 변경해도 기존 출력 영역에 들어간다.
             *
             * [시험 대비: D-01]
             * 상세 이벤트 종류 출력은
             * event_type_name()을 수정하면 된다.
             *
             * [시험 대비: D-02]
             * 이벤트 이름 대신 실제 플래그 번호를
             * 출력하는 문제에서는 이 부분을 수정한다.
             */
            text_field(
                39U, row, 18U,
                event_type_name(entry.event_flags)
            );


            /* ======================================
             * 3. DELTA: 이벤트 변화량 출력
             * ====================================== */

            /*
             * entry.delta는 이벤트 발생 시점에
             * 계산되어 History에 저장된 값이다.
             *
             * VGA에서 다시 센서값을 가져와
             * 변화량을 계산하는 것이 아니다.
             *
             * 실시간 화면과 History의 차이:
             *
             * 실시간 화면:
             * 현재 센서값 - 초기 평균값
             *
             * 양수와 음수를 모두 표시한다.
             *
             * 예:
             * 현재값 = 800
             * 기준값 = 1220
             *
             * DELTA = -420
             *
             * History 화면:
             * 저장된 절댓값 변화량 사용
             *
             * 위와 같은 이벤트가 저장되었다면
             * DELTA = 420으로 표시할 수 있다.
             *
             * 단일 이벤트:
             * 해당 센서의 절댓값 변화량을 저장한다.
             *
             * 복합 이벤트:
             * 해당 센서들의 절댓값 변화량 중
             * 가장 큰 값을 저장한다.
             *
             * 주의:
             * 기존 저장 형식에는 증가/감소 방향이
             * 포함되어 있지 않다.
             *
             * 따라서 History에서 음수 또는 양수 방향을
             * 다시 표현하려면 저장 모듈에서부터
             * 자료형과 기록 방식을 변경해야 한다.
             *
             * %u를 사용하여 부호 없이
             * 절댓값 변화량만 문자열로 변환한다.
             */
            (void)snprintf(
                msg,
                sizeof(msg),
                "%u",
                (unsigned)entry.delta
            );

            /*
             * DELTA 열에 저장된 변화량 출력
             *
             * x = 62
             * y = row
             * width = 15
             */
            text_field(
                62U, row, 15U, msg
            );
        }


        /* ------------------------------------------
         * D. 저장되지 않은 이벤트 행 처리
         * ------------------------------------------ */

        else
        {
            /*
             * 실제 이벤트가 저장되지 않았거나
             * event_history_get()이 실패한 경우이다.
             *
             * NO. 열은 기존에 출력한 번호를 유지하고
             * TIME, TYPE, DELTA를 모두 "---"로 표시한다.
             *
             * 예:
             *
             * NO. TIME       TYPE    DELTA
             *  1  12.345 s  SHOCK   800
             *  2  ---       ---     ---
             *
             * [시험 대비]
             *
             * KEY1으로 History를 삭제하면
             * count가 0이 된다.
             *
             * 그러면 모든 이벤트 행이
             * 이 else 블록에서 처리되어
             * 이전 데이터가 화면에서 제거된다.
             */

            /* TIME 열 초기화 */
            text_field(
                17U, row, 18U, "---"
            );

            /* TYPE 열 초기화 */
            text_field(
                39U, row, 18U, "---"
            );

            /* DELTA 열 초기화 */
            text_field(
                62U, row, 15U, "---"
            );
        }
    }


    /* ==============================================
     * E. History 저장 개수 출력
     * ============================================== */

    /*
     * 현재 실제 저장된 이벤트 개수와
     * 최대 저장 용량을 함께 표시한다.
     *
     * count:
     * 현재 저장되어 있는 이벤트 개수
     *
     * EVENT_HISTORY_CAPACITY:
     * 최대 저장 가능한 이벤트 개수
     *
     * 예:
     * 이벤트가 없는 경우: STORED: 0 / 10
     * 이벤트가 3개인 경우: STORED: 3 / 10
     * 저장 공간이 가득 찬 경우: STORED: 10 / 10
     *
     * 주의:
     * count는 시스템 실행 이후 발생한
     * 전체 누적 이벤트 횟수가 아니다.
     *
     * History에 현재 보관된 이벤트 개수이다.
     *
     * 최대 용량을 초과하여 이벤트가 발생해도
     * History 개수는 최대 용량까지만 표시된다.
     *
     * 오른쪽 상단 HISTORY 문구는
     * 현재 화면의 종류를 나타낸다.
     *
     * STORED는 실제 저장 상태를 나타낸다.
     */
    (void)snprintf(
        msg,
        sizeof(msg),
        "STORED: %lu / %u",
        (unsigned long)count,
        (unsigned)EVENT_HISTORY_CAPACITY
    );

    /*
     * 화면 하단 57행에 저장 개수 출력
     *
     * 기존 문자열이 남지 않도록
     * 30문자 폭으로 갱신한다.
     */
    text_field(3U, 57U, 30U, msg);
}

/* ==================================================
 * 16. VGA 모듈 초기화
 * ==================================================
 *
 * 시스템 시작 시 main.c에서 한 번 호출한다.
 *
 * 초기 화면:
 * SENSOR MONITOR
 *
 * 초기 상태:
 *
 * 현재 화면 = 실시간 화면
 * 초기 기준값 = 없음
 * 위험 단계 = NORMAL
 * VGA 갱신 기록 = 없음
 *
 * 초기 센서 측정이 완료되기 전에는
 * 기준값과 DELTA를 정상 수치로 출력하지 않는다.
 */

void vga_init(void)
{
    /*
     * 프로그램 시작 시 기본 화면을
     * 실시간 센서 모니터링 화면으로 설정한다.
     *
     * [시험 대비]
     * 최초 화면을 History로 변경하는 문제에서는
     * 이 값과 아래 최초 데이터 출력 함수를
     * 함께 수정해야 한다.
     *
     * main.c의 초기 selected_screen 상태도
     * 같은 화면으로 설정해야 한다.
     */
    s_screen = VGA_SCREEN_REALTIME;

    /*
     * 현재 화면의 배경과 제목을
     * 전체적으로 다시 그려야 하는 상태로 설정한다.
     */
    s_full_redraw = true;

    /*
     * 아직 주기적인 VGA 갱신 기록이 없으므로
     * false로 초기화한다.
     *
     * 다음 vga_update()에서는
     * 1초가 지나지 않았더라도 즉시 데이터를 출력한다.
     */
    s_have_update = false;

    /* 마지막 VGA 갱신 시각 초기화 */
    s_last_update_ms = 0U;

    /*
     * 아직 초기 5초 센서 평균값이 계산되지 않았으므로
     * 기준값 보정 완료 여부를 false로 설정한다.
     */
    s_have_baseline = false;

    /*
     * 센서별 초기 평균값 저장 변수 초기화
     *
     * s_base_v: 진동
     * s_base_l: 조도
     * s_base_s: 소음
     *
     * 실제 기준값은 나중에
     * vga_set_baseline()에서 설정한다.
     */
    s_base_v = 0U;
    s_base_l = 0U;
    s_base_s = 0U;

    /*
     * 실시간 화면의 기본 레이아웃을 즉시 출력한다.
     *
     * 수행 작업:
     *
     * 1. 전체 Pixel Buffer 배경색 채우기
     * 2. 전체 Character Buffer 초기화
     * 3. SENSOR MONITOR 제목 출력
     * 4. 센서별 행 및 열 제목 출력
     * 5. 구분선 출력
     * 6. LIVE 상태 표시
     */
    background_for_screen();

    /*
     * 위에서 화면의 전체 레이아웃을 출력했으므로
     * 전체 다시 그리기 요청을 해제한다.
     *
     * 다음 vga_update()에서는
     * 불필요한 배경 전체 초기화를 하지 않는다.
     */
    s_full_redraw = false;

    /*
     * 실시간 화면의 최초 데이터 출력
     *
     * now_ms = 0
     * risk = RISK_NORMAL
     *
     * s_have_baseline이 false이므로
     * 실제 초기 평균값은 아직 출력되지 않는다.
     *
     * Ring Buffer에 샘플이 없다면:
     *
     * VALUE = ---
     * LIMIT = ---
     * DELTA = ---
     * RISK  = NO SAMPLE
     *
     * 샘플은 있지만 보정이 완료되지 않았다면:
     *
     * VALUE = 현재 센서값
     * LIMIT = CAL...
     * DELTA = ---
     * RISK  = CALIBRATING
     */
    live_update(0U, RISK_NORMAL);
}


/* ==================================================
 * 17. VGA 화면 선택 함수
 * ==================================================
 *
 * main.c에서 KEY 입력에 따라 호출한다.
 *
 * 기존 버튼 동작:
 *
 * KEY2:
 * VGA_SCREEN_REALTIME 선택
 *
 * KEY3:
 * VGA_SCREEN_HISTORY 선택
 *
 * 이 함수는 화면을 직접 다시 그리지 않고
 * 다음 vga_update()에서 처리할 상태를 설정한다.
 *
 * [시험 대비]
 *
 * D-14: KEY 하나로 화면 전환
 * D-15: 일정 시간마다 자동 화면 전환
 * D-16: 이벤트 발생 시 자동 화면 전환
 * D-17: 이벤트 발생 즉시 VGA 갱신
 */

void vga_set_screen(VgaScreen screen)
{
    /*
     * 전달된 화면 번호가
     * 지원하는 화면 종류인지 검사한다.
     *
     * 현재 지원 화면:
     *
     * VGA_SCREEN_REALTIME
     * VGA_SCREEN_HISTORY
     *
     * 전달된 화면이 두 종류 모두 아니라면
     * 잘못된 화면 번호이므로 무시한다.
     *
     * && 연산을 사용해야 한다.
     *
     * 두 화면 중 하나라도 유효하면
     * 이 조건을 만족하지 않는다.
     */
    if (screen != VGA_SCREEN_REALTIME &&
        screen != VGA_SCREEN_HISTORY)
    {
        return;
    }


    /* ==============================================
     * A. 현재 화면과 같은 화면을 요청한 경우
     * ============================================== */

    /*
     * 예:
     * 현재 화면 = HISTORY
     * 요청 화면 = HISTORY
     *
     * 화면 자체가 변경되지 않았으므로
     * 제목과 배경을 전체적으로 다시 그릴 필요는 없다.
     *
     * 하지만 최신 이벤트 데이터는
     * 즉시 다시 출력할 수 있어야 한다.
     */
    if (screen == s_screen)
    {
        /*
         * 이전 갱신 기록을 무효화한다.
         *
         * 다음 vga_update()에서
         * VGA_REFRESH_INTERVAL_MS 조건을 건너뛰고
         * 현재 화면 데이터를 즉시 출력한다.
         *
         * [시험 대비: D-17]
         *
         * 새로운 이벤트를 저장한 직후
         * 현재 화면을 다시 전달하면
         * 즉시 화면 갱신을 요청할 수 있다.
         *
         * 예:
         * vga_set_screen(VGA_SCREEN_HISTORY);
         *
         * KEY1으로 History를 삭제했을 때에도
         * 이 기능을 이용할 수 있다.
         */
        s_have_update = false;

        /*
         * 동일한 화면이므로
         * 전체 다시 그리기 요청 없이 종료한다.
         */
        return;
    }


    /* ==============================================
     * B. 현재 화면과 다른 화면을 요청한 경우
     * ============================================== */

    /*
     * 새로운 화면 종류를 저장한다.
     *
     * 예:
     * 이전 화면 = REALTIME
     * 새로운 화면 = HISTORY
     */
    s_screen = screen;

    /*
     * 서로 다른 화면은 레이아웃이 다르므로
     * 전체 화면을 다시 그려야 한다.
     *
     * SENSOR MONITOR -> LAST EVENT
     *
     * 기존 센서 표와 색상 글자를 지우고
     * History 화면의 제목과 표를 출력해야 한다.
     *
     * 다음 vga_update()에서
     * background_for_screen()이 호출된다.
     */
    s_full_redraw = true;
}


/* ==================================================
 * 18. 초기 센서 기준값 설정
 * ==================================================
 *
 * main.c에서 초기 5초 동안 센서를 측정한 뒤
 * 계산된 평균값을 VGA 모듈에 전달한다.
 *
 * 매개변수 순서:
 *
 * vibration_base : 진동 평균값
 * light_base     : 조도 평균값
 * sound_base     : 소음 평균값
 *
 * 주의:
 *
 * 함수 매개변수의 순서는 진동, 조도, 소음이다.
 *
 * live_update()의 배열 순서인
 * 진동, 소음, 조도와 다르므로 주의해야 한다.
 */

void vga_set_baseline(
    uint16_t vibration_base,
    uint16_t light_base,
    uint16_t sound_base)
{
    /*
     * 전달받은 센서 평균값을
     * VGA 내부 상태 변수에 저장한다.
     *
     * 이후 live_update()에서
     * LIMIT 값으로 사용한다.
     */

    /* 진동 센서 초기 평균값 저장 */
    s_base_v = vibration_base;

    /* 조도 센서 초기 평균값 저장 */
    s_base_l = light_base;

    /* 소음 센서 초기 평균값 저장 */
    s_base_s = sound_base;

    /*
     * 초기 센서 기준값 설정이 완료되었음을 표시한다.
     *
     * 이후에는 CAL... 대신
     * 실제 초기 평균값을 LIMIT 열에 출력한다.
     *
     * 또한 VALUE - LIMIT 계산을 통해
     * 부호 있는 DELTA를 출력할 수 있다.
     */
    s_have_baseline = true;

    /*
     * 기준값이 설정되었으므로
     * VGA 전체 화면 갱신을 요청한다.
     *
     * 다음 vga_update()에서
     * 배경과 기존 문자열을 다시 출력한다.
     *
     * [시험 대비]
     *
     * 실행 중 기준값 재설정 문제에서
     * 이 함수를 다시 호출할 수 있다.
     *
     * 단, 이 함수는 VGA가 사용하는
     * 표시용 기준값만 변경한다.
     *
     * 실제 이벤트 감지 기준값과 위험도 기준값은
     * 각각 해당 모듈에서도 변경해야 한다.
     */
    s_full_redraw = true;
}


/* ==================================================
 * 19. VGA 메인 갱신 함수
 * ==================================================
 *
 * main.c의 while(1) 반복문에서 계속 호출된다.
 *
 * 입력:
 *
 * now_ms:
 * 현재 시스템 시간(ms)
 *
 * risk:
 * main.c에서 계산한 현재 위험 단계
 *
 * 이 함수의 핵심 역할:
 *
 * 1. 전체 화면 재출력 여부 확인
 * 2. 이전 VGA 갱신 시각 확인
 * 3. 현재 화면 데이터 갱신
 *
 * 센서 측정 주기:
 * 10ms
 *
 * VGA 데이터 갱신 주기:
 * 1000ms
 *
 * 두 기능은 서로 다른 주기로 동작한다.
 *
 * [시험 대비]
 *
 * D-03: VGA 갱신 속도 조절
 * D-08: 위험 단계별 VGA 배경색 변경
 * D-15: VGA 자동 전환
 * D-16: 이벤트 발생 시 화면 전환
 * D-17: 즉시 화면 갱신
 */

void vga_update(uint32_t now_ms,
                RiskLevel risk)
{
    /* ==============================================
     * A. 전체 화면을 다시 그려야 하는지 확인
     * ============================================== */

    /*
     * s_full_redraw가 true가 되는 경우:
     *
     * 1. 실시간 화면에서 History 화면으로 변경
     * 2. History 화면에서 실시간 화면으로 변경
     * 3. 초기 센서 기준값 설정
     *
     * 이 경우 기존 화면의 레이아웃과 문자를
     * 전부 지우고 다시 출력해야 한다.
     */
    if (s_full_redraw)
    {
        /*
         * 현재 선택된 화면에 따라
         * 기본 레이아웃을 다시 출력한다.
         *
         * Pixel Buffer:
         * 배경색, 구분선, 색상 글자 출력
         *
         * Character Buffer:
         * 화면 제목, 열 제목, 안내 문구 출력
         */
        background_for_screen();

        /*
         * 전체 화면 다시 그리기가 끝났으므로
         * 요청 상태를 false로 변경한다.
         *
         * 이 코드가 없으면 메인 루프마다
         * VGA 화면 전체를 다시 그리게 된다.
         *
         * 전체 화면 초기화는 연산량이 많기 때문에
         * 센서 측정이나 오디오 출력이 지연될 수 있다.
         */
        s_full_redraw = false;

        /*
         * 화면 배경을 새로 그렸으므로
         * 센서값 또는 History 데이터도
         * 즉시 출력해야 한다.
         *
         * 이전 갱신 기록을 false로 설정하여
         * 아래 갱신 주기 조건을 건너뛰게 한다.
         */
        s_have_update = false;
    }


    /* ==============================================
     * B. VGA 데이터 갱신 주기 확인
     * ==============================================
     *
     * [시험 대비: D-03]
     * VGA 갱신 속도 조절의 핵심 부분이다.
     */

    /*
     * 다음 두 조건을 모두 만족하면
     * 이번 함수에서는 화면을 갱신하지 않는다.
     *
     * 조건 1:
     * s_have_update == true
     *
     * 이전에 화면을 갱신한 기록이 존재한다.
     *
     * 조건 2:
     * now_ms - s_last_update_ms
     *     < VGA_REFRESH_INTERVAL_MS
     *
     * 마지막 화면 갱신 이후
     * 지정된 시간이 지나지 않았다.
     *
     * 예:
     *
     * 마지막 갱신 시각 = 2000ms
     * 현재 시스템 시간 = 2500ms
     *
     * 경과시간 = 500ms
     *
     * VGA_REFRESH_INTERVAL_MS = 1000ms
     *
     * 500 < 1000이므로 화면을 갱신하지 않는다.
     *
     * s_have_update가 false라면
     * 첫 번째 조건이 거짓이므로
     * 시간에 관계없이 화면을 즉시 갱신한다.
     *
     * uint32_t 시간 차를 사용하여
     * 시스템 타이머의 오버플로를 고려한다.
     */
    if (s_have_update &&
        (uint32_t)(
            now_ms - s_last_update_ms
        ) < VGA_REFRESH_INTERVAL_MS)
    {
        /*
         * 현재 VGA 데이터 갱신 시간이 아니므로
         * 아무것도 출력하지 않고 종료한다.
         *
         * delay()를 사용하지 않는 이유:
         *
         * 1초 동안 기다리면 main.c의
         * 다른 센서 측정 및 KEY 처리 등이
         * 지연될 수 있기 때문이다.
         */
        return;
    }

    /*
     * 여기까지 왔다는 것은
     * 이번 화면을 갱신해야 한다는 의미이다.
     *
     * 현재 시스템 시간을
     * 마지막 VGA 갱신 시각으로 저장한다.
     */
    s_last_update_ms = now_ms;

    /*
     * VGA 갱신 기록이 존재하는 상태로 설정한다.
     *
     * 다음 호출부터는 갱신 주기 조건이 적용된다.
     */
    s_have_update = true;


    /* ==============================================
     * C. 현재 선택된 화면의 데이터 출력
     * ============================================== */

    /*
     * 현재 선택된 화면이 실시간 화면인 경우
     * 최신 센서 데이터를 출력한다.
     */
    if (s_screen == VGA_SCREEN_REALTIME)
    {
        /*
         * live_update()의 역할:
         *
         * 1. UPTIME 출력
         * 2. Ring Buffer 최신 샘플 조회
         * 3. 센서별 VALUE 출력
         * 4. 초기 평균값 LIMIT 출력
         * 5. DELTA 계산 및 출력
         * 6. 위험 단계 색상 글자 출력
         *
         * risk는 main.c에서 계산한 값을 그대로 사용한다.
         *
         * VGA 모듈이 별도로 위험 단계를
         * 계산하지 않는다.
         */
        live_update(now_ms, risk);
    }


    /*
     * 실시간 화면이 아닌 경우에는
     * History 화면 데이터를 출력한다.
     *
     * vga_set_screen()에서 유효한 화면만
     * 선택할 수 있도록 검사했으므로
     * 정상적인 상태에서는 HISTORY에 해당한다.
     */
    else
    {
        /*
         * history_update()의 역할:
         *
         * 1. 저장된 이벤트 개수 조회
         * 2. 최대 10개 이벤트 최신순 출력
         * 3. 이벤트 발생 시각 출력
         * 4. 이벤트 종류 출력
         * 5. 절댓값 변화량 출력
         * 6. 실제 저장 개수 출력
         *
         * History 화면에서는
         * 현재 실시간 위험도를 별도로 출력하지 않는다.
         */
        history_update();
    }
}

/* ================= END OF VGA.C ================= */
void vga_next_history_filter(void)
{
    /* 현재 필터에 따라 다음 필터 선택 */
    switch (s_history_filter)
    {
        case EVENT_NONE:
            s_history_filter = EVENT_SHOCK;
            break;

        case EVENT_SHOCK:
            s_history_filter = EVENT_SOUND;
            break;

        case EVENT_SOUND:
            s_history_filter = EVENT_LIGHT;
            break;

        default:
            s_history_filter = EVENT_NONE;
            break;
    }

    /* 다음 VGA update에서 즉시 필터 결과 출력 */
    s_have_update = false;
}


//vga.h
/* History 표시 필터를 다음 단계로 전환 */
//void vga_next_history_filter(void);

//main.c KEY3 처리 블록 전체 교체
//if ((keys & KEY_EVENT_VIEW_HISTORY) != 0U)
//{
    /*
     * 현재 History 화면을 보고 있다면
     * 다음 센서 필터로 변경한다.
     */
//    if (selected_screen == UI_SCREEN_HISTORY)
//    {
//        vga_next_history_filter();
//    }
//    else
//    {
        /* 실시간 화면에서 누르면 History 화면으로 이동 */
//        selected_screen = UI_SCREEN_HISTORY;
//        vga_set_screen(VGA_SCREEN_HISTORY);
//    }
//}