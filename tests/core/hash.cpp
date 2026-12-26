// Description: Unit tests for the core hash module (SDBM string hash,
//              32-bit): known vectors, an independently written shadow
//              oracle over unsigned chars, order sensitivity,
//              determinism, wrap-around on long inputs, and distinctness
//              across identifier-like keys.
// Create: 2026-12-26
#include "core/hash.h"

#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Contract under test (include/core/hash.h Doxygen):
//   - hash_sdb: SDBM hash of a NUL-terminated string, classic recurrence
//     h = c + (h << 6) + (h << 16) - h, 32-bit unsigned accumulation,
//     well distributed for short identifier-like keys. Not cryptographic.
//
// Verification strategy: hardcoded expected values for short vectors
// (computed by hand from the recurrence, so a broken oracle cannot hide
// a production bug), plus a shadow oracle re-implementing the recurrence
// over unsigned chars for wider identifier sets and long strings. The
// oracle uses unsigned char casts, which match hash_sdb for all ASCII
// inputs tested here (plain char is signed on MSVC/x86 and sign-extends
// for bytes >= 0x80; that platform quirk is out of scope by contract).

namespace {

// Shadow oracle: the documented SDBM recurrence evaluated over unsigned
// chars with 32-bit unsigned arithmetic (natural wrap-around).
uint32_t sdbm_oracle(const char *str) {
  uint32_t hash = 0;
  while (*str) {
    hash = static_cast<uint32_t>(static_cast<unsigned char>(*str)) +
           (hash << 6) + (hash << 16) - hash;
    ++str;
  }
  return hash;
}

} // namespace

class TestHash : public ::testing::Test {};

/**
 * Verifies the empty string takes the loop-skipped path and returns the
 * initial accumulator value 0.
 */
TEST_F(TestHash, EmptyStringReturnsZero) {
  EXPECT_EQ(hash_sdb(""), 0u) << "empty string must hash to the initial 0";
}

/**
 * Verifies single-character strings return the character code itself
 * ('a' = 97, 'z' = 122, '0' = 48) — the recurrence reduces to h = c when
 * the previous hash is 0.
 */
TEST_F(TestHash, SingleCharacterReturnsCharCode) {
  EXPECT_EQ(hash_sdb("a"), 97u) << "'a' must hash to its character code 97";
  EXPECT_EQ(hash_sdb("z"), 122u) << "'z' must hash to its character code 122";
  EXPECT_EQ(hash_sdb("0"), 48u) << "'0' must hash to its character code 48";
}

/**
 * Verifies the two-character vector "ab" against a hand-computed value:
 * h1 = 97; h2 = 98 + (97 << 6) + (97 << 16) - 97 = 6363201. A hardcoded
 * expected value keeps this case independent of the shadow oracle.
 */
TEST_F(TestHash, TwoCharacterVectorMatchesHardCodedValue) {
  EXPECT_EQ(hash_sdb("ab"), 6363201u)
      << "hand-computed SDBM vector for \"ab\" (98 + (97<<6) + (97<<16) - 97)";
}

/**
 * Verifies hash_sdb matches the independently written shadow oracle for
 * a set of identifier-like keys of varying length and alphabet,
 * exercising repeated loop iterations.
 */
TEST_F(TestHash, MatchesOracleOverIdentifierSet) {
  const std::vector<std::string> keys = {
      "x",          "ab",         "abc",       "hello",    "hash_sdb",
      "HashTable",  "a1b2c3",     "core_hash", "uint32_t", "SDBM",
      "clux",       "identifier"};
  for (const std::string &key : keys) {
    EXPECT_EQ(hash_sdb(key.c_str()), sdbm_oracle(key.c_str()))
        << "oracle mismatch for \"" << key << "\"";
  }
}

/**
 * Verifies the hash is order-sensitive: the same characters in a
 * different order must (for these short keys) produce different hashes,
 * since the recurrence folds position into the accumulator.
 */
TEST_F(TestHash, HashIsOrderSensitive) {
  EXPECT_NE(hash_sdb("ab"), hash_sdb("ba"))
      << "reversed character order must change the hash";
  EXPECT_NE(hash_sdb("abc"), hash_sdb("acb"))
      << "permuting the last two characters must change the hash";
}

/**
 * Verifies hash_sdb is deterministic: hashing the same string twice
 * yields the identical 32-bit value.
 */
TEST_F(TestHash, HashIsDeterministicAcrossCalls) {
  const char *key = "determinism";
  const uint32_t first = hash_sdb(key);
  const uint32_t second = hash_sdb(key);
  EXPECT_EQ(first, second) << "repeated hashing must be deterministic";
  EXPECT_EQ(first, sdbm_oracle(key))
      << "repeated hashing must still match the oracle";
}

/**
 * Verifies a 256-character input (repeating lowercase pattern) matches
 * the shadow oracle, which forces the 32-bit accumulator to wrap around
 * through the (h << 16) term many times.
 */
TEST_F(TestHash, LongStringWrapsAndMatchesOracle) {
  std::string key;
  for (int i = 0; i < 256; ++i) {
    key.push_back(static_cast<char>('a' + (i % 26)));
  }
  EXPECT_EQ(hash_sdb(key.c_str()), sdbm_oracle(key.c_str()));
  // Non-trivial: the wrapped accumulator still depends on every byte.
  std::string mutated = key;
  mutated[200] = 'z';
  EXPECT_NE(hash_sdb(mutated.c_str()), hash_sdb(key.c_str()))
      << "flipping one byte deep in the string must change the hash";
}

/**
 * Verifies a small set of distinct identifier-like keys produces
 * pairwise distinct hashes (SDBM's documented good distribution for
 * short identifier keys).
 */
TEST_F(TestHash, DistinctIdentifiersProduceDistinctHashes) {
  const std::vector<std::string> keys = {
      "alpha", "beta",  "gamma", "delta", "epsilon", "zeta",
      "eta",   "theta", "iota",  "kappa", "lambda",  "mu"};
  std::set<uint32_t> seen;
  for (const std::string &key : keys) {
    seen.insert(hash_sdb(key.c_str()));
  }
  EXPECT_EQ(seen.size(), keys.size())
      << "expected no collisions across " << keys.size()
      << " identifier-like keys";
}
