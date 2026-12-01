#pragma once

#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace testfw {

struct test_case {
  std::string name;
  std::function<void()> body;
};

inline std::vector<test_case>& registry() {
  static std::vector<test_case> tests;
  return tests;
}

struct registration {
  registration(const char* name, std::function<void()> body) { registry().push_back({name, std::move(body)}); }
};

class failure : public std::runtime_error {
 public:
  explicit failure(const std::string& message) : std::runtime_error(message) {}
};

inline int run_all() {
  size_t failed = 0;

  for (const auto& test : registry()) {
    try {
      test.body();
      std::cout << "ok    " << test.name << "\n";
    } catch (const std::exception& ex) {
      ++failed;
      std::cout << "FAIL  " << test.name << ": " << ex.what() << "\n";
    }
  }

  std::cout << "\n" << registry().size() - failed << "/" << registry().size() << " tests passed\n";
  return failed == 0 ? 0 : 1;
}

}  // namespace testfw

#define TEST(name)                                                   \
  static void test_##name();                                         \
  static ::testfw::registration register_##name(#name, test_##name); \
  static void test_##name()

#define CHECK(condition)                                                                                               \
  do {                                                                                                                 \
    if (!(condition)) {                                                                                                \
      throw ::testfw::failure(std::string(__FILE__) + ":" + std::to_string(__LINE__) + ": check failed: " #condition); \
    }                                                                                                                  \
  } while (false)

#define CHECK_EQ(actual, expected)                                                                                \
  do {                                                                                                            \
    const auto& actual_value = (actual);                                                                          \
    const auto& expected_value = (expected);                                                                      \
    if (!(actual_value == expected_value)) {                                                                      \
      std::ostringstream message;                                                                                 \
      message << __FILE__ << ":" << __LINE__ << ": expected \"" << expected_value << "\", got \"" << actual_value \
              << "\"";                                                                                            \
      throw ::testfw::failure(message.str());                                                                     \
    }                                                                                                             \
  } while (false)

#define CHECK_THROWS_WITH(expression, substring)                                                                    \
  do {                                                                                                              \
    bool caught = false;                                                                                            \
    try {                                                                                                           \
      (void)(expression);                                                                                           \
    } catch (const std::exception& ex) {                                                                            \
      caught = true;                                                                                                \
      if (std::string(ex.what()).find(substring) == std::string::npos) {                                            \
        throw ::testfw::failure(std::string(__FILE__) + ":" + std::to_string(__LINE__) + ": exception message \"" + \
                                ex.what() + "\" does not contain \"" + substring + "\"");                           \
      }                                                                                                             \
    }                                                                                                               \
    if (!caught) {                                                                                                  \
      throw ::testfw::failure(std::string(__FILE__) + ":" + std::to_string(__LINE__) +                              \
                              ": expected an exception from " #expression);                                         \
    }                                                                                                               \
  } while (false)

#define CHECK_NOTHROW(expression)                                                      \
  do {                                                                                 \
    try {                                                                              \
      (void)(expression);                                                              \
    } catch (const std::exception& ex) {                                               \
      throw ::testfw::failure(std::string(__FILE__) + ":" + std::to_string(__LINE__) + \
                              ": unexpected exception: " + ex.what());                 \
    }                                                                                  \
  } while (false)
