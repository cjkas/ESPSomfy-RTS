#include <unity.h>
#include <string>
#include "DeviceHealth.h"
#include "ShadeBehaviour.h"

// What people see of the device's health: the radio's state and the last issue.

void setUp() {}
void tearDown() {}

static void test_any_fault_makes_an_enabled_radio_not_healthy() {
  TEST_ASSERT_EQUAL_STRING("healthy", radioHealthText(true, radio_fault_t::none));
  for(uint8_t f = 1; f <= static_cast<uint8_t>(radio_fault_t::hung); f++) {
    TEST_ASSERT_EQUAL_STRING("not healthy", radioHealthText(true, static_cast<radio_fault_t>(f)));
    TEST_ASSERT_EQUAL_STRING("disabled", radioHealthText(false, static_cast<radio_fault_t>(f)));
  }
  TEST_ASSERT_EQUAL_STRING("disabled", radioHealthText(false, radio_fault_t::none));
}
static void test_there_is_no_issue_at_first() {
  LastIssue last;
  TEST_ASSERT_EQUAL_STRING("", last.text());
  TEST_ASSERT_EQUAL_UINT32(0, last.age(500));
  TEST_ASSERT_EQUAL_UINT32(0, last.version());
  TEST_ASSERT_FALSE(last.report(issue_severity_t::error, "", 1));
  TEST_ASSERT_FALSE(last.report(issue_severity_t::error, nullptr, 1));
  TEST_ASSERT_EQUAL_UINT32(0, last.version());
}
static void test_a_new_issue_replaces_the_last() {
  LastIssue last;
  TEST_ASSERT_TRUE(last.report(issue_severity_t::error, "one", 10));
  TEST_ASSERT_TRUE(last.report(issue_severity_t::error, "two", 20));
  TEST_ASSERT_EQUAL_STRING("two", last.text());
  TEST_ASSERT_EQUAL_UINT32(5, last.age(25));
  TEST_ASSERT_EQUAL_UINT32(2, last.version());
}
// Clients hear about it once, and see since when it goes on.
static void test_an_issue_that_keeps_coming_back_counts_once() {
  LastIssue last;
  last.report(issue_severity_t::error, "one", 10);
  uint32_t now = 10;
  for(int i = 0; i < 5; i++) {
    now += ISSUE_REPEAT_S - 1;
    TEST_ASSERT_FALSE(last.report(issue_severity_t::error, "one", now));
  }
  TEST_ASSERT_EQUAL_UINT32(1, last.version());
  TEST_ASSERT_EQUAL_UINT32(now - 10, last.age(now));
}
static void test_the_same_issue_after_a_while_is_new() {
  LastIssue last;
  last.report(issue_severity_t::error, "one", 10);
  TEST_ASSERT_TRUE(last.report(issue_severity_t::error, "one", 10 + ISSUE_REPEAT_S));
  TEST_ASSERT_EQUAL_UINT32(0, last.age(10 + ISSUE_REPEAT_S));
  TEST_ASSERT_EQUAL_UINT32(2, last.version());
}
static void test_an_issue_keeps_its_severity() {
  LastIssue last;
  TEST_ASSERT_EQUAL_STRING("", issueSeverityText(last.severity()));
  last.report(issue_severity_t::warning, "one", 10);
  TEST_ASSERT_EQUAL_STRING("warning", issueSeverityText(last.severity()));
  TEST_ASSERT_TRUE(last.report(issue_severity_t::error, "two", 20));
  TEST_ASSERT_EQUAL_STRING("error", issueSeverityText(last.severity()));
}
static void test_the_same_text_at_another_severity_is_new() {
  LastIssue last;
  last.report(issue_severity_t::warning, "one", 10);
  TEST_ASSERT_TRUE(last.report(issue_severity_t::error, "one", 11));
  TEST_ASSERT_EQUAL_STRING("error", issueSeverityText(last.severity()));
  TEST_ASSERT_EQUAL_UINT32(2, last.version());
}
static void test_a_text_too_long_is_cut_and_still_repeats() {
  LastIssue last;
  const std::string text(ISSUE_SIZE + 40, 'x');
  TEST_ASSERT_TRUE(last.report(issue_severity_t::error, text.c_str(), 1));
  TEST_ASSERT_EQUAL(ISSUE_SIZE - 1, std::string(last.text()).size());
  TEST_ASSERT_FALSE(last.report(issue_severity_t::error, text.c_str(), 2));
}
static void test_a_shade_issue_gives_the_reason_there_is() {
  char buff[ISSUE_SIZE];
  shadeIssueText(buff, sizeof(buff), "Kitchen", ISSUE_NOT_SENT, "The radio is paused");
  TEST_ASSERT_EQUAL_STRING("Kitchen: command not sent. The radio is paused", buff);
  shadeIssueText(buff, sizeof(buff), "Kitchen", ISSUE_STOP, nullptr);
  TEST_ASSERT_EQUAL_STRING("Kitchen: stop not sent, it runs on to its limit", buff);
}
// Nothing is cut off: 20 characters is the longest name.
static void test_every_shade_issue_fits() {
  const std::string name(20, 'N');
  for(const char *what : {ISSUE_NOT_SENT, ISSUE_CUT_SHORT, ISSUE_STOP, ISSUE_FAVORITE})
    for(uint8_t f = 1; f <= static_cast<uint8_t>(radio_fault_t::hung); f++)
      for(bool integrated : {false, true}) {
        const std::string why = radioFaultText(static_cast<radio_fault_t>(f), integrated);
        char buff[ISSUE_SIZE];
        shadeIssueText(buff, sizeof(buff), name.c_str(), what, why.c_str());
        TEST_ASSERT_EQUAL_STRING((name + ": " + what + ". " + why).c_str(), buff);
      }
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_any_fault_makes_an_enabled_radio_not_healthy);
  RUN_TEST(test_there_is_no_issue_at_first);
  RUN_TEST(test_a_new_issue_replaces_the_last);
  RUN_TEST(test_an_issue_that_keeps_coming_back_counts_once);
  RUN_TEST(test_the_same_issue_after_a_while_is_new);
  RUN_TEST(test_an_issue_keeps_its_severity);
  RUN_TEST(test_the_same_text_at_another_severity_is_new);
  RUN_TEST(test_a_text_too_long_is_cut_and_still_repeats);
  RUN_TEST(test_a_shade_issue_gives_the_reason_there_is);
  RUN_TEST(test_every_shade_issue_fits);
  return UNITY_END();
}
