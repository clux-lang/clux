// Description: Unit tests for the core cmdline module (subcommand-line
//              parser): create/delete, command registration, option
//              parsing (long/short/inline/`--`/positional), typed value
//              conversion with validation hooks, parsed-result queries,
//              usage-text generation, and cmdline_run exit codes.
// Create: 2026-12-26
#include "core/allocator.h"
#include "core/cmdline.h"
#include "core/string.h"

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Contract under test (include/core/cmdline.h Doxygen):
//   - create_cmdline: program defaults to "clux" when NULL; delete is
//     idempotent and NULL-safe.
//   - cmdline_add_command: false on NULL/empty name, options/option_count
//     mismatch, or duplicate name; the option table is deep-copied while
//     string members stay borrowed.
//   - cmdline_parse: argv[0]=program, argv[1]=subcommand; supports
//     --long, --long=value, --long value, -s, -svalue, -s value, `--` to
//     force positional mode, bare `-` as positional; defaults are
//     pre-parsed for non-flag options; required options checked at the
//     end; the validate hook may fold a reason string into the error;
//     INT uses strtoll semantics (rejects garbage/suffix/overflow), UINT
//     additionally rejects a leading '-'; the error string (when the
//     out-param is non-NULL) is owned by the caller.
//   - Queries: type mismatches return 0/NULL/false; positional index out
//     of range returns NULL.
//   - cmdline_usage/cmdline_command_usage: aligned option table with an
//     implicit --help trailer; "(required)" suffix for required options.
//   - cmdline_run: 2 on NULL self / missing command / unknown command /
//     parse failure; 0 on -h/--help (anywhere before `--`) and on
//     success with a NULL callback; otherwise the callback's return
//     value.
//
// cmdline_run deliberately writes to the real stdout/stderr; per its
// observable contract we assert exit codes (and parse behaviour through
// cmdline_parse directly), not the printed bytes. Usage strings,
// however, are returned as owned string_t values and are byte-asserted.

namespace {

// Counting malloc/free hooks: _live counts outstanding blocks so every
// test can prove the parser released all memory it allocated.
size_t live_blocks = 0;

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

// Records what the registered callback received. cmdline_run frees the
// options object right after the callback returns, so interesting
// values are snapshotted inside the callback instead of the raw pointer.
struct CallbackCapture {
  int call_count = 0;
  void *received_userdata = nullptr;
  int result = 0;
  std::string command;
  std::string output;
  size_t positional_count = 0;
  std::string first_positional;
};

int capture_callback(const cmdline_options_t *options, void *userdata) {
  CallbackCapture *capture = static_cast<CallbackCapture *>(userdata);
  ++capture->call_count;
  capture->received_userdata = userdata;
  if (options != nullptr) {
    capture->command = cmdline_options_get_command(options);
    const char *output = cmdline_options_get_string(options, "output");
    if (output != nullptr) {
      capture->output = output;
    }
    capture->positional_count =
        cmdline_options_get_positional_count(options);
    const char *first = cmdline_options_get_positional(options, 0);
    if (first != nullptr) {
      capture->first_positional = first;
    }
  }
  return capture->result;
}

// Validate hooks: accept everything, or reject with/without a reason.
bool validate_accept(const char * /*value*/, string_t * /*error*/) {
  return true;
}

bool validate_reject_silent(const char * /*value*/, string_t *error) {
  string_append_cstr(error, "");
  return false;
}

bool validate_reject_with_reason(const char *value, string_t *error) {
  string_append_cstr(error, "not a color: ");
  string_append_cstr(error, value);
  return false;
}

// Convenience: builds a modifiable argv from string literals. The
// parser only borrows the pointers, but the vector keeps them alive for
// the duration of each test anyway.
std::vector<char *> make_argv(std::initializer_list<const char *> args) {
  std::vector<char *> argv;
  for (const char *arg : args) {
    argv.push_back(const_cast<char *>(arg));
  }
  return argv;
}

} // namespace

class TestCmdline : public ::testing::Test {
protected:
  allocator_t *allocator = nullptr;

  void SetUp() override {
    live_blocks = 0;
    allocator = create_allocator(counting_alloc, counting_free);
  }

  void TearDown() override {
    // create_allocator itself allocates through the counting hook, so
    // delete it before asserting that the parser left nothing behind.
    delete_allocator(&allocator);
    EXPECT_EQ(live_blocks, 0u);
  }

  // Creates a parser with a "build" command exercising every option
  // flavour: flag, required string, optional int with default, plain
  // int, and uint.
  cmdline_t *make_build_parser() {
    static const cmdline_option_t options[] = {
        {"force", 'f', CMDLINE_OPTION_FLAG, false, false, nullptr,
         "Force rebuild", nullptr},
        {"output", 0, CMDLINE_OPTION_STRING, false, false, nullptr,
         "Output path", nullptr},
        {"num", 'n', CMDLINE_OPTION_INT, false, true, "1", nullptr, nullptr},
        {"big", 0, CMDLINE_OPTION_INT, false, false, nullptr, nullptr,
         nullptr},
        {"port", 'p', CMDLINE_OPTION_UINT, false, false, "8080", "Port",
         nullptr},
    };
    cmdline_t *self = create_cmdline(allocator, "prog", "Prog description.");
    cmdline_command_spec_t spec = {};
    spec.name = "build";
    spec.usage = "<files>";
    spec.description = "Build things";
    spec.callback = capture_callback;
    spec.userdata = &capture;
    spec.options = options;
    spec.option_count = 5;
    EXPECT_TRUE(cmdline_add_command(self, &spec));
    return self;
  }

