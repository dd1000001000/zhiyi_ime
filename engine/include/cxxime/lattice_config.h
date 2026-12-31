// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The numbers of the candidate search (engine/src/lattice/lattice.h) and of the page made from it: section "lattice" of
// the settings file, docs/settings-guide.md. Prices are in nats, as the language model counts: a reading that costs 2.5
// more has to be e^2.5 = 12 times as likely as words to come before the other one.
#ifndef CXXIME_LATTICE_CONFIG_H_
#define CXXIME_LATTICE_CONFIG_H_

#include <algorithm>

namespace cxxime {

struct LatticeConfig {
    // What a way of typing a syllable costs. Typed in full: nothing.
    double initial = 2.5;       // only its initial: h for hao
    double initial_next = 2.5;  // the same after another initial in the word. No setting: `initial`, or shuangpin's own
    // Shuangpin's instead of these two: its keys read as whole syllables too, which cost nothing.
    double initial_shuangpin = 1.5;
    double initial_next_shuangpin = 0.5;
    // Zhuyin's: its first symbol, instead of `initial`; no tone; symbols in another order (free where tones are required);
    // a sound many do not tell apart (ㄣ ㄥ, ㄗ ㄓ); a character that is not of the first tone where Space ended the syllable
    // and tones are optional, instead of `mark`.
    double initial_zhuyin = 3.5;
    double no_tone = 0.5;
    double any_order = 2.0;
    double alike = 4.0;
    double space_tone = 2.0;
    double initial_once = 1.0;  // and once more for an input that has any
    double open = 0.5;          // the last syllable, of which only the initial is typed so far
    double unfinished = 4.0;    // the last syllable, typed in part: xia for xian
    double fuzzy = 1.6;         // a fuzzy spelling the user turned on
    double slip = 8.0;          // one key wrong: swapped, the key beside it, left out, too many, or z for zh
    double slip_diagonal = 9.0;   // the key above or below
    double slip_first_key = 2.0;  // more for a slip on the first key of the input, which people get right
    double letter_word = 1.6;     // a word with letters, once: other words of the same keys stay before it (空格, K歌)
    double word = 1.0;            // each word after the first: one long word before several short ones
    double mark = 6.0;            // a character that does not take the tone or code typed for it
    // Shuangpin's direct aux codes (vfj: vf + j), once a word however many of its characters have one; and where they come
    // first (advanced.aux_direct_first).
    double aux_letter = 3.0;
    double aux_letter_first = 1.0;

    double left_over = 2.0;       // each key a word leaves for later, where it stands before the words that take more

    // The score of a word the language model does not know: ln P = unknown_word + unknown_word_use * ln(frequency),
    // at most unknown_word_most. The rarest words the model does know lie at -15.4: much below that, two characters
    // that never stand together would come before a word of the dictionary.
    double unknown_word = -17.0;
    double unknown_word_use = 0.3;
    double unknown_word_most = -14.0;

    // What the user's own picks add to a word (learning_bonus).
    double learn_once = 5.0;
    double learn_twice = 10.0;
    double learn_most = 12.0;
    double learn_inside = 0.1;   // the part of it that counts when the word is one of several in a sentence

    // How much is kept while searching. Counts and no clock: a slow computer gives the same list later.
    int nodes = 400;         // places in the word tree per stretch of keys
    int words = 16;          // words per stretch of keys
    int first_words = 60;    // words per stretch from the first key
    int sentences = 24;      // beginnings of sentences per key
    int sentence_slips = 2;  // slips in one sentence; in one word there is at most one
    int slip_keys = 3;       // an input of fewer keys says nothing of a slip
    double gap = 14.0;       // a beginning this much worse than the best one is dropped
    int list = 80;           // sentences given for the whole input
    int longer_words = 200;  // words that go on after the keys (你好吗 for "nihao"), for the later pages

    // The places of the first page that go by the score alone; the others go first to words typed in full
    // (lattice/page_order.h).
    int page_by_score = 3;
    // Where initials and whole syllables look the same (MethodTraits::initials_kept): so many words typed by initials
    // are asked of the models and stand on the first page (one where words typed in full could fill it).
    int initials_on_page = 2;
    // A long input or one still being typed shows one sentence, and a second one only when it is at most this much worse
    // (engine/src/lattice_page.h). In the unit of the final score, where the word-choice model counts too.
    double second_sentence = 2.5;
    int unfinished_syllables = 2;   // so many syllables at the end may still be typed for that: "zaitl" of 再讨论
    int sentences_per_reading = 3;  // so that one reading does not take the places of the others and of the parts (issue #80)
    // An input of at least so many syllables whose sentences and words fill the page has its best part in the last place
    // (中国 for "zhongguoren"). 0: never.
    int part_syllables = 3;

