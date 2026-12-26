#ifndef _H_CORE_PERF_
#define _H_CORE_PERF_
#include "core/allocator.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file perf.h
 * @brief Lightweight sampling profiler.
 *
 * perf_start()/perf_end() take a pre-allocated `uint32_t` handle so
 * the hot path avoids any string lookup. Handles come from
 * perf_create() at init time; each handle owns a ring of @p max_count
 * samples, overwriting the oldest once full.
 *
 * `perf_start`/`perf_end` must be **paired**; ending without a start
 * leaves the sample flagged invalid (the start timestamp is stale),
 * and a sample interrupted by a new start on the same handle is
 * discarded.
 */
typedef struct _perf_state_t perf_state_t;

/** @brief Sentinel returned by perf_create() on invalid arguments or
 *         slot-index exhaustion. */
#define PERF_INVALID_NAME ((uint32_t)-1)

/** @brief Create an empty profiler. @return Owned; release with
 *         delete_perf_state(). */
perf_state_t *create_perf_state(allocator_t *allocator);

/** @brief Release the profiler. Idempotent, NULL-safe. */
void delete_perf_state(perf_state_t **state);

/**
 * @brief Register a named sampler and return its slot base index.
 *
 * @param name Borrowed label used only by perf_report(); must outlive
 *             the perf_state_t.
 * @param max_count Ring capacity in samples; 0 is invalid.
 * @return Slot handle, or PERF_INVALID_NAME when @p max_count is 0 or
 *         the slot index would overflow uint32_t.
 */
uint32_t perf_create(perf_state_t *state, const char *name, size_t max_count);

/** @brief Record a start timestamp; no-op on invalid handle. */
void perf_start(perf_state_t *state, uint32_t name);

/** @brief Record an end timestamp; no-op on invalid handle. */
void perf_end(perf_state_t *state, uint32_t name);

/** @brief Number of valid samples recorded for @p name. */
size_t perf_get_sample_count(const perf_state_t *state, uint32_t name);

/**
 * @brief Fetch sample @p idx in chronological order (0 = oldest).
 *
 * @param start_ns Optional out: sample start in nanoseconds.
 * @param end_ns Optional out: sample end in nanoseconds.
 * @return false for invalid handle, out-of-range index, or an
 *         incomplete/invalid sample.
 */
bool perf_get_sample(const perf_state_t *state,
                     uint32_t name,
                     size_t idx,
                     uint64_t *start_ns,
                     uint64_t *end_ns);

/**
 * @brief Print a per-sampler summary (`n`/min/avg/max in microseconds)
 *        to @p out. Invalid or inverted samples are skipped.
 */
void perf_report(const perf_state_t *state, FILE *out);

#ifdef __cplusplus
}
#endif
#endif
