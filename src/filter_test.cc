#include "filter.hh"

#include <atomic>
#include <thread>
#include <vector>

#include "gtest/gtest.h"

namespace {

TEST(DirectoryFilterTest, MatchesDirectories) {
  pkgfile::filter::Directory filter;

  EXPECT_TRUE(filter.Matches("/bin/"));
  EXPECT_FALSE(filter.Matches("/bin"));
  EXPECT_FALSE(filter.Matches(""));
}

TEST(BinaryFilterTest, MatchesBinaries) {
  std::vector<std::string> bins{
      "/bin",     "/sbin",           "/usr/sbin",
      "/usr/bin", "/some/other/bin", "/some/other/sbin",
  };

  pkgfile::filter::Bin filter(bins);

  EXPECT_TRUE(filter.Matches("/bin/foo"));
  EXPECT_TRUE(filter.Matches("/sbin/foo"));
  EXPECT_TRUE(filter.Matches("/usr/bin/foo"));
  EXPECT_TRUE(filter.Matches("/usr/sbin/foo"));
  EXPECT_TRUE(filter.Matches("/some/other/bin/foo"));
  EXPECT_TRUE(filter.Matches("/some/other/sbin/foo"));
  EXPECT_FALSE(filter.Matches("/abin/foo"));
  EXPECT_FALSE(filter.Matches("/bin/"));
  EXPECT_FALSE(filter.Matches("/sbin/"));
  EXPECT_FALSE(filter.Matches("/abin"));
  EXPECT_FALSE(filter.Matches("/abin/"));
  EXPECT_FALSE(filter.Matches("/bin/foo/"));
  EXPECT_FALSE(filter.Matches("/sbin/foo/"));
}

TEST(NotFilterTest, MatchesNegation) {
  pkgfile::filter::Not filter(std::make_unique<pkgfile::filter::Directory>());

  EXPECT_FALSE(filter.Matches("/bin/"));
  EXPECT_TRUE(filter.Matches("/bin"));
}

TEST(RegexFilterTest, CompilesRegex) {
  EXPECT_NE(nullptr, pkgfile::filter::Regex::Compile("some.*regex", true));
  EXPECT_EQ(nullptr, pkgfile::filter::Regex::Compile("*invalid", true));
}

TEST(RegexFilterTest, MatchesByRegex) {
  {
    auto filter = pkgfile::filter::Regex::Compile("some.*regex", true);

    EXPECT_TRUE(filter->Matches("some goofy regex"));
    EXPECT_FALSE(filter->Matches("someegex"));
    EXPECT_FALSE(filter->Matches("SOME goofy REgex"));
  }

  {
    auto filter = pkgfile::filter::Regex::Compile("some.*regex", false);

    EXPECT_TRUE(filter->Matches("some goofy regex"));
    EXPECT_FALSE(filter->Matches("someegex"));
    EXPECT_TRUE(filter->Matches("SOME goofy REgex"));
  }
}

TEST(RegexFilterTest, AnchorsAlternationAndClasses) {
  auto filter = pkgfile::filter::Regex::Compile(
      R"(^/usr/bin/(ls|cp)$|\.so\.[0-9]+$)", true);
  ASSERT_NE(nullptr, filter);

  EXPECT_TRUE(filter->Matches("/usr/bin/ls"));
  EXPECT_TRUE(filter->Matches("/usr/bin/cp"));
  EXPECT_FALSE(filter->Matches("/usr/bin/lsof"));
  EXPECT_FALSE(filter->Matches("/opt/usr/bin/ls"));
  EXPECT_TRUE(filter->Matches("/usr/lib/libfoo.so.12"));
  EXPECT_FALSE(filter->Matches("/usr/lib/libfoo.so"));
}

TEST(RegexFilterTest, NonAsciiBytes) {
  auto filter = pkgfile::filter::Regex::Compile("caf.*/x$", true);
  ASSERT_NE(nullptr, filter);
  EXPECT_TRUE(filter->Matches("/usr/share/caf\xc3\xa9/x"));
  EXPECT_FALSE(filter->Matches("/usr/share/caf\xc3\xa9/y"));
}

TEST(RegexFilterTest, MatchesConcurrently) {
  auto filter = pkgfile::filter::Regex::Compile("^/usr/bin/", true);
  ASSERT_NE(nullptr, filter);

  std::atomic<int> matches = 0;
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t) {
    threads.emplace_back([&] {
      for (int i = 0; i < 10000; ++i) {
        if (filter->Matches("/usr/bin/foo") &&
            !filter->Matches("/usr/lib/foo")) {
          ++matches;
        }
      }
    });
  }
  for (auto& t : threads) {
    t.join();
  }
  EXPECT_EQ(40000, matches);
}

TEST(GlobFilter, MatchesByGlobCaseSensitive) {
  pkgfile::filter::Glob filter("/usr/bin/*.so", true);

  EXPECT_TRUE(filter.Matches("/usr/bin/foo.so"));
  EXPECT_FALSE(filter.Matches("/usr/bin/foo.SO"));
  // FNM_PATHNAME: '*' does not cross directory separators.
  EXPECT_FALSE(filter.Matches("/usr/bin/sub/foo.so"));
  EXPECT_FALSE(filter.Matches("/usr/lib/foo.so"));
}

TEST(GlobFilter, MatchesByGlobCaseInsensitive) {
  pkgfile::filter::Glob filter("/usr/bin/*.so", false);

  EXPECT_TRUE(filter.Matches("/usr/bin/foo.so"));
  EXPECT_TRUE(filter.Matches("/usr/bin/FOO.SO"));
  EXPECT_FALSE(filter.Matches("/usr/lib/foo.so"));
}

TEST(GlobFilter, ReusedFilterHandlesVaryingLengthInputs) {
  // Exercises the reused per-thread buffer: a shorter input following a longer
  // one must not match against stale trailing bytes.
  pkgfile::filter::Glob filter("*.h", true);

  EXPECT_TRUE(filter.Matches("a_very_long_header_name.h"));
  EXPECT_TRUE(filter.Matches("x.h"));
  EXPECT_FALSE(filter.Matches("x.c"));
  EXPECT_TRUE(filter.Matches("a_very_long_header_name.h"));
}

TEST(AndFilterTest, MatchesByComposite) {
  auto regex_filter = pkgfile::filter::Regex::Compile("some.*regex.*", true);
  auto regex = regex_filter.get();

  auto directory_filter = std::make_unique<pkgfile::filter::Directory>();
  auto directory = directory_filter.get();

  pkgfile::filter::And filter(std::move(regex_filter),
                              std::move(directory_filter));

  {
    // Matches both
    std::string input = "some.regex/";
    EXPECT_TRUE(regex->Matches(input));
    EXPECT_TRUE(directory->Matches(input));
    EXPECT_TRUE(filter.Matches(input));
  }

  {
    // Matches regex, not directory
    std::string input = "some.regex";
    EXPECT_TRUE(regex->Matches(input));
    EXPECT_FALSE(directory->Matches(input));
    EXPECT_FALSE(filter.Matches(input));
  }

  {
    // Matches directory, not regex
    std::string input = "some.rege/";
    EXPECT_FALSE(regex->Matches(input));
    EXPECT_TRUE(directory->Matches(input));
    EXPECT_FALSE(filter.Matches(input));
  }
}

}  // namespace
