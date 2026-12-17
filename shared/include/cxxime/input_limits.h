// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_INPUT_LIMITS_H_
#define CXXIME_INPUT_LIMITS_H_

#include <cstddef>

namespace cxxime {

constexpr std::size_t kMaxInputCodeLength = 64;
constexpr std::size_t kMaxWubiCodeLength = 4;
constexpr std::size_t kCandidateCapacity = 10;
constexpr std::size_t kCandidateTextCapacity = 256;
// Annotation after a candidate (IPCResponse::candidate_comments), with its terminator.
constexpr std::size_t kCandidateCommentCapacity = 64;
// Learning mode translation of a candidate (candidate_presentation.h), with its terminator.
constexpr std::size_t kCandidateGlossCapacity = 128;
// Issue #69: the most candidates the expanded panel's grid gets at a time (the five rows a
// scrolled panel shows, of up to 10). Server-internal: the client protocol keeps
// kCandidateCapacity.
constexpr std::size_t kExpandedCandidateCapacity = 50;
// Issue #69: rows the expanded panel shows, row 0 (the bar) counted; the whole panel scrolls, so
// row 0 goes out of view under the grid rows. kExpandedVisibleGridRows are the grid rows under
// row 0; the window shows fewer (not below kExpandedMinGridRows) when there is no room by the
// caret.
constexpr int kExpandedVisibleRows = 5;
constexpr int kExpandedVisibleGridRows = kExpandedVisibleRows - 1;
constexpr int kExpandedMinGridRows = 2;

} // namespace cxxime

#endif // CXXIME_INPUT_LIMITS_H_
