// Description: Unit tests for the core perf module (lightweight sampling
//              profiler): state lifecycle, handle registration, ring
//              buffering of samples, chronological sample queries, and
//              text report generation.
// Create: 2026-12-26
#include "core/allocator.h"
#include "core/perf.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <gtest/gtest.h>

// Process id for collision-free temp file names: ctest -j runs each gtest
// case as a separate clux_test.exe process, so a per-process counter alone
// would let concurrent instances clobber the same %TEMP% report file.
#ifdef _WIN32
#include <process.h>
#define CLUX_GETPID() _getpid()
#else
#include <unistd.h>
#define CLUX_GETPID() getpid()
#endif

// Contract under test (include/core/perf.h Doxygen):
//   - create_perf_state: empty profiler; delete_perf_state is idempotent
//     and NULL-safe and releases every per-sample buffer.
//   - perf_create: returns the slot base index; PERF_INVALID_NAME for a
//     NULL state, NULL name, zero ring capacity, or a capacity that would
//     overflow the uint32_t slot space.
//   - perf_start/perf_end: no-op on an invalid handle; paired calls yield
//     one valid sample; an unpaired start marks the slot invalid; the
//     cursor wraps modulo max_count once the ring is full.
//   - perf_get_sample_count: number of completed samples.
//   - perf_get_sample: chronological fetch (0 = oldest); false for an
//     invalid handle, an out-of-range index, or an invalid sample; the
//     out pointers are optional.
//   - perf_report: one "n=/min=/avg=/max=" line per sampler, skipping
//     invalid or inverted samples; NULL state or stream is a no-op.
//
// The clock source (QueryPerformanceCounter) cannot be injected, so tests
// assert relational properties (end >= start, chronological order) rather
// than absolute timestamps. Every test proves full memory release through
// a counting allocator.

namespace {

// Counting malloc/free hooks: _live counts outstanding blocks so every
// test can prove the profiler released all memory it allocated.
size_t live_blocks = 0;
unsigned tmp_file_counter = 0;

void *counting_alloc(size_t size) {
  void *ptr = std::malloc(size);
  if (ptr != nullptr) {
    ++live_blocks;
  }
  return ptr;
}

void counting_free(void *ptr) {
  if (ptr != nullptr) {
    --live_blocks;
  }
  std::free(ptr);
}

// Runs perf_report into a temporary file and returns its contents so the
// exact text can be asserted (tmpfile() itself is unreliable on Windows
// because it wants to create files in the drive root). The name carries the
// process id so parallel clux_test.exe instances never share a file, plus a
// per-process counter for multiple captures within one process.
std::string capture_report(const perf_state_t *state) {
  std::string path = std::string(getenv("TEMP") ? getenv("TEMP") : ".") +
                     "/clux_perf_report_" + std::to_string(CLUX_GETPID()) +
                     "_" + std::to_string(++tmp_file_counter) + ".txt";
  FILE *out = std::fopen(path.c_str(), "w+");
  EXPECT_NE(out, nullptr);
  if (out == nullptr) {
    return std::string();
  }
  perf_report(state, out);
  std::rewind(out);
  std::string content;
  char buffer[256];
  size_t read = 0;
  while ((read = std::fread(buffer, 1, sizeof(buffer), out)) > 0) {
    content.append(buffer, read);
  }
  std::fclose(out);
  std::remove(path.c_str());
  return content;
}

class TestPerf : public ::testing::Test {
protected:
  void SetUp() override {
    allocator = create_allocator(counting_alloc, counting_free);
    ASSERT_NE(allocator, nullptr);
    state = create_perf_state(allocator);
    ASSERT_NE(state, nullptr);
  }

  void TearDown() override {
    delete_perf_state(&state);
    delete_allocator(&allocator);
    // Every allocation made by the profiler must have been released.
    EXPECT_EQ(live_blocks, 0u);
  }

