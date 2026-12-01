vga.c 전역변수 추가
/*
 * VGA 화면의 데이터 갱신 간격
 *
 * 기존 1000ms 상수를 기본값으로 사용하되
 * 실행 중 버튼으로 변경할 수 있도록 변수화한다.
 */
static uint32_t s_refresh_interval_ms =
    VGA_REFRESH_INTERVAL_MS;


새로운 함수 추가
void vga_speed_up(void)
{
    /*
     * 갱신 간격을 절반으로 감소
     * 1000 -> 500 -> 250 -> 125ms
     */
    if (s_refresh_interval_ms > 125U)
    {
        s_refresh_interval_ms /= 2U;

        /* 최소 갱신 간격 제한 */
        if (s_refresh_interval_ms < 125U)
        {
            s_refresh_interval_ms = 125U;
        }
    }

    /*
     * 이전 화면 갱신 기록을 무효화하여
     * 다음 vga_update()에서 즉시 갱신한다.
     */
    s_have_update = false;
}

void vga_speed_down(void)
{
    /*
     * 갱신 간격을 2배 증가
     * 1000 -> 2000 -> 4000ms
     */
    if (s_refresh_interval_ms < 4000U)
    {
        s_refresh_interval_ms *= 2U;

        /* 최대 갱신 간격 제한 */
        if (s_refresh_interval_ms > 4000U)
        {
            s_refresh_interval_ms = 4000U;
        }
    }

    /* 변경된 간격 적용 전에 즉시 화면 갱신 */
    s_have_update = false;
}


vga_init()에 추가
/* 시스템 초기화 시 기본 화면 갱신 속도 복원 */
s_refresh_interval_ms = VGA_REFRESH_INTERVAL_MS;


vga_update() 1550행 부근 수정
/*
 * 강제 갱신 요청이 없고
 * 마지막 갱신 이후 지정된 시간이 지나지 않았다면
 * 화면을 다시 그리지 않고 종료한다.
 */
if (s_have_update &&
    (uint32_t)(now_ms - s_last_update_ms)
        < s_refresh_interval_ms)
{
    return;
}

/*
 * 아래의 기존 마지막 갱신 시각 저장 및
 * live_update(), history_update() 호출은 유지한다.
 */


vga.h
/* 화면 데이터 갱신 속도 조절 API */
void vga_speed_up(void);
void vga_speed_down(void);


main.c 기존 KEY2·KEY3 처리 블록 교체
/* KEY2: VGA 갱신 속도 2배 증가 */
if ((keys & KEY_EVENT_VIEW_LIVE) != 0U)
{
    vga_speed_up();
}

/* KEY3: VGA 갱신 속도 1/2배 감소 */
if ((keys & KEY_EVENT_VIEW_HISTORY) != 0U)
{
    vga_speed_down();
}


화면 갱신 주기만 변경하는 문제이므로 timer.c와 10ms 센서 측정 주기는 수정하면 안 돼.