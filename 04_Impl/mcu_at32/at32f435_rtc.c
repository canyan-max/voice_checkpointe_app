/**
 **************************************************************************************************
 *@file               :   at32f435_rtc.c
 *@brief              :   Drive the AT32F435 external-crystal calendar.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes --------------------------------------------------------------------------------------*/
#include <stdbool.h>
#include "at32f435_437_crm.h"
#include "at32f435_437_ertc.h"
#include "at32f435_437_exint.h"
#include "at32f435_437_pwc.h"
#include "plat_rtc.h"
#include "plat_sys.h"

/* define ----------------------------------------------------------------------------------------*/
#define RTC_CRYSTAL_START_TIMEOUT_MS (2000U)
#define RTC_ALARM_WRITE_TIMEOUT_MS (2U)
#define RTC_LEXT_DIV_A (127U)
#define RTC_LEXT_DIV_B (255U)
#define RTC_YEAR_BASE (2000U)
#define RTC_DAY_S (86400U)

/* typedef ---------------------------------------------------------------------------------------*/

/* variables -------------------------------------------------------------------------------------*/
static bool s_ready;
/* The vector writes the count; the serialized task path advances the read cursor. */
static volatile uint32_t s_alarm_irq_count;
static volatile uint32_t s_alarm_irq_seen;

/* private functions -----------------------------------------------------------------------------*/
static uint8_t rtc_weekday(const plat_rtc_time_t *p_time) {
    static const uint16_t s_days_before_month[] = {0U,   31U,  59U,  90U,  120U, 151U,
                                                   181U, 212U, 243U, 273U, 304U, 334U};
    const uint32_t        year                  = p_time->year - RTC_YEAR_BASE;
    uint32_t days = year * 365U + (year + 3U) / 4U + s_days_before_month[p_time->month - 1U] +
                    p_time->day - 1U;
    if ((0U == year % 4U) && (p_time->month > 2U)) {
        days++;
    }
    /* 2000-01-01 was Saturday; ERTC uses Monday=1 through Sunday=7. */
    return (days + 5U) % 7U + 1U;
}

static bool rtc_alarm_disable(void) {
    /* The vendor helper waits on the same flag with a large loop limit. */
    ertc_write_protect_disable();
    ERTC->ctrl_bit.alaen = 0U;
    ertc_write_protect_enable();
    const uint32_t start_ms = plat_tick_get_ms();
    while (RESET == ertc_flag_get(ERTC_ALAWF_FLAG)) {
        if (plat_tick_get_ms() - start_ms >= RTC_ALARM_WRITE_TIMEOUT_MS) {
            return false;
        }
    }
    return true;
}

/* exported functions ----------------------------------------------------------------------------*/
void plat_rtc_init(void) {
    pwc_battery_powered_domain_access(TRUE);
    const uint32_t source = CRM->bpdc_bit.ertcsel;
    if ((CRM_ERTC_CLOCK_NOCLK != source) && (CRM_ERTC_CLOCK_LEXT != source)) {
        /* Reset the backup domain to migrate a board that used a different clock. */
        crm_battery_powered_domain_reset(TRUE);
        crm_battery_powered_domain_reset(FALSE);
    }
    if (0U == CRM->bpdc_bit.lexten) {
        crm_lext_bypass(FALSE);
        crm_clock_source_enable(CRM_CLOCK_SOURCE_LEXT, TRUE);
    }

    const uint32_t start_ms = plat_tick_get_ms();
    while (RESET == crm_flag_get(CRM_LEXT_STABLE_FLAG)) {
        if ((plat_tick_get_ms() - start_ms) >= RTC_CRYSTAL_START_TIMEOUT_MS) {
            pwc_battery_powered_domain_access(FALSE);
            return;
        }
    }

    if (CRM_ERTC_CLOCK_LEXT != CRM->bpdc_bit.ertcsel) {
        crm_ertc_clock_select(CRM_ERTC_CLOCK_LEXT);
    }
    crm_ertc_clock_enable(TRUE);
    if (CRM_ERTC_CLOCK_LEXT == CRM->bpdc_bit.ertcsel) {
        /* Refresh the calendar shadow registers without changing the date or time. */
        ertc_write_protect_disable();
        s_ready = (SUCCESS == ertc_wait_update());
        ertc_write_protect_enable();
    }
    pwc_battery_powered_domain_access(FALSE);
    if (s_ready) {
        /* Use the generator's NVIC setting but keep the line masked until A is armed. */
        exint_init_type line = {
            .line_select   = EXINT_LINE_17,
            .line_enable   = TRUE,
            .line_mode     = EXINT_LINE_INTERRUPT,
            .line_polarity = EXINT_TRIGGER_RISING_EDGE,
        };
        exint_init(&line);
        exint_interrupt_enable(EXINT_LINE_17, FALSE);
        exint_flag_clear(EXINT_LINE_17);
    }
}

