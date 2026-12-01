#include <string>

#include "log_utils.hpp"
#include "test_framework.hpp"

TEST(truncates_long_values) {
  const std::string value(500, 'a');

  CHECK_EQ(log_utils::sanitize(value), std::string(128, 'a') + "...");
  CHECK_EQ(log_utils::sanitize("short"), std::string("short"));
  CHECK_EQ(log_utils::sanitize(value, 3), std::string("aaa..."));
}

TEST(escapes_control_and_non_printable_characters) {
  CHECK_EQ(log_utils::sanitize("normal-kid_1"), std::string("normal-kid_1"));
  CHECK_EQ(log_utils::sanitize("evil\n2026-01-01 LOG: forged"), std::string("evil?2026-01-01?LOG:?forged"));
  CHECK_EQ(log_utils::sanitize(std::string("\0", 1) + "x", 10), std::string("?x"));
  CHECK_EQ(log_utils::sanitize("with space"), std::string("with?space"));
}

TEST(handles_empty_values) { CHECK_EQ(log_utils::sanitize(""), std::string("")); }

TEST(keeps_spaces_in_complete_messages) {
  CHECK_EQ(log_utils::sanitize_message("token is not trusted"), std::string("token is not trusted"));
  CHECK_EQ(log_utils::sanitize_message("evil\n2026-01-01 LOG: forged"), std::string("evil?2026-01-01 LOG: forged"));
  CHECK_EQ(log_utils::sanitize_message(std::string(500, 'a')), std::string(128, 'a') + "...");
  CHECK_EQ(log_utils::sanitize_message(""), std::string(""));
}