  // Parses argv against the given parser; returns the options (possibly
  // NULL) and hands the error string back in *error_out.
  cmdline_options_t *parse(cmdline_t *self,
                           const std::vector<char *> &argv,
                           string_t **error_out) {
    *error_out = nullptr;
    return cmdline_parse(self, static_cast<int>(argv.size()),
                         const_cast<char **>(argv.data()), error_out);
  }

  // Convenience: parses argv against the given parser, returning the
  // options; asserts that parsing succeeded.
  cmdline_options_t *parse_ok(cmdline_t *self,
                              std::initializer_list<const char *> args) {
    std::vector<char *> argv = make_argv(args);
    string_t *error = nullptr;
    cmdline_options_t *options = parse(self, argv, &error);
    EXPECT_EQ(error, nullptr) << "parse failed unexpectedly";
    return options;
  }

  // Convenience: parses argv against the given parser, asserting
  // failure and returning the error text for inspection.
  std::string parse_fail(cmdline_t *self,
                         std::initializer_list<const char *> args) {
    std::vector<char *> argv = make_argv(args);
    string_t *error = nullptr;
    cmdline_options_t *options = parse(self, argv, &error);
    EXPECT_EQ(options, nullptr) << "parse succeeded unexpectedly";
    if (error == nullptr) {
      return "";
    }
    std::string text(string_get_data(error));
    delete_string(&error);
    return text;
  }

  CallbackCapture capture;
};

// ---------------------------------------------------------------------------
// create_cmdline / delete_cmdline
// ---------------------------------------------------------------------------

// Default program name is "clux" when NULL; delete must free everything.
TEST_F(TestCmdline, CreateDefaultsProgramToCluxWhenNull) {
  cmdline_t *self = create_cmdline(allocator, nullptr, nullptr);
  ASSERT_NE(self, nullptr);
  string_t *usage = cmdline_usage(self, allocator);
  EXPECT_NE(std::strstr(string_get_data(usage), "Usage: clux"), nullptr);
  delete_string(&usage);
  delete_cmdline(&self);
  EXPECT_EQ(self, nullptr);
}

// delete_cmdline is idempotent and NULL-safe in both argument forms.
TEST_F(TestCmdline, DeleteIsIdempotentAndNullSafe) {
  delete_cmdline(nullptr);
  cmdline_t *null_cmdline = nullptr;
  delete_cmdline(&null_cmdline);
  EXPECT_EQ(null_cmdline, nullptr);
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  delete_cmdline(&self);
  EXPECT_EQ(self, nullptr); // the out-param is nulled
  delete_cmdline(&self);    // double delete must not crash or leak
  EXPECT_EQ(self, nullptr);
}

// ---------------------------------------------------------------------------
// cmdline_add_command
// ---------------------------------------------------------------------------

// NULL self, NULL spec, NULL name, and empty name are all rejected.
TEST_F(TestCmdline, AddCommandRejectsNullSelfSpecAndName) {
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  EXPECT_FALSE(cmdline_add_command(nullptr, &spec));

  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  EXPECT_FALSE(cmdline_add_command(self, nullptr));
  spec.name = nullptr;
  EXPECT_FALSE(cmdline_add_command(self, &spec));
  spec.name = "";
  EXPECT_FALSE(cmdline_add_command(self, &spec));
  delete_cmdline(&self);
}

// option_count > 0 with a NULL options table is rejected.
TEST_F(TestCmdline, AddCommandRejectsOptionsCountMismatch) {
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  spec.option_count = 2; // options stays NULL
  EXPECT_FALSE(cmdline_add_command(self, &spec));
  delete_cmdline(&self);
}

// A duplicate command name is rejected; the first registration wins.
TEST_F(TestCmdline, AddCommandRejectsDuplicateName) {
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  EXPECT_TRUE(cmdline_add_command(self, &spec));
  EXPECT_FALSE(cmdline_add_command(self, &spec));
  delete_cmdline(&self);
}

