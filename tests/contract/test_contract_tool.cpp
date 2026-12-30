// What the command line tool promises: an argument is either used or refused, and a command that
// does not declare anything creates nothing.
#include "contract_support.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/wait.h>
#endif

using namespace contract;

namespace {

std::string tool_path() {
  std::string path = RE_CLI_PATH;
  if (path.size() >= 2U && path.front() == '"' && path.back() == '"') path = path.substr(1U, path.size() - 2U);
  return path;
}

struct Answer {
  int status = -1;
  std::string output;
  [[nodiscard]] bool has(const std::string& text) const { return output.find(text) != std::string::npos; }
};

std::filesystem::path from_utf8(const std::string& text) {
  return std::filesystem::path(std::u8string(text.begin(), text.end()));
}
std::string to_utf8(const std::filesystem::path& path) {
  const std::u8string text = path.u8string();
  return std::string(text.begin(), text.end());
}

// Runs the tool with these UTF-8 arguments, none of which holds a quote. With `full` its output
// goes where nothing can be written.
Answer run(const Scratch& scratch, const std::vector<std::string>& arguments, bool full = false) {
  Answer answer;
  std::error_code error;
  std::filesystem::create_directories(scratch.path(), error);
  const std::filesystem::path sink = scratch.path() / "output.txt";
#if defined(_WIN32)
  { std::ofstream(sink, std::ios::binary | std::ios::trunc) << ""; }
  std::wstring line = L"\"" + from_utf8(tool_path()).wstring() + L"\"";
  for (const std::string& argument : arguments) line += L" \"" + from_utf8(argument).wstring() + L"\"";
  SECURITY_ATTRIBUTES inherit{};
  inherit.nLength = sizeof(inherit);
  inherit.bInheritHandle = TRUE;
  const HANDLE out = ::CreateFileW(sink.c_str(), full ? GENERIC_READ : GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
  if (out == INVALID_HANDLE_VALUE) return answer;
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdOutput = out;
  startup.hStdError = out;
  PROCESS_INFORMATION process{};
  if (::CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                       &startup, &process)) {
    static_cast<void>(::WaitForSingleObject(process.hProcess, INFINITE));
    DWORD code = 1U;
    static_cast<void>(::GetExitCodeProcess(process.hProcess, &code));
    answer.status = static_cast<int>(code);
    static_cast<void>(::CloseHandle(process.hThread));
    static_cast<void>(::CloseHandle(process.hProcess));
  }
  static_cast<void>(::CloseHandle(out));
#else
  std::string line = "'" + tool_path() + "'";
  for (const std::string& argument : arguments) line += " '" + argument + "'";
  line += full ? " > /dev/full 2>/dev/null" : " > '" + sink.string() + "' 2>&1";
  const int status = std::system(line.c_str());
  answer.status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
  if (!full) answer.output = contents(sink);
  return answer;
}

const std::string kAt = "2026-01-01T00:00:00Z";

std::vector<std::string> declare(const std::string& store, const std::string& dimension) {
  return {"declare", "--store", store, "--id", "tenant-a-envelope", "--scope", "tenant", "--identity", "tenant-a",
          "--identity-generation", "3", "--dimension", dimension, "--idempotency-key", "declare-1", "--at", kAt};
}

std::vector<std::string> evaluate(const std::string& store, const std::string& dimension) {
  return {"evaluate", "--store", store, "--scope", "tenant", "--identity", "tenant-a", "--identity-generation", "3",
          "--dimension", dimension, "--at", kAt};
}

std::vector<std::string> with(std::vector<std::string> arguments, const std::vector<std::string>& more) {
  arguments.insert(arguments.end(), more.begin(), more.end());
  return arguments;
}

std::vector<std::string> usage_of(const std::string& store, const std::string& dimension, const std::string& key) {
  return {"record-usage", "--store", store, "--id", "tenant-a-envelope", "--dimension", dimension,
          "--idempotency-key", key, "--at", kAt};
}

}  // namespace

RE_TEST(both_spellings_of_an_option_mean_the_same) {
  const Scratch scratch("spelling");
  const std::string store = to_utf8(scratch.path() / "store");
  std::vector<std::string> arguments = declare(store, "power-draw-watts:100");
  arguments.push_back("--dimension=cooling-load-watts:70");
  RE_REQUIRE(run(scratch, arguments).status == 0);
  const Answer shown = run(scratch, {"show", "--store=" + store, "--id=tenant-a-envelope"});
  RE_CHECK(shown.has("power-draw-watts"));
  RE_CHECK(shown.has("cooling-load-watts"));
}

RE_TEST(an_argument_nothing_reads_is_refused) {
  const Scratch scratch("unread");
  const std::string store = to_utf8(scratch.path() / "store");
  RE_REQUIRE(run(scratch, declare(store, "power-draw-watts:100")).status == 0);
  const std::vector<std::string> list = {"list", "--store", store};
  RE_CHECK_EQ(run(scratch, list).status, 0);
  RE_CHECK_NE(run(scratch, with(list, {"tenant-a-envelope"})).status, 0);
  for (const char* const name : {"--value", "--delta", "--observed-at", "--principal-generation"}) {
    RE_CHECK_NE(run(scratch, with(list, {name, "5"})).status, 0);
  }
}