    // The final score of a page (engine/src/lattice_page.h): `word_model` of the word-choice model's ln P of the best
    // `model_list` candidates, `language` of the n-gram's, less the price, plus the picks' gain.
    double word_model = 1.0;
    double language = 0.75;
    // Jyutping's instead: that model knows Cantonese less well than the n-gram made for it.
    double word_model_jyutping = 0.5;
    double language_jyutping = 1.0;
    int model_list = 12;
    // After the pause: `sentence_model` of what the sentence model gives a text less than its best one of the same
    // reading, asked for the first `model_readings` readings. It changes the first candidate only for one that is
    // better by more than `sentence_lead`.
    double sentence_model = 0.25;
    double sentence_lead = 1.0;
    double sentence_lead_hant = 3.0;  // the same in Traditional, which that model knows less well
    int model_readings = 3;
    double most_below = 20.0;   // the most a text can lose by the sentence model
    double not_read = 8.0;      // what one loses that it read no sentence of
    int written_sentences = 4;  // of the sentences it writes for a reading, those that become candidates
    int scored_texts = 6;       // of a reading's candidates, those it scores

    // Inside the ranges docs/settings-guide.md gives.
    void clamp() {
        for (double* price : {&initial, &initial_shuangpin, &initial_next_shuangpin, &initial_zhuyin, &no_tone,
                              &any_order, &alike, &space_tone, &initial_once, &open, &unfinished, &fuzzy, &slip, &slip_diagonal,
                              &slip_first_key, &letter_word, &word, &mark, &aux_letter, &aux_letter_first, &left_over, &unknown_word_use, &learn_once, &learn_twice,
                              &learn_most, &second_sentence, &word_model, &language, &word_model_jyutping, &language_jyutping, &sentence_model, &sentence_lead, &sentence_lead_hant, &most_below, &not_read}) {
            *price = std::clamp(*price, 0.0, 100.0);
        }
        unknown_word = std::clamp(unknown_word, -100.0, 0.0);
        unknown_word_most = std::clamp(unknown_word_most, -100.0, 0.0);
        learn_inside = std::clamp(learn_inside, 0.0, 1.0);
        nodes = std::clamp(nodes, 1, 1000);
        words = std::clamp(words, 1, 1000);
        first_words = std::clamp(first_words, 1, 1000);
        sentences = std::clamp(sentences, 1, 1000);
        sentence_slips = std::clamp(sentence_slips, 0, 8);
        slip_keys = std::clamp(slip_keys, 1, 100);
        gap = std::clamp(gap, 1.0, 100.0);
        list = std::clamp(list, 1, 1000);
        longer_words = std::clamp(longer_words, 0, 10000);
        page_by_score = std::clamp(page_by_score, 1, 10);
        initials_on_page = std::clamp(initials_on_page, 0, 10);
        model_list = std::clamp(model_list, 2, 64);
        model_readings = std::clamp(model_readings, 0, 8);
        unfinished_syllables = std::clamp(unfinished_syllables, 0, 10);
        sentences_per_reading = std::clamp(sentences_per_reading, 1, 100);
        part_syllables = std::clamp(part_syllables, 0, 100);
        written_sentences = std::clamp(written_sentences, 0, 100);
        scored_texts = std::clamp(scored_texts, 1, 100);
    }
};

// What a word gains that was picked `uses` times lately (picks long ago count for less than one): learn_once after one
// pick, learn_twice after two, then 1 more a pick up to learn_most. A gain and no fixed place, so a text that makes no
// sense here still falls behind.
inline double learning_bonus(const LatticeConfig& config, double uses) {
    if (uses <= 1) return config.learn_once * std::max(uses, 0.0);
    if (uses <= 2) return config.learn_once + (config.learn_twice - config.learn_once) * (uses - 1);
    return std::min(config.learn_twice + (uses - 2), std::max(config.learn_most, config.learn_twice));
}

}  // namespace cxxime

#endif  // CXXIME_LATTICE_CONFIG_H_