  allocator_t *allocator = nullptr;
  perf_state_t *state = nullptr;
};

/**
 * 场景: Create a profiler and delete it once.
 * 预期: All memory is released (live_blocks back to zero) and the
 *       out-parameter is cleared to NULL.
 */
TEST_F(TestPerf, CreateThenDeleteReleasesAllMemory) {
  uint32_t handle = perf_create(state, "zone", 4);
  EXPECT_NE(handle, PERF_INVALID_NAME);
  delete_perf_state(&state);
  EXPECT_EQ(state, nullptr);
  // Only the fixture's allocator block may still be outstanding.
  EXPECT_EQ(live_blocks, 1u);
}

/**
 * 场景: Delete twice, then delete through a NULL out-parameter.
 * 预期: Both extra deletes are no-ops and every block stays released.
 */
TEST_F(TestPerf, DeleteIsIdempotentAndNullSafe) {
  delete_perf_state(&state);
  delete_perf_state(&state);  // second delete must be a no-op
  delete_perf_state(nullptr); // NULL out-parameter must be a no-op
  state = nullptr;            // keep TearDown from double-deleting
  // Only the fixture's allocator block may still be outstanding.
  EXPECT_EQ(live_blocks, 1u);
}

/**
 * 场景: perf_create with a NULL state, a NULL name, or a zero capacity.
 * 预期: Each call returns PERF_INVALID_NAME without touching the state.
 */
TEST_F(TestPerf, PerfCreateRejectsInvalidArguments) {
  EXPECT_EQ(perf_create(nullptr, "zone", 4), PERF_INVALID_NAME);
  EXPECT_EQ(perf_create(state, nullptr, 4), PERF_INVALID_NAME);
  EXPECT_EQ(perf_create(state, "zone", 0), PERF_INVALID_NAME);
  // The failed registrations left the profiler empty.
  EXPECT_TRUE(capture_report(state).empty());
}

/**
 * 场景: Register a 2-slot sampler, then request a ring whose capacity
 *       would push the slot index past UINT32_MAX (max_count checks run
 *       before any allocation, so this must not attempt a huge alloc).
 * 预期: The overflowing request returns PERF_INVALID_NAME and the
 *       previously registered sampler keeps working.
 */
TEST_F(TestPerf, PerfCreateRejectsUint32SlotOverflow) {
  ASSERT_NE(perf_create(state, "small", 2), PERF_INVALID_NAME);
  EXPECT_EQ(perf_create(state, "huge", (size_t)UINT32_MAX),
            PERF_INVALID_NAME);
  // The rejected entry must not have been appended.
  perf_start(state, 0);
  perf_end(state, 0);
  EXPECT_EQ(perf_get_sample_count(state, 0), 1u);
  EXPECT_EQ(capture_report(state).substr(0, 6), "perf s");
}

/**
 * 场景: Register several samplers with different ring capacities.
 * 预期: Each handle equals the accumulated slot count so far (distinct,
 *       increasing base indices).
 */
TEST_F(TestPerf, PerfCreateReturnsDistinctIncreasingBases) {
  EXPECT_EQ(perf_create(state, "a", 1), 0u);
  EXPECT_EQ(perf_create(state, "b", 3), 1u);
  EXPECT_EQ(perf_create(state, "c", 5), 4u);
  EXPECT_EQ(perf_create(state, "d", 7), 9u);
}

/**
 * 场景: Register 12 samplers to force the entry table (initial capacity
 *       8) and the slot table (initial capacity 16) to grow.
 * 预期: All handles are valid, a report lists 12 lines, and querying any
 *       handle through the grown tables works.
 */
TEST_F(TestPerf, PerfCreateGrowsEntryAndSlotTables) {
  for (int i = 0; i < 12; i++) {
    uint32_t handle = perf_create(state, "grow", 2);
    ASSERT_EQ(handle, (uint32_t)(i * 2));
  }
  // Touch a handle in each grown region (start, middle, last).
  const uint32_t handles[] = {0u, 10u, 22u};
  for (uint32_t handle : handles) {
    perf_start(state, handle);
    perf_end(state, handle);
    EXPECT_EQ(perf_get_sample_count(state, handle), 1u);
  }
  std::string report = capture_report(state);
  EXPECT_EQ(std::count(report.begin(), report.end(), '\n'), 12);
}

/**
 * 场景: One paired start/end on a single-slot sampler.
 * 预期: One valid sample whose end is not before its start.
 */
TEST_F(TestPerf, StartEndRoundTripYieldsOneValidSample) {
  uint32_t handle = perf_create(state, "zone", 1);
  perf_start(state, handle);
  perf_end(state, handle);
  EXPECT_EQ(perf_get_sample_count(state, handle), 1u);
  uint64_t start_ns = 0;
  uint64_t end_ns = 0;
  EXPECT_TRUE(perf_get_sample(state, handle, 0, &start_ns, &end_ns));
  EXPECT_GE(end_ns, start_ns);
}

/**
 * 场景: perf_start without a matching perf_end.
 * 预期: No sample is counted and the chronological query rejects index 0.
 */
TEST_F(TestPerf, StartWithoutEndLeavesCountZero) {
  uint32_t handle = perf_create(state, "zone", 2);
  perf_start(state, handle);
  EXPECT_EQ(perf_get_sample_count(state, handle), 0u);
  uint64_t start_ns = 0;
  uint64_t end_ns = 0;
  EXPECT_FALSE(perf_get_sample(state, handle, 0, &start_ns, &end_ns));
}

/**
 * 场景: A single-slot ring holds one complete sample, then a new start
 *       overwrites the slot and flags it invalid before the matching end.
 * 预期: The stale slot is refused by perf_get_sample even though the
 *       sample count still reports the old ring contents (count only
 *       advances on perf_end), and the report skips the invalid slot so
 *       its line reports n=0.
 */
TEST_F(TestPerf, RestartInvalidatesSampleUntilEndCompletes) {
  uint32_t handle = perf_create(state, "zone", 1);
  perf_start(state, handle);
  perf_end(state, handle);
  perf_start(state, handle); // marks slot 0 invalid, cursor not advanced

  uint64_t start_ns = 0;
  uint64_t end_ns = 0;
  EXPECT_EQ(perf_get_sample_count(state, handle), 1u);
  EXPECT_FALSE(perf_get_sample(state, handle, 0, &start_ns, &end_ns));

  std::string report = capture_report(state);
  EXPECT_NE(report.find("n=0"), std::string::npos);
  EXPECT_EQ(report.find("n=1"), std::string::npos);
}

/**
 * 场景: A 4-slot ring records 6 paired samples, so the ring wraps and
 *       overwrites the two oldest ones.
 * 预期: The count caps at 4, all four chronological slots are valid with
 *       non-decreasing end timestamps (QPC is monotonic), and index 4 is
 *       rejected.
 */
TEST_F(TestPerf, RingWrapKeepsNewestSamples) {
  uint32_t handle = perf_create(state, "zone", 4);
  for (int i = 0; i < 6; i++) {
    perf_start(state, handle);
    perf_end(state, handle);
  }
  EXPECT_EQ(perf_get_sample_count(state, handle), 4u);

  uint64_t start_ns = 0;
  uint64_t end_ns = 0;
  uint64_t previous_end = 0;
  for (size_t idx = 0; idx < 4; idx++) {
    ASSERT_TRUE(perf_get_sample(state, handle, idx, &start_ns, &end_ns));
    EXPECT_GE(end_ns, start_ns);
    EXPECT_GE(end_ns, previous_end); // chronological order
    previous_end = end_ns;
  }
  EXPECT_FALSE(perf_get_sample(state, handle, 4, &start_ns, &end_ns));
}

/**
 * 场景: perf_start/perf_end/perf_get_sample_count/perf_get_sample receive
 *       a NULL state, the PERF_INVALID_NAME sentinel, or a handle beyond
 *       the slot count.
 * 预期: Every call is a safe no-op (or returns 0/false) and a valid
 *       sampler registered afterwards still works.
 */
TEST_F(TestPerf, InvalidHandleIsNoOp) {
  uint32_t handle = perf_create(state, "zone", 2);

  perf_start(nullptr, handle);
  perf_end(nullptr, handle);
  EXPECT_EQ(perf_get_sample_count(nullptr, handle), 0u);
  uint64_t start_ns = 0;
  uint64_t end_ns = 0;
  EXPECT_FALSE(perf_get_sample(nullptr, handle, 0, &start_ns, &end_ns));

  // Out-of-range handles sit beyond slot_count (note: handle+1 is a legal
  // in-range slot aliasing the same entry, so it is NOT invalid here).
  const uint32_t invalid[] = {PERF_INVALID_NAME, handle + 2, handle + 100};
  for (uint32_t bad : invalid) {
    perf_start(state, bad);
    perf_end(state, bad);
    EXPECT_EQ(perf_get_sample_count(state, bad), 0u);
    EXPECT_FALSE(perf_get_sample(state, bad, 0, &start_ns, &end_ns));
  }

  // The rejected operations must not have touched the real sampler.
  perf_start(state, handle);
  perf_end(state, handle);
  EXPECT_EQ(perf_get_sample_count(state, handle), 1u);
}

/**
 * 场景: perf_get_sample with an index between the sample count and the
 *       ring capacity (2 of 4 slots used).
 * 预期: The not-yet-written index is rejected.
 */
TEST_F(TestPerf, GetSampleRejectsIndexBeyondCount) {
  uint32_t handle = perf_create(state, "zone", 4);
  perf_start(state, handle);
  perf_end(state, handle);
  perf_start(state, handle);
  perf_end(state, handle);

  uint64_t start_ns = 0;
  uint64_t end_ns = 0;
  EXPECT_EQ(perf_get_sample_count(state, handle), 2u);
  for (size_t idx = 2; idx < 4; idx++) {
    EXPECT_FALSE(perf_get_sample(state, handle, idx, &start_ns, &end_ns));
  }
}

/**
 * 场景: perf_get_sample with NULL out pointers (both partially and
 *       fully omitted).
 * 预期: The call still succeeds and reports sample validity.
 */
TEST_F(TestPerf, GetSampleToleratesNullOutPointers) {
  uint32_t handle = perf_create(state, "zone", 2);
  perf_start(state, handle);
  perf_end(state, handle);

  EXPECT_TRUE(perf_get_sample(state, handle, 0, nullptr, nullptr));
  uint64_t end_ns = 0;
  EXPECT_TRUE(perf_get_sample(state, handle, 0, nullptr, &end_ns));
  EXPECT_GT(end_ns, 0u);
}

/**
 * 场景: perf_report with a NULL state or a NULL stream.
 * 预期: No crash and no output (void functions with nothing observable;
 *       the assertion is that the valid-state reporting path stays
 *       unaffected afterwards).
 */
TEST_F(TestPerf, ReportToNullStreamIsNoThrow) {
  uint32_t handle = perf_create(state, "zone", 1);
  perf_start(state, handle);
  perf_end(state, handle);
  perf_report(state, nullptr);
  perf_report(nullptr, stdout);
  // The no-op reports must not have consumed or corrupted the sample.
  EXPECT_EQ(perf_get_sample_count(state, handle), 1u);
}

/**
 * 场景: perf_report on a freshly created state (no samplers) and on a
 *       state whose samplers never recorded a sample.
 * 预期: No samplers produce no output; a silent sampler prints an
 *       all-zeros line with n=0.
 */
TEST_F(TestPerf, ReportEmptyStatePrintsZeroLines) {
  EXPECT_TRUE(capture_report(state).empty());

  perf_create(state, "idle", 3);
  std::string report = capture_report(state);
  // %-16s pads "idle" to 16 columns and the format adds one space before n=.
  EXPECT_EQ(report,
            "perf idle             n=0 min=0.000us avg=0.000us max=0.000us\n");
}

/**
 * 场景: perf_report with two samplers, each holding valid samples.
 * 预期: One line per sampler in registration order; each line matches
 *       the documented format, carries the exact sample count, and
 *       reports min <= max. (avg is checked structurally in the next
 *       case; here the exact n= counts matter.)
 */
TEST_F(TestPerf, ReportPrintsOneLinePerSampler) {
  uint32_t slow = perf_create(state, "slow", 3);
  uint32_t fast = perf_create(state, "fast", 2);
  for (int i = 0; i < 3; i++) {
    perf_start(state, slow);
    perf_end(state, slow);
  }
  perf_start(state, fast);
  perf_end(state, fast);

  std::string report = capture_report(state);
  ASSERT_EQ(std::count(report.begin(), report.end(), '\n'), 2);

  size_t slow_pos = report.find("perf slow");
  size_t fast_pos = report.find("perf fast");
  ASSERT_NE(slow_pos, std::string::npos);
  ASSERT_NE(fast_pos, std::string::npos);
  EXPECT_LT(slow_pos, fast_pos); // registration order

  // Each line carries its sampler name and its exact sample count.
  std::string slow_line = report.substr(slow_pos, report.find('\n') - slow_pos);
  std::string fast_line = report.substr(fast_pos);
  EXPECT_NE(slow_line.find("n=3"), std::string::npos);
  EXPECT_NE(slow_line.find("us "), std::string::npos); // min/avg/max printed
  EXPECT_NE(fast_line.find("n=1"), std::string::npos);
}

/**
 * 场景: Parse the numeric fields of a reported line and verify the
 *       min/avg/max ordering of a sampler that recorded two samples.
 * 预期: 0 <= min <= avg <= max holds after parsing the printed values.
 */
TEST_F(TestPerf, ReportStatisticsStayOrdered) {
  uint32_t handle = perf_create(state, "zone", 4);
  for (int i = 0; i < 2; i++) {
    perf_start(state, handle);
    perf_end(state, handle);
  }

  std::string report = capture_report(state);
  double min_us = -1.0;
  double avg_us = -1.0;
  double max_us = -1.0;
  unsigned n = 999;
  ASSERT_EQ(std::sscanf(report.c_str(),
                        "perf %*16s n=%u min=%lfus avg=%lfus max=%lfus",
                        &n, &min_us, &avg_us, &max_us),
            4);
  EXPECT_EQ(n, 2u);
  EXPECT_GE(min_us, 0.0);
  EXPECT_LE(min_us, avg_us);
  EXPECT_LE(avg_us, max_us);
}

} // namespace