RE_TEST(the_principal_and_the_class_of_the_command_line_are_used) {
  const Scratch scratch("principal");
  const std::string store = to_utf8(scratch.path() / "store");
  RE_REQUIRE(run(scratch, declare(store, "power-draw-watts:100")).status == 0);
  RE_REQUIRE(run(scratch, with(usage_of(store, "power-draw-watts:30", "usage-1"),
                               {"--principal", "principal-a"})).status == 0);
  RE_CHECK(run(scratch, {"committed", "--store", store, "--id", "tenant-a-envelope"}).has("principal-a"));
  std::vector<std::string> exclusive = declare(to_utf8(scratch.path() / "other"), "rack-exposure-class:1:0:0:class-a");
  RE_REQUIRE(run(scratch, exclusive).status == 0);
  const Answer refused = run(scratch, with(evaluate(to_utf8(scratch.path() / "other"), "rack-exposure-class:1"),
                                           {"--class", "class-b"}));
  RE_CHECK(refused.has("RejectedExposureClass") || refused.has("RejectedExclusiveConflict"));
}

RE_TEST(a_principal_count_beyond_the_range_is_refused) {
  const Scratch scratch("principals");
  const std::string store = to_utf8(scratch.path() / "store");
  RE_REQUIRE(run(scratch, declare(store, "power-draw-watts:100")).status == 0);
  RE_REQUIRE(run(scratch, usage_of(store, "power-draw-watts:1:principal-a", "usage-1")).status == 0);
  RE_CHECK(run(scratch, evaluate(store, "power-draw-watts:5:1")).has("Granted"));
  // Cut to 32 bits this is one principal.
  const Answer answer = run(scratch, evaluate(store, "power-draw-watts:5:4294967297"));
  RE_CHECK_NE(answer.status, 0);
  RE_CHECK(!answer.has("Granted"));
}

RE_TEST(only_a_declaration_creates_a_store) {
  const Scratch scratch("mistyped");
  const std::string store = to_utf8(scratch.path() / "mistyped");
  std::vector<std::string> revise = declare(store, "power-draw-watts:100");
  revise.front() = "revise";
  std::vector<std::string> authorize = evaluate(store, "power-draw-watts:5");
  authorize.front() = "authorize";
  const std::vector<std::vector<std::string>> commands = {
      with(revise, {"--expected-revision", "1"}),
      with(authorize, {"--idempotency-key", "ask-1"}),
      usage_of(store, "power-draw-watts:1:principal-a", "usage-1"),
      {"record-observation", "--store", store, "--id", "tenant-a-envelope", "--dimension", "power-draw-watts:1",
       "--idempotency-key", "observe-1", "--at", kAt},
      {"retire", "--store", store, "--id", "tenant-a-envelope", "--expected-revision", "1", "--reason", "gone",
       "--idempotency-key", "retire-1", "--at", kAt},
      {"compact", "--store", store}};
  for (const std::vector<std::string>& command : commands) {
    RE_CHECK_NE(run(scratch, command).status, 0);
    if (std::filesystem::exists(from_utf8(store))) {
      ::testing::report_failure(__FILE__, __LINE__, command.front() + " created a store");
      std::error_code error;
      std::filesystem::remove_all(from_utf8(store), error);
    }
  }
}

RE_TEST(a_declaration_with_a_usage_error_leaves_nothing_behind) {
  const Scratch scratch("usage-error");
  const std::string store = to_utf8(scratch.path() / "store");
  RE_CHECK_NE(run(scratch, declare(store, "no-such-dimension:100")).status, 0);
  RE_CHECK(!std::filesystem::exists(from_utf8(store)));
}

RE_TEST(paths_and_reasons_are_text_in_any_language) {
  const Scratch scratch("text");
  // Greek and Japanese: no single code page holds both.
  const std::string name = "store-\xCE\xB1\xCE\xB2-\xE6\xB8\xAC\xE5\xAE\x9A";
  const std::string store = to_utf8(scratch.path()) + "/" + name;
  RE_REQUIRE(run(scratch, with(declare(store, "power-draw-watts:100"), {"--reason", name})).status == 0);
  RE_CHECK(std::filesystem::exists(scratch.path() / from_utf8(name) / "manifest.renv"));
  RE_CHECK(run(scratch, {"show", "--store", store, "--id", "tenant-a-envelope"}).has(name));
}

RE_TEST(an_answer_that_could_not_be_written_is_a_failure) {
  const Scratch scratch("full");
  const std::string store = to_utf8(scratch.path() / "store");
  RE_REQUIRE(run(scratch, declare(store, "power-draw-watts:100")).status == 0);
  const std::vector<std::string> list = {"list", "--store", store};
  RE_CHECK_EQ(run(scratch, list).status, 0);
  RE_CHECK_NE(run(scratch, list, true).status, 0);
}

RE_TEST(a_date_beyond_the_clock_is_a_usage_error) {
  const Scratch scratch("date");
  const std::string store = to_utf8(scratch.path() / "store");
  std::vector<std::string> arguments = declare(store, "power-draw-watts:100");
  arguments.back() = "2600-01-01T00:00:00Z";
  RE_CHECK_NE(run(scratch, arguments).status, 0);
}
