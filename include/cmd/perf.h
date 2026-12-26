#ifndef _H_CMD_PERF_
#define _H_CMD_PERF_
#include "core/perf.h"
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Sampler names pre-created by main at startup; business code only
   holds the numeric handles. */
extern perf_state_t *g_perf_state;
extern uint32_t g_perf_parse_name;
extern uint32_t g_perf_json_name;

/* The profiler is always resident; only the report is off by default
   and enabled by the --perf command-line flag. */
extern bool g_perf_report_enabled;
#ifdef __cplusplus
}
#endif
#endif
