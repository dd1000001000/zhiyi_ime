// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_WUBI_PROCESSOR_H_
#define CXXIME_WUBI_PROCESSOR_H_

#include <utility>

#include <cxxime/processor.h>
#include <cxxime/table_keys.h>

namespace cxxime {

// The keys of a shape-code table (Wubi 86 or another table, issue #76): its code keys, select keys
// and the page keys of the context.
class WubiProcessor : public IProcessor {
public:
    void set_sentence_input(bool enabled) { sentence_input_ = enabled; }
    void set_table_keys(TableKeys keys) { keys_ = std::move(keys); }
    // A mark that is one of the table's code keys (; , . / of some tables) is typed into the code,
    // not taken as punctuation; letters always are.
    bool accepts_code_key(const KeyEvent& event, const Context& context) const override;
    ProcessResult process_key(const KeyEvent& event, Context& context) override;

private:
    bool sentence_input_ = false;
    TableKeys keys_;  // Wubi 86's by default
};

} // namespace cxxime

#endif // CXXIME_WUBI_PROCESSOR_H_
