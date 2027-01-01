add_executable(PageTabsTest
  PageTabsTest.cpp
  ${REPO_ROOT}/lib/LibraryIndex/PageTabs.cpp
  ${REPO_ROOT}/lib/LibraryIndex/LibraryText.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
)

target_include_directories(PageTabsTest PRIVATE ${REPO_ROOT}/lib/LibraryIndex ${REPO_ROOT}/lib/Utf8)

target_link_libraries(PageTabsTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(PageTabsTest)
