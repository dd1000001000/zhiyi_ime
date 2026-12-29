// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The candidate search of one Engine (Engine::lattice_), with the words it reads now.
#pragma once

#include <memory>

#include "lattice/lattice.h"
#include "lattice_source.h"

namespace cxxime {

struct LatticeSession {
    std::shared_ptr<const LatticeWords> words;
    lattice::Lattice search;
};

}  // namespace cxxime