platform_err_t plat_rtc_set(const plat_rtc_time_t *p_time) {
    if ((NULL == p_time) || (p_time->year < RTC_YEAR_BASE) ||
        (p_time->year >= RTC_YEAR_BASE + 100U) || (0U == p_time->month) || (p_time->month > 12U) ||
        (0U == p_time->day) || (p_time->day > 31U) || (p_time->hour > 23U) ||
        (p_time->minute > 59U) || (p_time->second > 59U)) {
        return PLATFORM_ERR_PARAM;
    }
    if (!s_ready || (RESET == crm_flag_get(CRM_LEXT_STABLE_FLAG))) {
        return PLATFORM_ERR_HW;
    }

    ertc_reg_time_type time = {0};
    ertc_reg_date_type date = {0};
    time.time_bit.h         = ertc_num_to_bcd(p_time->hour);
    time.time_bit.m         = ertc_num_to_bcd(p_time->minute);
    time.time_bit.s         = ertc_num_to_bcd(p_time->second);
    date.date_bit.y         = ertc_num_to_bcd(p_time->year - RTC_YEAR_BASE);
    date.date_bit.m         = ertc_num_to_bcd(p_time->month);
    date.date_bit.d         = ertc_num_to_bcd(p_time->day);
    date.date_bit.wk        = rtc_weekday(p_time);

    platform_err_t ret = PLATFORM_ERR_TIMEOUT;
    pwc_battery_powered_domain_access(TRUE);
    ertc_write_protect_disable();
    if (SUCCESS == ertc_init_mode_enter()) {
        ERTC->ctrl_bit.hm   = ERTC_HOUR_MODE_24;
        ERTC->ctrl_bit.dren = 0U;
        ERTC->div_bit.diva  = RTC_LEXT_DIV_A;
        ERTC->div_bit.divb  = RTC_LEXT_DIV_B;
        /* Update date and time together, including around midnight. */
        ERTC->date = date.date;
        ERTC->time = time.time;
        ertc_init_mode_exit();
        if (SUCCESS == ertc_wait_update()) {
            ret = PLATFORM_ERR_OK;
        }
    } else {
        ertc_write_protect_disable();
        ertc_init_mode_exit();
    }
    ertc_write_protect_enable();
    pwc_battery_powered_domain_access(FALSE);
    return ret;
}

platform_err_t plat_rtc_read(plat_rtc_time_t *p_time) {
    if (NULL == p_time) {
        return PLATFORM_ERR_PARAM;
    }
    if (!s_ready || (RESET == crm_flag_get(CRM_LEXT_STABLE_FLAG))) {
        return PLATFORM_ERR_HW;
    }
    if (RESET == ertc_flag_get(ERTC_UPDF_FLAG)) {
        return PLATFORM_ERR_HW;
    }

    ertc_time_type time = {0};
    ertc_calendar_get(&time);
    *p_time = (plat_rtc_time_t){
        .year   = RTC_YEAR_BASE + time.year,
        .month  = time.month,
        .day    = time.day,
        .hour   = time.hour,
        .minute = time.min,
        .second = time.sec,
    };
    return PLATFORM_ERR_OK;
}

platform_err_t plat_rtc_alarm_set(uint32_t time_s, bool enabled) {
    if (time_s >= RTC_DAY_S) {
        return PLATFORM_ERR_PARAM;
    }
    if (!s_ready || (RESET == crm_flag_get(CRM_LEXT_STABLE_FLAG))) {
        return PLATFORM_ERR_HW;
    }

    exint_interrupt_enable(EXINT_LINE_17, FALSE);
    NVIC_ClearPendingIRQ(ERTCAlarm_IRQn);
    pwc_battery_powered_domain_access(TRUE);
    ertc_interrupt_enable(ERTC_ALA_INT, FALSE);
    const bool disabled = rtc_alarm_disable();
    ertc_flag_clear(ERTC_ALAF_FLAG);
    exint_flag_clear(EXINT_LINE_17);
    s_alarm_irq_seen = s_alarm_irq_count;

    platform_err_t ret = disabled ? PLATFORM_ERR_OK : PLATFORM_ERR_TIMEOUT;
    if (PLATFORM_ERR_OK == ret && enabled) {
        ertc_alarm_mask_set(ERTC_ALA, ERTC_ALARM_MASK_DATE_WEEK);
        ertc_alarm_set(ERTC_ALA, 1U, time_s / 3600U, time_s / 60U % 60U, time_s % 60U, ERTC_24H);
        ertc_alarm_sub_second_set(ERTC_ALA, 0U, ERTC_ALARM_SBS_MASK_ALL);
        ertc_interrupt_enable(ERTC_ALA_INT, TRUE);
        exint_interrupt_enable(EXINT_LINE_17, TRUE);
        if (SUCCESS != ertc_alarm_enable(ERTC_ALA, TRUE)) {
            exint_interrupt_enable(EXINT_LINE_17, FALSE);
            ertc_interrupt_enable(ERTC_ALA_INT, FALSE);
            ret = PLATFORM_ERR_HW;
        }
    }
    pwc_battery_powered_domain_access(FALSE);
    return ret;
}

bool plat_rtc_alarm_pending(void) {
    return s_alarm_irq_seen != s_alarm_irq_count;
}

bool plat_rtc_alarm_take(void) {
    const uint32_t count   = s_alarm_irq_count;
    const bool     pending = s_alarm_irq_seen != count;
    s_alarm_irq_seen       = count;
    return pending;
}

void plat_rtc_alarm_irq(void) {
    const bool backup_writable = 0U != PWC->ctrl_bit.bpwen;
    if (!backup_writable) {
        pwc_battery_powered_domain_access(TRUE);
    }
    ertc_flag_clear(ERTC_ALAF_FLAG);
    if (!backup_writable) {
        pwc_battery_powered_domain_access(FALSE);
    }
    ++s_alarm_irq_count;
}

/* end of file -----------------------------------------------------------------------------------*/
