/* add user code begin Header */
/**
  **************************************************************************
  * @file     wk_ertc.c
  * @brief    work bench config program
  **************************************************************************
  *
  * Copyright (c) 2025, Artery Technology, All rights reserved.
  * SPDX-License-Identifier: BSD-3-Clause
  *
  **************************************************************************
  */
/* add user code end Header */

/* Includes ------------------------------------------------------------------*/
#include "wk_ertc.h"

/* add user code begin 0 */

/* add user code end 0 */

/**
  * @brief  init ertc function.
  * @param  none
  * @retval none
  */
void wk_ertc_init(void)
{
  /* add user code begin ertc_init 0 */

  /* add user code end ertc_init 0 */

  exint_init_type exint_init_struct;

  /* add user code begin ertc_init 1 */

  /* add user code end ertc_init 1 */

  pwc_battery_powered_domain_access(TRUE);

  crm_ertc_clock_select(CRM_ERTC_CLOCK_LEXT);
  crm_ertc_clock_enable(TRUE);
  ertc_reset();
  ertc_wait_update();
  ertc_divider_set(127, 255);
  ertc_hour_mode_set(ERTC_HOUR_MODE_24);

  ertc_time_set(6, 0, 0, ERTC_24H);

  ertc_date_set(26, 12, 25, 5);

  /* enable ertc alarm a interrupt */
  exint_default_para_init(&exint_init_struct);
  exint_init_struct.line_enable = TRUE;
  exint_init_struct.line_mode = EXINT_LINE_INTERRUPUT;
  exint_init_struct.line_select = EXINT_LINE_17;
  exint_init_struct.line_polarity = EXINT_TRIGGER_RISING_EDGE;
  exint_init(&exint_init_struct);

  ertc_interrupt_enable(ERTC_ALA_INT, TRUE);

  /* add user code begin ertc_init 2 */

  /* add user code end ertc_init 2 */
}

/* add user code begin 1 */

/* add user code end 1 */
