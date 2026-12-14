/**
 ******************************************************************************
 *@file               :   plat_log.h
 *@brief              :   Provide the project logging aliases.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!  2026
 ******************************************************************************
 */

/* define to prevent recursive inclusion ------------------------------------*/
#ifndef PLAT_LOG_H
#define PLAT_LOG_H

#ifdef USE_DEBUG_LOG
#include "logger.h"
#define plat_log_e(...) logger_e(__VA_ARGS__)
#define plat_log_w(...) logger_w(__VA_ARGS__)
#define plat_log_i(...) logger_i(__VA_ARGS__)
#define plat_log_d(...) logger_d(__VA_ARGS__)
#define plat_log_v(...) logger_v(__VA_ARGS__)
#define plat_log_hexdump(name, width, buf, size) logger_hexdump(name, width, buf, size)
#else
#define plat_log_e(...) ((void)0)
#define plat_log_w(...) ((void)0)
#define plat_log_i(...) ((void)0)
#define plat_log_d(...) ((void)0)
#define plat_log_v(...) ((void)0)
#define plat_log_hexdump(name, width, buf, size) ((void)0)
#endif /* USE_DEBUG_LOG */

#endif /* PLAT_LOG_H */
