#include "filter.hh"

#include <fnmatch.h>

#include <format>
#include <iostream>
#include <mutex>

namespace pkgfile {
namespace filter {

bool Directory::Matches(std::string_view line) const {
  return line.ends_with('/');
}

bool Bin::Matches(std::string_view line) const {
  if (directory_filter_.Matches(line)) {
    return false;
  }

  for (const auto& bin : bins_) {
    // Binaries must start with a PATH component and must be in a subdir of the
    // component.
    if (line.starts_with(bin)) {
      return true;
    }
  }

  return false;
}

Glob::Glob(std::string glob_pattern, bool case_sensitive)
    : glob_pattern_(std::move(glob_pattern)), flags_(FNM_PATHNAME) {
  if (!case_sensitive) {
    flags_ |= FNM_CASEFOLD;
  }
}

bool Glob::Matches(std::string_view line) const {
  // fnmatch needs a NUL-terminated string, but this runs on every candidate
  // line. Reuse a per-thread buffer to avoid an allocation per call. Matching
  // happens concurrently across worker threads, so the buffer must be
  // thread_local rather than a member.
  thread_local std::string buf;
  buf.assign(line);
  return fnmatch(glob_pattern_.c_str(), buf.c_str(), flags_) == 0;
}

Regex::~Regex() { pcre2_code_free(re_); }

// static
std::unique_ptr<Regex> Regex::Compile(const std::string& pattern,
                                      bool case_sensitive) {
  const uint32_t options = case_sensitive ? 0 : PCRE2_CASELESS;
  int errcode;
  PCRE2_SIZE offset;

  pcre2_code* re =
      pcre2_compile(reinterpret_cast<PCRE2_SPTR>(pattern.data()),
                    pattern.size(), options, &errcode, &offset, nullptr);
  if (re == nullptr) {
    PCRE2_UCHAR err[256];
    pcre2_get_error_message(errcode, err, sizeof(err));
    std::cerr << std::format("error: failed to compile regex at char {}: {}\n",
                             offset, reinterpret_cast<const char*>(err));
    return nullptr;
  }

  // JIT is an optimization. If it's unavailable on this platform, pcre2_match
  // transparently uses the interpreter.
  pcre2_jit_compile(re, PCRE2_JIT_COMPLETE);

  return std::make_unique<Regex>(re);
}

bool Regex::Matches(std::string_view line) const {
  // We only care whether there was a match, so the match data needs no
  // capture storage and isn't tied to a particular pattern. Matching runs
  // concurrently across worker threads, so keep one per thread.
  thread_local std::unique_ptr<pcre2_match_data,
                               decltype(&pcre2_match_data_free)>
      md(pcre2_match_data_create(1, nullptr), &pcre2_match_data_free);

  const int rc =
      pcre2_match(re_, reinterpret_cast<PCRE2_SPTR>(line.data()), line.size(),
                  0, PCRE2_NO_UTF_CHECK, md.get(), nullptr);
  if (rc >= 0) {
    return true;
  }

  if (rc != PCRE2_ERROR_NOMATCH) {
    // Resource limits (e.g. JIT stack) would otherwise look like a quiet
    // non-match. Say so once.
    static std::once_flag warned;
    std::call_once(warned, [rc] {
      PCRE2_UCHAR err[256];
      pcre2_get_error_message(rc, err, sizeof(err));
      std::cerr << std::format("warning: regex match error: {}\n",
                               reinterpret_cast<const char*>(err));
    });
  }
  return false;
}

}  // namespace filter
}  // namespace pkgfile
