// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The x86 build has no candidate search: candidates come from the 64-bit server, or from the translators.
#include <cxxime/engine.h>

#include "lattice_source.h"

namespace cxxime {

std::shared_ptr<LatticeSource> LatticeSource::make(const Config&, std::shared_ptr<Dict>, const PinyinResourceSet&,
                                                   const PinyinQueryPolicy&) {
    return nullptr;
}

void index_listed_words(const Dict&, const ExtensionLexicon&) {}

bool Engine::reads_by_lattice(CompositionScheme) const { return false; }

bool Engine::reads_by_lattice(const CompositionState&) const { return false; }

void Engine::recut_zhuyin() {}

TranslationResult Engine::translate_lattice(const CompositionState&, int, int) { return {}; }

TranslationResult Engine::read_letters_by_lattice(const std::string&, const SlotAuxConstraint&) { return {}; }

void Engine::list_lattice_pages(const TranslationResult&, std::size_t, PagingAdmission&, TranslationResult) {}

}  // namespace cxxime