// The option table is deep-copied: mutating the caller's array after
// registration must not affect parsing.
TEST_F(TestCmdline, AddCommandCopiesOptionTable) {
  cmdline_option_t options[1] = {};
  options[0].name = "flag";
  options[0].short_name = 'f';
  options[0].type = CMDLINE_OPTION_FLAG;

  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  spec.options = options;
  spec.option_count = 1;
  ASSERT_TRUE(cmdline_add_command(self, &spec));

  // Mutate the original table beyond recognition.
  options[0].name = "renamed";
  options[0].type = CMDLINE_OPTION_STRING;

  cmdline_options_t *parsed =
      parse_ok(self, {"prog", "run", "--flag"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_TRUE(cmdline_options_get_flag(parsed, "flag"));
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// A command registered with zero options parses cleanly.
TEST_F(TestCmdline, AddCommandAcceptsZeroOptionCommand) {
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  EXPECT_TRUE(cmdline_add_command(self, &spec));
  cmdline_options_t *parsed = parse_ok(self, {"prog", "run"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_command(parsed), std::string("run"));
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// ---------------------------------------------------------------------------
// cmdline_parse: shape and dispatch
// ---------------------------------------------------------------------------

// NULL self -> NULL; NULL argv or argc < 2 -> "missing command".
TEST_F(TestCmdline, ParseRejectsNullSelf) {
  string_t *error = nullptr;
  EXPECT_EQ(cmdline_parse(nullptr, 2, make_argv({"prog", "run"}).data(),
                          &error),
            nullptr);
  EXPECT_EQ(error, nullptr);
}

TEST_F(TestCmdline, ParseRejectsNullArgv) {
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  EXPECT_EQ(parse_fail(self, {"prog"}), "missing command");
  std::vector<char *> argv = make_argv({"prog", "run"});
  string_t *error = nullptr;
  EXPECT_EQ(cmdline_parse(self, 1, argv.data(), &error), nullptr);
  EXPECT_NE(error, nullptr);
  EXPECT_STREQ(string_get_data(error), "missing command");
  delete_string(&error);
  // argc suggests a command is present but argv is NULL.
  error = nullptr;
  EXPECT_EQ(cmdline_parse(self, 2, nullptr, &error), nullptr);
  EXPECT_NE(error, nullptr);
  EXPECT_STREQ(string_get_data(error), "missing command");
  delete_string(&error);
  delete_cmdline(&self);
}

// A NULL error out-parameter must be tolerated on every failure path.
TEST_F(TestCmdline, ParseToleratesNullErrorOutParam) {
  cmdline_t *self = make_build_parser();
  std::vector<char *> argv = make_argv({"prog", "build", "--nope"});
  EXPECT_EQ(cmdline_parse(self, static_cast<int>(argv.size()), argv.data(),
                          nullptr),
            nullptr);
  argv = make_argv({"prog", "nope"});
  EXPECT_EQ(cmdline_parse(self, static_cast<int>(argv.size()), argv.data(),
                          nullptr),
            nullptr);
  argv = make_argv({"prog"});
  EXPECT_EQ(cmdline_parse(self, static_cast<int>(argv.size()), argv.data(),
                          nullptr),
            nullptr);
  delete_cmdline(&self);
}

// An unknown subcommand produces a descriptive error.
TEST_F(TestCmdline, ParseRejectsUnknownCommand) {
  cmdline_t *self = make_build_parser();
  EXPECT_EQ(parse_fail(self, {"prog", "nope"}), "unknown command 'nope'");
  delete_cmdline(&self);
}

// argv[0] NULL: the options fall back to the parser's program name.
TEST_F(TestCmdline, ParseFallsBackToParserProgramWhenArgv0Null) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed = parse_ok(self, {nullptr, "build"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_STREQ(cmdline_options_get_program(parsed), "prog");
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// delete_cmdline_options is idempotent and NULL-safe.
TEST_F(TestCmdline, DeleteOptionsIsIdempotentAndNullSafe) {
  delete_cmdline_options(nullptr);
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed = parse_ok(self, {"prog", "build"});
  delete_cmdline_options(&parsed);
  EXPECT_EQ(parsed, nullptr); // the out-param is nulled
  delete_cmdline_options(&parsed); // double delete must not crash or leak
  EXPECT_EQ(parsed, nullptr);
  delete_cmdline(&self);
}

// ---------------------------------------------------------------------------
// cmdline_parse: long options
// ---------------------------------------------------------------------------

// Unknown long and short options are rejected with distinct messages.
TEST_F(TestCmdline, ParseRejectsUnknownLongAndShortOptions) {
  cmdline_t *self = make_build_parser();
  EXPECT_EQ(parse_fail(self, {"prog", "build", "--nope"}),
            "unknown option '--nope'");
  EXPECT_EQ(parse_fail(self, {"prog", "build", "-Z"}),
            "unknown option '-Z'");
  delete_cmdline(&self);
}

// "--" forces positional mode: later dashed tokens stay positional.
TEST_F(TestCmdline, ParseDoubleDashForcesPositionalMode) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed = parse_ok(
      self, {"prog", "build", "--", "--force", "-Z", "--", "-"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_positional_count(parsed), 4u);
  EXPECT_STREQ(cmdline_options_get_positional(parsed, 0), "--force");
  EXPECT_STREQ(cmdline_options_get_positional(parsed, 1), "-Z");
  EXPECT_STREQ(cmdline_options_get_positional(parsed, 2), "--");
  EXPECT_STREQ(cmdline_options_get_positional(parsed, 3), "-");
  EXPECT_FALSE(cmdline_options_get_flag(parsed, "force"));
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// A bare "-" is treated as a positional, not as an option.
TEST_F(TestCmdline, ParseTreatsBareDashAsPositional) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed = parse_ok(self, {"prog", "build", "-", "x"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_positional_count(parsed), 2u);
  EXPECT_STREQ(cmdline_options_get_positional(parsed, 0), "-");
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// "--=value" has an empty option name and is rejected.
TEST_F(TestCmdline, ParseRejectsEmptyLongOptionName) {
  cmdline_t *self = make_build_parser();
  EXPECT_EQ(parse_fail(self, {"prog", "build", "--=v"}), "invalid option '--=v'");
  delete_cmdline(&self);
}

// An overlong option name (>= 128 chars) is rejected.
TEST_F(TestCmdline, ParseRejectsOverlongOptionName) {
  cmdline_t *self = make_build_parser();
  std::string name(200, 'a');
  EXPECT_EQ(parse_fail(self, {"prog", "build", ("--" + name).c_str()}),
            "option name too long '--" + name + "'");
  delete_cmdline(&self);
}

// A flag via long form sets present; an inline value is rejected.
TEST_F(TestCmdline, ParseLongFlagAndRejectsInlineValue) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed = parse_ok(self, {"prog", "build", "--force"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_TRUE(cmdline_options_get_flag(parsed, "force"));
  delete_cmdline_options(&parsed);

  EXPECT_EQ(parse_fail(self, {"prog", "build", "--force=1"}),
            "option '--force' does not take a value");
  delete_cmdline(&self);
}

// A required-value long option takes "--name value" and "--name=value".
TEST_F(TestCmdline, ParseLongStringValueForms) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed =
      parse_ok(self, {"prog", "build", "--output", "a.cx"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_STREQ(cmdline_options_get_string(parsed, "output"), "a.cx");
  delete_cmdline_options(&parsed);

  parsed = parse_ok(self, {"prog", "build", "--output=b.cx"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_STREQ(cmdline_options_get_string(parsed, "output"), "b.cx");
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// A required-value long option missing its value at end of argv fails.
TEST_F(TestCmdline, ParseLongOptionRequiresValue) {
  cmdline_t *self = make_build_parser();
  EXPECT_EQ(parse_fail(self, {"prog", "build", "--output"}),
            "option '--output' requires a value");
  delete_cmdline(&self);
}

// An optional-value long option: bare form falls back to the default;
// inline form uses the given value.
TEST_F(TestCmdline, ParseOptionalValueFallsBackToDefault) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed = parse_ok(self, {"prog", "build", "--num"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_int(parsed, "num"), 1); // default "1"
  delete_cmdline_options(&parsed);

  parsed = parse_ok(self, {"prog", "build", "--num=7"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_int(parsed, "num"), 7);
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// An optional-value long option with no default falls back to "" (which
// is then rejected by the int conversion).
TEST_F(TestCmdline, ParseOptionalValueWithoutDefaultUsesEmptyString) {
  const cmdline_option_t options[] = {
      {"opt", 0, CMDLINE_OPTION_STRING, false, true, nullptr, nullptr,
       nullptr},
  };
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  spec.options = options;
  spec.option_count = 1;
  ASSERT_TRUE(cmdline_add_command(self, &spec));

  cmdline_options_t *parsed = parse_ok(self, {"prog", "run", "--opt"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_STREQ(cmdline_options_get_string(parsed, "opt"), "");
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// Non-flag defaults are pre-parsed: they are queryable even when the
// option never appears on the command line.
TEST_F(TestCmdline, ParsePreParsesDefaultsForNonFlagOptions) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed =
      parse_ok(self, {"prog", "build", "--output", "x"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_int(parsed, "num"), 1);
  EXPECT_EQ(cmdline_options_get_uint(parsed, "port"), 8080u);
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// A default that cannot be converted makes the whole parse fail up front.
TEST_F(TestCmdline, ParseFailsWhenDefaultIsInvalid) {
  const cmdline_option_t options[] = {
      {"num", 0, CMDLINE_OPTION_INT, false, false, "not-a-number", nullptr,
       nullptr},
  };
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  spec.options = options;
  spec.option_count = 1;
  ASSERT_TRUE(cmdline_add_command(self, &spec));
  EXPECT_EQ(parse_fail(self, {"prog", "run"}),
            "invalid integer value 'not-a-number' for option '--num'");
  delete_cmdline(&self);
}

// The required-options check runs after parsing: a required option that
// was never supplied produces a "missing required option" error.
TEST_F(TestCmdline, ParseRejectsMissingRequiredOption) {
  const cmdline_option_t options[] = {
      {"output", 0, CMDLINE_OPTION_STRING, true, false, nullptr,
       "Output path", nullptr},
  };
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "build";
  spec.options = options;
  spec.option_count = 1;
  ASSERT_TRUE(cmdline_add_command(self, &spec));
  EXPECT_EQ(parse_fail(self, {"prog", "build"}),
            "missing required option '--output'");
  // Supplying the required option makes the same command parse.
  cmdline_options_t *parsed =
      parse_ok(self, {"prog", "build", "--output", "o.cx"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_STREQ(cmdline_options_get_string(parsed, "output"), "o.cx");
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// Positionals accumulate in order, both before and after options;
// out-of-range reads return NULL.
TEST_F(TestCmdline, ParseCollectsPositionalsInOrder) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed = parse_ok(
      self, {"prog", "build", "--output", "out.cx", "a.cx", "--force",
             "b.cx"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_positional_count(parsed), 2u);
  EXPECT_STREQ(cmdline_options_get_positional(parsed, 0), "a.cx");
  EXPECT_STREQ(cmdline_options_get_positional(parsed, 1), "b.cx");
  EXPECT_EQ(cmdline_options_get_positional(parsed, 2), nullptr);
  EXPECT_EQ(cmdline_options_get_positional(parsed, 999), nullptr);
  EXPECT_EQ(cmdline_options_get_positional_count(nullptr), 0u);
  EXPECT_EQ(cmdline_options_get_positional(nullptr, 0), nullptr);
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// A missing positional summary is fine; get_command/get_program report
// the dispatched command and argv[0].
TEST_F(TestCmdline, ParseReportsCommandAndProgram) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed =
      parse_ok(self, {"./bin/prog", "build", "--output", "x"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_STREQ(cmdline_options_get_command(parsed), "build");
  EXPECT_STREQ(cmdline_options_get_program(parsed), "./bin/prog");
  EXPECT_EQ(cmdline_options_get_command(nullptr), nullptr);
  EXPECT_EQ(cmdline_options_get_program(nullptr), nullptr);
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// ---------------------------------------------------------------------------
// cmdline_parse: short options
// ---------------------------------------------------------------------------

// Short flag; trailing characters after a short flag are rejected.
TEST_F(TestCmdline, ParseShortFlagAndRejectsTrailingCharacters) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed = parse_ok(self, {"prog", "build", "-f"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_TRUE(cmdline_options_get_flag(parsed, "force"));
  delete_cmdline_options(&parsed);

  EXPECT_EQ(parse_fail(self, {"prog", "build", "-fx"}),
            "unexpected characters after option '-f'");
  delete_cmdline(&self);
}

// Short value options: "-svalue", "-s value", and missing value at end.
TEST_F(TestCmdline, ParseShortValueForms) {
  const cmdline_option_t options[] = {
      {"out", 'o', CMDLINE_OPTION_STRING, false, false, nullptr, nullptr,
       nullptr},
  };
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  spec.options = options;
  spec.option_count = 1;
  ASSERT_TRUE(cmdline_add_command(self, &spec));

  // "-ofile.cx" means -o with attached value "file.cx" (arg + 2).
  cmdline_options_t *parsed = parse_ok(self, {"prog", "run", "-ofile.cx"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_STREQ(cmdline_options_get_string(parsed, "out"), "file.cx");
  delete_cmdline_options(&parsed);

  parsed = parse_ok(self, {"prog", "run", "-o", "file.cx"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_STREQ(cmdline_options_get_string(parsed, "out"), "file.cx");
  delete_cmdline_options(&parsed);

  EXPECT_EQ(parse_fail(self, {"prog", "run", "-o"}),
            "option '-o' requires a value");
  delete_cmdline(&self);
}

// A short optional-value option falls back to its default when bare.
TEST_F(TestCmdline, ParseShortOptionalValueFallsBackToDefault) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed = parse_ok(self, {"prog", "build", "-n"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_int(parsed, "num"), 1);
  delete_cmdline_options(&parsed);

  parsed = parse_ok(self, {"prog", "build", "-n9"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_int(parsed, "num"), 9);
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// ---------------------------------------------------------------------------
// cmdline_parse: typed value conversion (INT / UINT)
// ---------------------------------------------------------------------------

// INT accepts int64 boundaries and negative values.
TEST_F(TestCmdline, ParseIntAcceptsBoundariesAndNegatives) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed = parse_ok(
      self,
      {"prog", "build", "--big=-9223372036854775808", "--num=-1"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_int(parsed, "big"), INT64_MIN);
  EXPECT_EQ(cmdline_options_get_int(parsed, "num"), -1);
  delete_cmdline_options(&parsed);

  // Passing the same option twice overwrites the earlier value.
  parsed = parse_ok(self,
                    {"prog", "build", "-n-1", "--num=9223372036854775807"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_int(parsed, "num"), INT64_MAX);
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// INT rejects garbage, numeric-prefixed garbage, non-decimal suffixes,
// empty values, and out-of-range values.
TEST_F(TestCmdline, ParseIntRejectsInvalidValues) {
  cmdline_t *self = make_build_parser();
  EXPECT_EQ(parse_fail(self, {"prog", "build", "-ngarbage"}),
            "invalid integer value 'garbage' for option '--num'");
  EXPECT_EQ(parse_fail(self, {"prog", "build", "-n12x"}),
            "invalid integer value '12x' for option '--num'");
  EXPECT_EQ(parse_fail(self, {"prog", "build", "-n0x10"}),
            "invalid integer value '0x10' for option '--num'");
  EXPECT_EQ(parse_fail(self, {"prog", "build", "--num="}),
            "invalid integer value '' for option '--num'");
  EXPECT_EQ(parse_fail(
                self,
                {"prog", "build", "--num=99999999999999999999999"}),
      "invalid integer value '99999999999999999999999' for option '--num'");
  delete_cmdline(&self);
}

// UINT accepts 0 and uint64 max; leading '-', garbage, empty, and
// overflow are rejected.
TEST_F(TestCmdline, ParseUintBoundariesAndRejections) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed = parse_ok(self, {"prog", "build", "-p0"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_uint(parsed, "port"), 0u);
  delete_cmdline_options(&parsed);

  parsed = parse_ok(self, {"prog", "build", "--port=18446744073709551615"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_EQ(cmdline_options_get_uint(parsed, "port"),
            18446744073709551615ull);
  delete_cmdline_options(&parsed);

  EXPECT_EQ(parse_fail(self, {"prog", "build", "-p-1"}),
            "invalid unsigned value '-1' for option '--port'");
  EXPECT_EQ(parse_fail(self, {"prog", "build", "-p-0"}),
            "invalid unsigned value '-0' for option '--port'");
  EXPECT_EQ(parse_fail(self, {"prog", "build", "-px"}),
            "invalid unsigned value 'x' for option '--port'");
  EXPECT_EQ(parse_fail(self, {"prog", "build", "-p12x"}),
            "invalid unsigned value '12x' for option '--port'");
  EXPECT_EQ(parse_fail(self, {"prog", "build", "--port="}),
            "invalid unsigned value '' for option '--port'");
  EXPECT_EQ(parse_fail(
                self,
                {"prog", "build", "--port=18446744073709551616"}),
      "invalid unsigned value '18446744073709551616' for option '--port'");
  delete_cmdline(&self);
}

// ---------------------------------------------------------------------------
// cmdline_parse: validate hooks
// ---------------------------------------------------------------------------

// A validate hook that passes lets conversion proceed; a silent
// rejection produces the bare error message.
TEST_F(TestCmdline, ParseValidateHookPassAndSilentReject) {
  const cmdline_option_t options[] = {
      {"color", 'c', CMDLINE_OPTION_STRING, false, false, nullptr, nullptr,
       validate_accept},
  };
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  spec.options = options;
  spec.option_count = 1;
  ASSERT_TRUE(cmdline_add_command(self, &spec));

  cmdline_options_t *parsed = parse_ok(self, {"prog", "run", "-cred"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_STREQ(cmdline_options_get_string(parsed, "color"), "red");
  delete_cmdline_options(&parsed);

  cmdline_option_t bad_options[1];
  std::memcpy(bad_options, options, sizeof(bad_options));
  bad_options[0].validate = validate_reject_silent;
  cmdline_t *other = create_cmdline(allocator, "prog", nullptr);
  spec.options = bad_options;
  ASSERT_TRUE(cmdline_add_command(other, &spec));
  EXPECT_EQ(parse_fail(other, {"prog", "run", "-cblue"}),
            "invalid value 'blue' for option '--color'");
  delete_cmdline(&other);
  delete_cmdline(&self);
}

// A rejecting hook that wrote a reason folds it into the error after a
// colon.
TEST_F(TestCmdline, ParseValidateHookReasonIsFoldedIntoError) {
  const cmdline_option_t options[] = {
      {"color", 'c', CMDLINE_OPTION_STRING, false, false, nullptr, nullptr,
       validate_reject_with_reason},
  };
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  spec.options = options;
  spec.option_count = 1;
  ASSERT_TRUE(cmdline_add_command(self, &spec));

  EXPECT_EQ(parse_fail(self, {"prog", "run", "--color=green"}),
            "invalid value 'green' for option '--color': not a color: green");
  delete_cmdline(&self);
}

// A validating INT option still runs strtoll conversion after the hook
// passes, so a hook-accepted non-number still fails.
TEST_F(TestCmdline, ParseValidateRunsBeforeIntConversion) {
  const cmdline_option_t options[] = {
      {"num", 'n', CMDLINE_OPTION_INT, false, false, nullptr, nullptr,
       validate_accept},
  };
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  spec.options = options;
  spec.option_count = 1;
  ASSERT_TRUE(cmdline_add_command(self, &spec));

  EXPECT_EQ(parse_fail(self, {"prog", "run", "-nabc"}),
            "invalid integer value 'abc' for option '--num'");
  delete_cmdline(&self);
}

// ---------------------------------------------------------------------------
// Query API
// ---------------------------------------------------------------------------

// Type-mismatched queries return 0/NULL/false instead of misreading.
TEST_F(TestCmdline, QueriesReturnDefaultsOnTypeMismatch) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed =
      parse_ok(self, {"prog", "build", "--force", "--output=out.cx",
                      "--num=3", "--port=80"});
  ASSERT_NE(parsed, nullptr);
  // "output" is a STRING: numeric/flag views of it must fail.
  EXPECT_EQ(cmdline_options_get_int(parsed, "output"), 0);
  EXPECT_EQ(cmdline_options_get_uint(parsed, "output"), 0u);
  EXPECT_FALSE(cmdline_options_get_flag(parsed, "output"));
  // "num" is an INT: string/uint/flag views fail.
  EXPECT_EQ(cmdline_options_get_string(parsed, "num"), nullptr);
  EXPECT_EQ(cmdline_options_get_uint(parsed, "num"), 0u);
  EXPECT_FALSE(cmdline_options_get_flag(parsed, "num"));
  // "port" is a UINT: string/int/flag views fail.
  EXPECT_EQ(cmdline_options_get_string(parsed, "port"), nullptr);
  EXPECT_EQ(cmdline_options_get_int(parsed, "port"), 0);
  EXPECT_FALSE(cmdline_options_get_flag(parsed, "port"));
  // "force" is a FLAG: value views fail.
  EXPECT_EQ(cmdline_options_get_string(parsed, "force"), nullptr);
  EXPECT_EQ(cmdline_options_get_int(parsed, "force"), 0);
  EXPECT_EQ(cmdline_options_get_uint(parsed, "force"), 0u);
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// has()/get on an unknown name, absent non-default value, and NULL
// options all report "not present".
TEST_F(TestCmdline, QueriesReturnDefaultsForUnknownAndAbsent) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed =
      parse_ok(self, {"prog", "build", "--output", "o"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_FALSE(cmdline_options_has(parsed, "nonexistent"));
  EXPECT_FALSE(cmdline_options_get_flag(parsed, "nonexistent"));
  EXPECT_EQ(cmdline_options_get_string(parsed, "nonexistent"), nullptr);
  EXPECT_EQ(cmdline_options_get_int(parsed, "nonexistent"), 0);
  EXPECT_EQ(cmdline_options_get_uint(parsed, "nonexistent"), 0u);
  // "big" has no default and never appeared.
  EXPECT_FALSE(cmdline_options_has(parsed, "big"));
  EXPECT_EQ(cmdline_options_get_int(parsed, "big"), 0);
  // NULL options object.
  EXPECT_FALSE(cmdline_options_has(nullptr, "big"));
  EXPECT_FALSE(cmdline_options_get_flag(nullptr, "force"));
  EXPECT_EQ(cmdline_options_get_string(nullptr, "output"), nullptr);
  EXPECT_EQ(cmdline_options_get_int(nullptr, "num"), 0);
  EXPECT_EQ(cmdline_options_get_uint(nullptr, "port"), 0u);
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// A NULL option name and an absent, default-less, type-correct entry
// both report "not present" through every query.
TEST_F(TestCmdline, QueriesTolerateNullNameAndAbsentEntry) {
  cmdline_t *self = make_build_parser();
  // "output" (STRING, no default) and "big" (INT, no default) are never
  // supplied, so their entries exist but are not present.
  cmdline_options_t *parsed = parse_ok(self, {"prog", "build"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_FALSE(cmdline_options_has(parsed, nullptr));
  EXPECT_FALSE(cmdline_options_get_flag(parsed, nullptr));
  EXPECT_EQ(cmdline_options_get_string(parsed, nullptr), nullptr);
  EXPECT_EQ(cmdline_options_get_int(parsed, nullptr), 0);
  EXPECT_EQ(cmdline_options_get_uint(parsed, nullptr), 0u);
  EXPECT_FALSE(cmdline_options_has(parsed, "output"));
  EXPECT_EQ(cmdline_options_get_string(parsed, "output"), nullptr);
  EXPECT_EQ(cmdline_options_get_int(parsed, "big"), 0);
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);

  // Same for a default-less UINT that never appears on the command line.
  const cmdline_option_t options[] = {
      {"port", 0, CMDLINE_OPTION_UINT, false, false, nullptr, "Port",
       nullptr},
  };
  cmdline_t *uint_self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  spec.options = options;
  spec.option_count = 1;
  ASSERT_TRUE(cmdline_add_command(uint_self, &spec));
  cmdline_options_t *uint_parsed = parse_ok(uint_self, {"prog", "run"});
  ASSERT_NE(uint_parsed, nullptr);
  EXPECT_FALSE(cmdline_options_has(uint_parsed, "port"));
  EXPECT_EQ(cmdline_options_get_uint(uint_parsed, "port"), 0u);
  delete_cmdline_options(&uint_parsed);
  delete_cmdline(&uint_self);
}

// Options with pre-parsed defaults count as present for has(); values
// supplied on the command line stay queryable via their declared type.
TEST_F(TestCmdline, QueriesReportPresentFlagAndValues) {
  cmdline_t *self = make_build_parser();
  cmdline_options_t *parsed = parse_ok(
      self, {"prog", "build", "--force", "--output=out.cx", "--num=3",
             "--port=80"});
  ASSERT_NE(parsed, nullptr);
  EXPECT_TRUE(cmdline_options_has(parsed, "force"));
  EXPECT_TRUE(cmdline_options_has(parsed, "output"));
  EXPECT_TRUE(cmdline_options_has(parsed, "num")); // default pre-parsed
  EXPECT_TRUE(cmdline_options_has(parsed, "port"));
  EXPECT_TRUE(cmdline_options_get_flag(parsed, "force"));
  EXPECT_STREQ(cmdline_options_get_string(parsed, "output"), "out.cx");
  EXPECT_EQ(cmdline_options_get_int(parsed, "num"), 3);
  EXPECT_EQ(cmdline_options_get_uint(parsed, "port"), 80u);
  delete_cmdline_options(&parsed);
  delete_cmdline(&self);
}

// ---------------------------------------------------------------------------
// Usage text
// ---------------------------------------------------------------------------

// Full byte-exact check of the top-level usage: program line,
// description block, aligned command list, help trailer.
TEST_F(TestCmdline, UsageListsCommandsWithAlignment) {
  cmdline_t *self = create_cmdline(allocator, "prog", "Top desc.");
  cmdline_command_spec_t spec = {};
  spec.name = "build";
  spec.usage = "<files>";
  spec.description = "Build things";
  ASSERT_TRUE(cmdline_add_command(self, &spec));
  spec.name = "run";
  spec.usage = nullptr;
  spec.description = nullptr;
  ASSERT_TRUE(cmdline_add_command(self, &spec));

  string_t *usage = cmdline_usage(self, allocator);
  EXPECT_STREQ(string_get_data(usage),
               "Usage: prog <command> [options] [args]\n"
               "\nTop desc.\n"
               "\nCommands:\n"
               "  build <files>  Build things\n"
               "  run  \n"
               "\nRun 'prog <command> --help' for command options.\n");
  delete_string(&usage);
  delete_cmdline(&self);
}

// Without a description the usage skips the description block.
TEST_F(TestCmdline, UsageOmitsMissingDescription) {
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  ASSERT_TRUE(cmdline_add_command(self, &spec));

  string_t *usage = cmdline_usage(self, allocator);
  EXPECT_STREQ(string_get_data(usage),
               "Usage: prog <command> [options] [args]\n"
               "\nCommands:\n"
               "  run\n"
               "\nRun 'prog <command> --help' for command options.\n");
  delete_string(&usage);
  delete_cmdline(&self);
}

// Full byte-exact check of a command usage: option-column alignment,
// [=<VALUE>] vs <VALUE>, "(required)" suffix, missing help, trailer.
TEST_F(TestCmdline, CommandUsageFormatsOptionTable) {
  const cmdline_option_t options[] = {
      {"force", 'f', CMDLINE_OPTION_FLAG, false, false, nullptr,
       "Force rebuild", nullptr},
      {"output", 0, CMDLINE_OPTION_STRING, true, false, nullptr,
       "Output path", nullptr},
      {"num", 'n', CMDLINE_OPTION_INT, false, true, "1", nullptr, nullptr},
  };
  cmdline_t *self = create_cmdline(allocator, "prog", "Prog description.");
  cmdline_command_spec_t spec = {};
  spec.name = "build";
  spec.usage = "<files>";
  spec.description = "Build things";
  spec.options = options;
  spec.option_count = 3;
  ASSERT_TRUE(cmdline_add_command(self, &spec));

  string_t *usage = cmdline_command_usage(self, "build", allocator);
  // Option column width is max(8 + name + value-suffix) = 22; each line
  // is padded up to the column, then two spaces separate it from the
  // help text. The --help trailer pads to the same column.
  EXPECT_STREQ(string_get_data(usage),
               "Usage: prog build <files>\n"
               "\nBuild things\n"
               "\nOptions:\n"
               "  -f, --force           Force rebuild\n"
               "      --output <VALUE>  Output path (required)\n"
               "  -n, --num [=<VALUE>]  \n"
               "      --help            Show this help\n");
  delete_string(&usage);
  delete_cmdline(&self);
}

// Command usage for an unknown command and for a zero-option command
// (width collapses to the --help line, which pads to at least itself).
TEST_F(TestCmdline, CommandUsageUnknownAndZeroOptionCommands) {
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  ASSERT_TRUE(cmdline_add_command(self, &spec));

  string_t *usage = cmdline_command_usage(self, "nope", allocator);
  EXPECT_STREQ(string_get_data(usage), "Unknown command 'nope'\n");
  delete_string(&usage);

  usage = cmdline_command_usage(self, "run", allocator);
  // Zero options: width collapses to strlen("  -h, --help") = 12 and
  // the trailer pads by 12 - 12 + 2 = 2 spaces.
  EXPECT_STREQ(string_get_data(usage),
               "Usage: prog run\n"
               "\nOptions:\n"
               "      --help  Show this help\n");
  delete_string(&usage);
  delete_cmdline(&self);
}

// A long option name wider than the --help line pushes the whole
// alignment column wider.
TEST_F(TestCmdline, CommandUsageWidthFollowsLongestOption) {
  const cmdline_option_t options[] = {
      {"very-long-option-name", 0, CMDLINE_OPTION_STRING, false, false,
       nullptr, "Wide", nullptr},
  };
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  spec.options = options;
  spec.option_count = 1;
  ASSERT_TRUE(cmdline_add_command(self, &spec));

  string_t *usage = cmdline_command_usage(self, "run", allocator);
  std::string text(string_get_data(usage));
  // "      --very-long-option-name <VALUE>" is the widest line (37
  // chars = 8 + 21-char name + " <VALUE>"); the --help trailer pads
  // by 37 - 12 + 2 = 27 spaces.
  EXPECT_NE(text.find("      --very-long-option-name <VALUE>  Wide\n"),
            std::string::npos);
  EXPECT_NE(text.find("      --help" + std::string(27, ' ') +
                          "Show this help\n"),
            std::string::npos);
  delete_string(&usage);
  delete_cmdline(&self);
}

// ---------------------------------------------------------------------------
// cmdline_run
// ---------------------------------------------------------------------------

// NULL self -> 2.
TEST_F(TestCmdline, RunReturns2OnNullSelf) {
  EXPECT_EQ(cmdline_run(nullptr, 0, nullptr), 2);
}

// Missing argv (NULL or argc < 2) -> usage on stderr, exit 2.
TEST_F(TestCmdline, RunReturns2WhenCommandMissing) {
  cmdline_t *self = make_build_parser();
  EXPECT_EQ(cmdline_run(self, 0, nullptr), 2);
  std::vector<char *> argv = make_argv({"prog"});
  EXPECT_EQ(cmdline_run(self, 1, argv.data()), 2);
  delete_cmdline(&self);
}

// -h / --help as argv[1] prints usage to stdout and exits 0.
TEST_F(TestCmdline, RunTopLevelHelpReturns0) {
  cmdline_t *self = make_build_parser();
  std::vector<char *> argv = make_argv({"prog", "-h"});
  EXPECT_EQ(cmdline_run(self, static_cast<int>(argv.size()), argv.data()), 0);
  argv = make_argv({"prog", "--help"});
  EXPECT_EQ(cmdline_run(self, static_cast<int>(argv.size()), argv.data()), 0);
  delete_cmdline(&self);
}

// Unknown subcommand -> error + usage on stderr, exit 2.
TEST_F(TestCmdline, RunReturns2OnUnknownCommand) {
  cmdline_t *self = make_build_parser();
  std::vector<char *> argv = make_argv({"prog", "nope"});
  EXPECT_EQ(cmdline_run(self, static_cast<int>(argv.size()), argv.data()), 2);
  delete_cmdline(&self);
}

// -h / --help after argv[1] prints the command usage to stdout, exit 0.
TEST_F(TestCmdline, RunCommandHelpReturns0) {
  cmdline_t *self = make_build_parser();
  std::vector<char *> argv = make_argv({"prog", "build", "-o", "x", "--help"});
  EXPECT_EQ(cmdline_run(self, static_cast<int>(argv.size()), argv.data()), 0);
  argv = make_argv({"prog", "build", "-h"});
  EXPECT_EQ(cmdline_run(self, static_cast<int>(argv.size()), argv.data()), 0);
  delete_cmdline(&self);
}

// A "--" before any help token disables the help shortcut: the token is
// parsed as a positional and the callback runs.
TEST_F(TestCmdline, RunIgnoresHelpAfterDoubleDash) {
  cmdline_t *self = make_build_parser();
  capture = CallbackCapture{};
  capture.result = 7;
  std::vector<char *> argv =
      make_argv({"prog", "build", "--output=x", "--", "--help"});
  EXPECT_EQ(cmdline_run(self, static_cast<int>(argv.size()), argv.data()), 7);
  EXPECT_EQ(capture.call_count, 1);
  EXPECT_EQ(capture.positional_count, 1u);
  EXPECT_EQ(capture.first_positional, "--help");
  delete_cmdline(&self);
}

// Parse failure inside run -> "error: ..." + command usage, exit 2.
TEST_F(TestCmdline, RunReturns2OnParseFailure) {
  cmdline_t *self = make_build_parser();
  std::vector<char *> argv = make_argv({"prog", "build", "--bogus"});
  EXPECT_EQ(cmdline_run(self, static_cast<int>(argv.size()), argv.data()), 2);
  argv = make_argv({"prog", "build", "-nbad"});
  EXPECT_EQ(cmdline_run(self, static_cast<int>(argv.size()), argv.data()), 2);
  delete_cmdline(&self);
}

// Success: the callback's return value becomes the exit code, and it
// receives the parsed options and the registered userdata.
TEST_F(TestCmdline, RunReturnsCallbackResult) {
  cmdline_t *self = make_build_parser();
  capture = CallbackCapture{};
  capture.result = 42;
  std::vector<char *> argv =
      make_argv({"prog", "build", "--output=out.cx", "file.cx"});
  EXPECT_EQ(cmdline_run(self, static_cast<int>(argv.size()), argv.data()), 42);
  EXPECT_EQ(capture.call_count, 1);
  EXPECT_EQ(capture.received_userdata, &capture);
  EXPECT_EQ(capture.command, "build");
  EXPECT_EQ(capture.output, "out.cx");
  EXPECT_EQ(capture.positional_count, 1u);
  EXPECT_EQ(capture.first_positional, "file.cx");
  delete_cmdline(&self);
}

// Success with a NULL callback: the options are parsed (and freed) and
// the exit code is 0.
TEST_F(TestCmdline, RunReturns0WhenCallbackIsNull) {
  cmdline_t *self = create_cmdline(allocator, "prog", nullptr);
  cmdline_command_spec_t spec = {};
  spec.name = "run";
  spec.callback = nullptr;
  ASSERT_TRUE(cmdline_add_command(self, &spec));
  std::vector<char *> argv = make_argv({"prog", "run", "a", "b"});
  EXPECT_EQ(cmdline_run(self, static_cast<int>(argv.size()), argv.data()), 0);
  delete_cmdline(&self);
}
