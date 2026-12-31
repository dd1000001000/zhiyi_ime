// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/phrase_template.h>

#include <windows.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>
#include <optional>
#include <tuple>
#include <utility>
#include <variant>

#include "phrase_calendar.h"

namespace cxxime {
namespace {

// Compilation is bounded independently of evaluation. In particular, check both parser
// recursion and the height of the resulting graph (including long left-associative chains).
constexpr int kMaxDepth = 16;
constexpr std::size_t kMaxNodes = 2048;
constexpr std::size_t kMaxWorkBytes = 128 * 1024;
constexpr double kScale = 1'000'000;
constexpr std::size_t kNone = static_cast<std::size_t>(-1);

struct Location {
    std::size_t output;
    std::size_t offset;
};

struct Failure {
    Location at;
    const char* reason;
};

[[noreturn]] void fail(Location at, const char* reason) { throw Failure{at, reason}; }

bool letter(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool first_byte(char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }

std::size_t char_count(std::string_view text) {
    return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), first_byte));
}

void append(std::string& text, std::string_view piece, Location at) {
    if (piece.size() > kMaxPhraseTemplateOutputBytes - text.size()) fail(at, "phrases.template_error_too_long");
    text.append(piece);
}

bool valid_clock(const std::tm& t) {
    if (t.tm_year < 1 - 1900 || t.tm_year > 9999 - 1900 || t.tm_mon < 0 || t.tm_mon > 11 ||
        t.tm_mday < 1 || t.tm_mday > 31 || t.tm_hour < 0 || t.tm_hour > 23 || t.tm_min < 0 ||
        t.tm_min > 59 || t.tm_sec < 0 || t.tm_sec > 59)
        return false;
    return phrase_calendar::shift_days(t, 0).tm_mday == t.tm_mday;
}

// shift_days recomputes weekday and day-of-year from the supplied civil date. This also
// works for editor previews where those two derived fields have not been initialized.
int week_day(const std::tm& d) { return (d.tm_wday + 6) % 7 + 1; }

std::tm shifted(const std::tm& t, int days, Location at) {
    const std::tm result = phrase_calendar::shift_days(t, days);
    if (result.tm_year < 1 - 1900 || result.tm_year > 9999 - 1900)
        fail(at, "phrases.template_error_date");
    return result;
}

std::tm weekday(const std::tm& date, int week, int day, Location at) {
    return shifted(date, week * 7 + day - week_day(date), at);
}

std::string digits(int n, std::size_t width) {
    std::string text = std::to_string(n);
    if (text.size() < width) text.insert(0, width - text.size(), '0');
    return text;
}

// Match the longest token first. The same routine checks a literal format at compile time.
std::string formatted(const std::tm& t, bool clock, std::string_view pattern, Location at) {
    static constexpr const char* kWeekdays[] = {"日", "一", "二", "三", "四", "五", "六"};
    std::string result;
    while (!pattern.empty()) {
        if (pattern.front() == '[') {
            const auto end = pattern.find(']');
            if (end == std::string_view::npos) fail(at, "phrases.template_error_format");
            append(result, pattern.substr(1, end - 1), at);
            pattern.remove_prefix(end + 1);
            continue;
        }
        if (pattern.front() == ']') fail(at, "phrases.template_error_format");
        if (!letter(pattern.front())) {
            append(result, pattern.substr(0, 1), at);
            pattern.remove_prefix(1);
            continue;
        }
        const char unit = pattern.front();
        auto token = [&](std::string_view key) {
            if (pattern.substr(0, key.size()) != key) return false;
            pattern.remove_prefix(key.size());
            return true;
        };
        if (token("YYYY"))
            append(result, digits(t.tm_year + 1900, 4), at);
        else if (token("YY"))
            append(result, digits((t.tm_year + 1900) % 100, 2), at);
        else if (token("MM"))
            append(result, digits(t.tm_mon + 1, 2), at);
        else if (token("M"))
            append(result, std::to_string(t.tm_mon + 1), at);
        else if (token("DD"))
            append(result, digits(t.tm_mday, 2), at);
        else if (token("D"))
            append(result, std::to_string(t.tm_mday), at);
        else if (token("dddd"))
            append(result, std::string("星期") + kWeekdays[t.tm_wday], at);
        else if (token("ddd"))
            append(result, std::string("周") + kWeekdays[t.tm_wday], at);
        else if (token("HH") || token("mm") || token("ss")) {
            if (!clock) fail(at, "phrases.template_error_time");
            append(result,
                   digits(unit == 'H'   ? t.tm_hour
                          : unit == 'm' ? t.tm_min
                                        : t.tm_sec,
                          2),
                   at);
        } else
            fail(at, "phrases.template_error_format");
    }
    return result;
}

// Keep arithmetic deterministic for decimal inputs, including 0.1 + 0.2 == 0.3.
// The bound keeps six fractional digits inside the exact integer range of a double.
double checked(double number, Location at) {
    if (!std::isfinite(number) || std::abs(number) > 1'000'000'000) fail(at, "phrases.template_error_number");
    return std::round(number * kScale) / kScale;
}

std::string number_text(double value) {
    if (value == 0) return "0";
    char buffer[40];
    const auto end =
        std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::fixed, 6).ptr;
    std::string result(buffer, end);
    while (result.back() == '0')
        result.pop_back();
    if (result.back() == '.') result.pop_back();
    return result;
}

enum class Type { Text, Number, Boolean, Date, DateTime };
bool calendar(Type type) { return type == Type::Date || type == Type::DateTime; }

enum class Op {
    Literal,
    Negate,
    Not,
    Multiply,
    Divide,
    Modulo,
    Add,
    Subtract,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    Equal,
    NotEqual,
    And,
    Or,
    Today,
    Now,
    Weekday,
    AddDays,
    DayOfWeek,
    Hour,
    Format,
    If,
    PadLeft,
    Upper,
    Lower,
    Replace,
    DaysBetween,
    MonthEnd,
    Quarter
};

struct Function {
    std::string_view name;
    Op op;
    int arity;
};

const Function* function(std::string_view name) {
    static constexpr Function builtins[] = {{"today", Op::Today, 0},
                                            {"now", Op::Now, 0},
                                            {"weekday", Op::Weekday, 2},
                                            {"addDays", Op::AddDays, 2},
                                            {"dayOfWeek", Op::DayOfWeek, 1},
                                            {"hour", Op::Hour, 1},
                                            {"format", Op::Format, 2},
                                            {"if", Op::If, 3},
                                            {"padLeft", Op::PadLeft, 3},
                                            {"upper", Op::Upper, 1},
                                            {"lower", Op::Lower, 1},
                                            {"replace", Op::Replace, 3},
                                            {"daysBetween", Op::DaysBetween, 2},
                                            {"monthEnd", Op::MonthEnd, 1},
                                            {"quarter", Op::Quarter, 1}};
    for (const auto& fn : builtins) {
        if (name == fn.name) return &fn;
    }
    return nullptr;
}

struct Binary {
    std::string_view text;
    Op op;
    int priority;
};

const Binary* binary(std::string_view rest) {
    static constexpr Binary operators[] = {
        {"||", Op::Or, 1},       {"&&", Op::And, 2},       {"==", Op::Equal, 3},
        {"!=", Op::NotEqual, 3}, {"<=", Op::LessEqual, 4}, {">=", Op::GreaterEqual, 4},
        {"<", Op::Less, 4},      {">", Op::Greater, 4},    {"+", Op::Add, 5},
        {"-", Op::Subtract, 5},  {"*", Op::Multiply, 6},   {"/", Op::Divide, 6},
        {"%", Op::Modulo, 6}};
    for (const auto& item : operators) {
        if (rest.substr(0, item.text.size()) == item.text) return &item;
    }
    return nullptr;
}

using Value = std::variant<std::string, double, bool, std::tm>;
using Args = std::array<std::size_t, 3>;

struct Node {
    Location at;
    Type type;
    Op op;
    Args args = {kNone, kNone, kNone};
    Value literal{};
    int depth = 1;
};
} // namespace

// Variable references reuse the index of a previously compiled node. The resulting
// acyclic graph requires no variable lookup or parsing on a keystroke.
struct PhraseTemplateProgram {
    std::vector<std::string> sources;
    std::vector<Node> nodes;
    std::vector<std::vector<std::size_t>> outputs;
};

namespace {
void report(const PhraseTemplateProgram& program, const Failure& failure,
            PhraseTemplateError* error) {
    if (!error || !error->key.empty()) return;
    error->key = failure.reason;
    error->output = failure.at.output;
    if (error->output >= program.sources.size()) return;
    const std::string_view text = program.sources[error->output];
    for (const char ch : text.substr(0, failure.at.offset)) {
        if (ch == '\n') {
            ++error->line;
            error->column = 1;
        } else if (first_byte(ch)) {
            ++error->column;
        }
    }
}

using Bindings = std::map<std::string_view, std::size_t>;

class Parser {
public:
    Parser(PhraseTemplateProgram& program, std::size_t index, const Bindings& definitions)
        : program_(program)
        , source_(program.sources[index])
        , index_(index)
        , names_(definitions) {}

    Bindings definitions() {
        while (definition()) {
        }
        spaces();
        if (pos_ != source_.size()) fail(here(), "phrases.template_error_definition");
        return std::move(names_);
    }

    std::vector<std::size_t> output() {
        while (definition()) {
        }
        std::vector<std::size_t> pieces;
        Location start = here();
        std::string literal;
        auto flush = [&] {
            if (!literal.empty()) {
                pieces.push_back(constant(start, Type::Text, std::move(literal)));
                literal.clear();
            }
        };
        while (pos_ < source_.size()) {
            if (take("$$")) {
                literal += '$';
            } else if (take("${")) {
                flush();
                const auto id = expression(1);
                if (calendar(program_.nodes[id].type))
                    fail(program_.nodes[id].at, "phrases.template_error_format_date");
                pieces.push_back(id);
                expect("}", "phrases.template_error_syntax");
                start = here();
            } else {
                literal += source_[pos_++];
            }
            if (pieces.size() > kMaxNodes) fail(here(), "phrases.template_error_complex");
        }
        flush();
        if (pieces.empty()) fail(here(), "phrases.template_error_empty");
        return pieces;
    }

private:
    Location here() const { return {index_, pos_}; }
    char peek() const { return pos_ < source_.size() ? source_[pos_] : '\0'; }
    bool take(std::string_view token) {
        if (source_.substr(pos_, token.size()) != token) return false;
        pos_ += token.size();
        return true;
    }
    void spaces() {
        while (peek() == ' ' || peek() == '\t' || peek() == '\n')
            ++pos_;
    }
    void expect(std::string_view token, const char* reason) {
        spaces();
        if (!take(token)) fail(here(), reason);
    }
    std::string_view identifier() {
        if (!letter(peek()) && peek() != '_') fail(here(), "phrases.template_error_syntax");
        const std::size_t begin = pos_++;
        while (letter(peek()) || digit(peek()) || peek() == '_')
            ++pos_;
        return source_.substr(begin, pos_ - begin);
    }

    bool definition() {
        const auto before = pos_;
        while (peek() == ' ' || peek() == '\t' || (index_ == 0 && peek() == '\n'))
            ++pos_;
        if (take("${")) {
            spaces();
            if (take("let") && (peek() == ' ' || peek() == '\t')) {
                spaces();
                const Location at = here();
                const auto name = identifier();
                if (function(name) || name == "let" || name == "true" || name == "false" ||
                    names_.count(name))
                    fail(at, "phrases.template_error_variable");
                expect("=", "phrases.template_error_definition");
                const auto value = expression(1);
                expect("}", "phrases.template_error_definition");
                names_.emplace(name, value);
                const auto end = pos_;
                while (peek() == ' ' || peek() == '\t')
                    ++pos_;
                if (peek() == '\n')
                    ++pos_;
                else if (peek() != '\0')
                    pos_ = end;
                return true;
            }
        }
        pos_ = before;
        return false;
    }

    std::size_t add(Node node) {
        if (program_.nodes.size() >= kMaxNodes) fail(node.at, "phrases.template_error_complex");
        for (auto id : node.args) {
            if (id != kNone) node.depth = (std::max)(node.depth, 1 + program_.nodes[id].depth);
        }
        if (node.depth > kMaxDepth) fail(node.at, "phrases.template_error_complex");
        program_.nodes.push_back(std::move(node));
        return program_.nodes.size() - 1;
    }

    std::size_t constant(Location at, Type type, Value value) {
        if (type == Type::Text &&
            std::get<std::string>(value).size() > kMaxPhraseTemplateOutputBytes)
            fail(at, "phrases.template_error_too_long");
        return add(Node{at, type, Op::Literal, {kNone, kNone, kNone}, std::move(value)});
    }

    std::size_t expression(int depth, int minimum = 1) {
        spaces();
        if (depth > kMaxDepth) fail(here(), "phrases.template_error_complex");
        auto lhs = primary(depth);
        for (;;) {
            spaces();
            const auto* bin = binary(source_.substr(pos_));
            if (!bin || bin->priority < minimum) return lhs;
            const auto at = here();
            pos_ += bin->text.size();
            const auto rhs = expression(depth + 1, bin->priority + 1);
            lhs = operation(at, bin->op, {lhs, rhs, kNone});
        }
    }

    std::size_t primary(int depth) {
        const auto at = here();
        if (take("(")) {
            const auto nested = expression(depth + 1);
            expect(")", "phrases.template_error_syntax");
            return nested;
        }
        if (take("-")) return operation(at, Op::Negate, {expression(depth + 1, 7), kNone, kNone});
        if (take("!")) return operation(at, Op::Not, {expression(depth + 1, 7), kNone, kNone});
        if (take("\"")) {
            std::string text;
            while (peek() != '"' && peek() != '\0') {
                if (take("\\")) {
                    if (take("n"))
                        text += '\n';
                    else if (take("t"))
                        text += '\t';
                    else if (take("\""))
                        text += '"';
                    else if (take("\\"))
                        text += '\\';
                    else
                        fail(here(), "phrases.template_error_syntax");
                } else
                    text += source_[pos_++];
            }
            if (!take("\"")) fail(at, "phrases.template_error_syntax");
            return constant(at, Type::Text, std::move(text));
        }
        if (digit(peek())) {
            while (digit(peek()))
                ++pos_;
            if (take(".")) {
                const std::size_t decimals = pos_;
                while (digit(peek()))
                    ++pos_;
                if (decimals == pos_ || pos_ - decimals > 6) fail(at, "phrases.template_error_number");
            }
            double number = 0;
            const auto end = source_.data() + pos_;
            const auto read =
                std::from_chars(source_.data() + at.offset, end, number, std::chars_format::fixed);
            if (read.ec != std::errc{} || read.ptr != end) fail(at, "phrases.template_error_number");
            return constant(at, Type::Number, checked(number, at));
        }
        const auto name = identifier();
        spaces();
        if (!take("(")) {
            if (name == "true" || name == "false")
                return constant(at, Type::Boolean, name == "true");
            const auto it = names_.find(name);
            if (it == names_.end()) fail(at, "phrases.template_error_variable");
            return it->second;
        }
        const auto* fn = function(name);
        if (!fn) fail(at, "phrases.template_error_function");
        Args args{kNone, kNone, kNone};
        for (int i = 0; i < fn->arity; ++i) {
            if (i > 0) expect(",", "phrases.template_error_arguments");
            args[i] = expression(depth + 1);
        }
        expect(")", "phrases.template_error_arguments");
        return operation(at, fn->op, args);
    }

    std::size_t operation(Location at, Op op, Args args) {
        auto type = [&](int slot) { return program_.nodes[args[slot]].type; };
        auto require = [&](bool condition) {
            if (!condition) fail(at, "phrases.template_error_arguments");
        };
        Type result = Type::Number;
        switch (op) {
        case Op::Literal:
            break;
        case Op::Today:
            result = Type::Date;
            break;
        case Op::Now:
            result = Type::DateTime;
            break;
        case Op::Weekday:
            require(type(0) == Type::Number && type(1) == Type::Number);
            result = Type::Date;
            break;
        case Op::AddDays:
            require(calendar(type(0)) && type(1) == Type::Number);
            result = type(0);
            break;
        case Op::DayOfWeek:
        case Op::Quarter:
            require(calendar(type(0)));
            break;
        case Op::MonthEnd:
            require(calendar(type(0)));
            result = type(0);
            break;
        case Op::DaysBetween:
            require(calendar(type(0)) && calendar(type(1)));
            break;
        case Op::Hour:
            require(type(0) == Type::DateTime);
            break;
        case Op::Format: {
            require(calendar(type(0)) && type(1) == Type::Text);
            const Node& format = program_.nodes[args[1]];
            if (format.op == Op::Literal) {
                formatted({}, type(0) == Type::DateTime, std::get<std::string>(format.literal),
                          format.at);
            }
            result = Type::Text;
            break;
        }
        case Op::If:
            require(type(0) == Type::Boolean && type(1) == type(2));
            result = type(1);
            break;
        case Op::PadLeft:
            require((type(0) == Type::Number || type(0) == Type::Text) && type(1) == Type::Number &&
                    type(2) == Type::Text);
            result = Type::Text;
            break;
        case Op::Replace:
            require(type(0) == Type::Text && type(1) == Type::Text && type(2) == Type::Text);
            result = Type::Text;
            break;
        case Op::Upper:
        case Op::Lower:
            require(type(0) == Type::Text);
            result = Type::Text;
            break;
        case Op::Not:
        case Op::And:
        case Op::Or:
            require(type(0) == Type::Boolean && (op == Op::Not || type(1) == Type::Boolean));
            result = Type::Boolean;
            break;
        case Op::Equal:
        case Op::NotEqual:
        case Op::Less:
        case Op::LessEqual:
        case Op::Greater:
        case Op::GreaterEqual:
            require(type(0) == type(1));
            result = Type::Boolean;
            break;
        case Op::Negate:
            require(type(0) == Type::Number);
            break;
        case Op::Add:
            require(type(0) == type(1) && (type(0) == Type::Text || type(0) == Type::Number));
            result = type(0);
            break;
        case Op::Subtract:
        case Op::Multiply:
        case Op::Divide:
        case Op::Modulo:
            require(type(0) == Type::Number && type(1) == Type::Number);
            break;
        }
        return add(Node{at, result, op, args});
    }

    PhraseTemplateProgram& program_;
    std::string_view source_;
    std::size_t index_;
    Bindings names_;
    std::size_t pos_ = 0;
};

std::string rendered(const Value& value) {
    if (const auto* text = std::get_if<std::string>(&value)) return *text;
    if (const auto* number = std::get_if<double>(&value)) return number_text(*number);
    return std::get<bool>(value) ? "true" : "false";
}

template <typename T>
int compare(const T& a, const T& b) {
    return a == b ? 0 : a < b ? -1 : 1;
}

int compare_values(const Value& a, const Value& b) {
    if (const auto* text = std::get_if<std::string>(&a))
        return text->compare(std::get<std::string>(b));
    if (const auto* number = std::get_if<double>(&a)) return compare(*number, std::get<double>(b));
    if (const auto* flag = std::get_if<bool>(&a)) return compare(*flag, std::get<bool>(b));
    const auto key = [](const std::tm& t) {
        return std::tie(t.tm_year, t.tm_mon, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    };
    return compare(key(std::get<std::tm>(a)), key(std::get<std::tm>(b)));
}

int integer(double n, int minimum, int maximum, Location at) {
    if (n < minimum || n > maximum || n != std::trunc(n)) fail(at, "phrases.template_error_number");
    return static_cast<int>(n);
}

std::string replaced(std::string_view rest, std::string_view from, std::string_view to,
                     Location at) {
    if (from.empty()) fail(at, "phrases.template_error_find");
    std::string result;
    for (;;) {
        const auto pos = rest.find(from);
        append(result, rest.substr(0, pos), at);
        if (pos == std::string_view::npos) return result;
        append(result, to, at);
        rest.remove_prefix(pos + from.size());
    }
}

std::string change_case(const std::string& text, bool upper, Location at) {
    if (text.empty()) return {};
    // The input has already been validated. UTF-16 never takes more code units than UTF-8.
    std::wstring wide(text.size(), L'\0');
    const auto count = static_cast<int>(text.size());
    const int size =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), count, wide.data(), count);
    const DWORD flags = upper ? LCMAP_UPPERCASE : LCMAP_LOWERCASE;
    const int length = LCMapStringEx(LOCALE_NAME_INVARIANT, flags, wide.data(), size, nullptr, 0,
                                     nullptr, nullptr, 0);
    if (length <= 0 || static_cast<std::size_t>(length) > kMaxPhraseTemplateOutputBytes)
        fail(at, "phrases.template_error_invalid_text");
    std::wstring mapped(static_cast<std::size_t>(length), L'\0');
    if (!LCMapStringEx(LOCALE_NAME_INVARIANT, flags, wide.data(), size, mapped.data(), length,
                       nullptr, nullptr, 0))
        fail(at, "phrases.template_error_invalid_text");
    const auto bytes =
        WideCharToMultiByte(CP_UTF8, 0, mapped.data(), length, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0 || static_cast<std::size_t>(bytes) > kMaxPhraseTemplateOutputBytes)
        fail(at, "phrases.template_error_too_long");
    std::string result(static_cast<std::size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, mapped.data(), length, result.data(), bytes, nullptr, nullptr);
    return result;
}

// One evaluation frame per lookup. Data is memoized by node index, including shared
// definitions. Short-circuit operators never evaluate nodes in the other branch.
class Evaluation {
public:
    Evaluation(const PhraseTemplateProgram& program, const std::tm& now)
        : program_(program)
        , values_(program.nodes.size())
        , valid_(valid_clock(now)) {
        if (valid_) {
            now_ = phrase_calendar::shift_days(now, 0);
            today_ = now_;
            today_.tm_hour = today_.tm_min = today_.tm_sec = 0;
        }
    }

    std::string render(std::size_t i) {
        std::string out;
        for (const auto id : program_.outputs[i]) {
            append(out, rendered(value(id)), program_.nodes[id].at);
        }
        if (out.find_first_not_of(" \t\r\n") == std::string::npos) fail({i + 1, 0}, "phrases.template_error_empty");
        return out;
    }

private:
    const Value& value(std::size_t id) {
        const auto& node = program_.nodes[id];
        if (node.op == Op::Literal) return node.literal;
        if (!values_[id]) {
            Value v = calculate(node);
            if (const auto* text = std::get_if<std::string>(&v)) {
                if (text->size() > work_left_) fail(node.at, "phrases.template_error_too_long");
                work_left_ -= text->size();
            }
            values_[id] = std::move(v);
        }
        return *values_[id];
    }

    Value calculate(const Node& node) {
        const auto at = node.at;
        auto arg = [&](int index) -> const Value& { return value(node.args[index]); };
        auto number = [&](int i) { return std::get<double>(arg(i)); };
        auto flag = [&](int i) { return std::get<bool>(arg(i)); };
        auto text = [&](int i) -> const std::string& { return std::get<std::string>(arg(i)); };
        auto date = [&](int i) -> const std::tm& { return std::get<std::tm>(arg(i)); };
        switch (node.op) {
        case Op::Literal:
            return node.literal;
        case Op::Today:
        case Op::Now:
        case Op::Weekday:
            if (!valid_) fail(at, "phrases.template_error_date");
            if (node.op == Op::Today) return today_;
            if (node.op == Op::Now) return now_;
            return weekday(today_, integer(number(0), -525000, 525000, at),
                           integer(number(1), 1, 7, at), at);
        case Op::AddDays:
            return shifted(date(0), integer(number(1), -3660000, 3660000, at), at);
        case Op::DayOfWeek:
            return static_cast<double>(week_day(date(0)));
        case Op::Hour:
            return static_cast<double>(date(0).tm_hour);
        case Op::Quarter:
            return static_cast<double>(date(0).tm_mon / 3 + 1);
        case Op::MonthEnd: {
            const auto& t = date(0);
            const auto next = phrase_calendar::shift_days(t, 32 - t.tm_mday);
            return shifted(next, -next.tm_mday, at);
        }
        case Op::DaysBetween: {
            auto serial = [](const std::tm& t) {
                return phrase_calendar::days_from_civil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
            };
            return static_cast<double>(serial(date(1)) - serial(date(0)));
        }
        case Op::Format:
            return formatted(date(0), program_.nodes[node.args[0]].type == Type::DateTime, text(1),
                             at);
        case Op::If:
            return flag(0) ? arg(1) : arg(2);
        case Op::PadLeft: {
            const std::string original = rendered(arg(0));
            const auto width =
                static_cast<std::size_t>(integer(number(1), 0, kMaxPhraseTemplateOutputBytes, at));
            if (char_count(text(2)) != 1) fail(at, "phrases.template_error_padding");
            std::string result;
            for (auto count = char_count(original); count < width; ++count)
                append(result, text(2), at);
            append(result, original, at);
            return result;
        }
        case Op::Replace:
            return replaced(text(0), text(1), text(2), at);
        case Op::Upper:
        case Op::Lower:
            return change_case(text(0), node.op == Op::Upper, at);
        case Op::Not:
            return !flag(0);
        case Op::And:
            return flag(0) && flag(1);
        case Op::Or:
            return flag(0) || flag(1);
        case Op::Less:
            return compare_values(arg(0), arg(1)) < 0;
        case Op::LessEqual:
            return compare_values(arg(0), arg(1)) <= 0;
        case Op::Greater:
            return compare_values(arg(0), arg(1)) > 0;
        case Op::GreaterEqual:
            return compare_values(arg(0), arg(1)) >= 0;
        case Op::Equal:
            return compare_values(arg(0), arg(1)) == 0;
        case Op::NotEqual:
            return compare_values(arg(0), arg(1)) != 0;
        case Op::Negate:
            return -number(0);
        case Op::Add:
            if (node.type == Type::Text) {
                std::string result = text(0);
                append(result, text(1), at);
                return result;
            }
            return checked(number(0) + number(1), at);
        case Op::Subtract:
            return checked(number(0) - number(1), at);
        case Op::Multiply:
            return checked(number(0) * number(1), at);
        case Op::Divide:
            if (number(1) == 0) fail(at, "phrases.template_error_divide");
            return checked(number(0) / number(1), at);
        case Op::Modulo:
            if (number(1) == 0) fail(at, "phrases.template_error_divide");
            // A binary fmod would give 0.1 for 0.3 % 0.1 after rounding.
            return static_cast<double>(std::llround(number(0) * kScale) %
                                       std::llround(number(1) * kScale)) /
                   kScale;
        }
        fail(at, "phrases.template_error_syntax");
    }

    const PhraseTemplateProgram& program_;
    std::vector<std::optional<Value>> values_;
    std::size_t work_left_ = kMaxWorkBytes;
    bool valid_;
    std::tm now_{};
    std::tm today_{};
};

void push_source(PhraseTemplateProgram& program, std::string_view source, std::size_t& remaining) {
    Location start{program.sources.size(), 0};
    if (source.size() > remaining) fail(start, "phrases.template_error_too_long");
    remaining -= source.size();
    if (!source.empty() && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, source.data(),
                                                static_cast<int>(source.size()), nullptr, 0))
        fail(start, "phrases.template_error_invalid_text");
    std::string& normalized = program.sources.emplace_back();
    normalized.reserve(source.size());
    for (std::size_t i = 0; i < source.size(); ++i) {
        const char c = source[i];
        if (c == '\r') {
            normalized.push_back('\n');
            if (i + 1 < source.size() && source[i + 1] == '\n') ++i;
        } else if (static_cast<unsigned char>(c) < 32 && c != '\n' && c != '\t') {
            fail({start.output, normalized.size()}, "phrases.template_error_invalid_text");
        } else
            normalized.push_back(c);
    }
}

// Consume an optional delimiter only after matching a complete syllable. The final
// syllable must still match exactly, so trailing and duplicate delimiters cannot match.
bool take_syllable(std::string_view& code, std::string_view syllable) {
    if (code.substr(0, syllable.size()) != syllable) return false;
    code.remove_prefix(syllable.size());
    if (!code.empty() && code.front() == '\'') code.remove_prefix(1);
    return true;
}

} // namespace

CompiledPhraseTemplate compile_phrase_template(std::string_view definitions,
                                               const std::vector<std::string>& outputs,
                                               PhraseTemplateError* error) {
    if (error) *error = {};
    auto program = std::make_shared<PhraseTemplateProgram>();
    try {
        if (outputs.empty() || outputs.size() > kMaxPhraseTemplateOutputs)
            fail({0, 0}, "phrases.template_error_empty");
        std::size_t remaining = kMaxPhraseTemplateSourceBytes;
        push_source(*program, definitions, remaining);
        for (const auto& source : outputs)
            push_source(*program, source, remaining);
        const auto shared = Parser(*program, 0, {}).definitions();
        for (std::size_t i = 1; i < program->sources.size(); ++i) {
            program->outputs.push_back(Parser(*program, i, shared).output());
        }
        return program;
    } catch (const Failure& failure) {
        report(*program, failure, error);
        return {};
    }
}

std::vector<std::string> evaluate_phrase_template(const CompiledPhraseTemplate& program,
                                                  const std::tm& now, PhraseTemplateError* error) {
    if (error) *error = {};
    if (!program) {
        if (error) error->key = "phrases.template_error_syntax";
        return {};
    }
    Evaluation frame(*program, now);
    std::vector<std::string> results(program->outputs.size());
    for (std::size_t i = 0; i < results.size(); ++i) {
        try {
            results[i] = frame.render(i);
        } catch (const Failure& failure) {
            report(*program, failure, error);
        }
    }
    return results;
}

std::string relative_date_phrase(std::string_view code, const std::tm& now) {
    // The longest supported reading is shang'ge'xing'qi'tian.
    if (code.size() < 6 || code.size() > 21) return {};
    std::optional<int> shift;
    if (take_syllable(code, "qian"))
        shift = -2;
    else if (take_syllable(code, "zuo"))
        shift = -1;
    else if (take_syllable(code, "jin"))
        shift = 0;
    else if (take_syllable(code, "ming"))
        shift = 1;
    else if (take_syllable(code, "hou"))
        shift = 2;
    int week = 0, day = 0;
    if (shift) {
        if (code != "tian") return {};
    } else {
        if (take_syllable(code, "shang"))
            week = -1;
        else if (take_syllable(code, "xia"))
            week = 1;
        else if (!take_syllable(code, "ben") && !take_syllable(code, "zhe"))
            return {};
        if (!take_syllable(code, "zhou")) {
            if (week) take_syllable(code, "ge");
            if (!take_syllable(code, "xing") || !take_syllable(code, "qi")) return {};
        }
        static constexpr std::string_view names[] = {"yi", "er",  "san", "si",
                                                     "wu", "liu", "ri",  "tian"};
        for (int i = 0; i < 8; ++i) {
            if (code == names[i]) day = (std::min)(i + 1, 7);
        }
        if (day == 0) return {};
    }
    if (!valid_clock(now)) return {};
    try {
        const auto date = phrase_calendar::shift_days(now, 0);
        const auto selected = shift ? shifted(date, *shift, {}) : weekday(date, week, day, {});
        return formatted(selected, false, "YYYY年M月D日 dddd", {});
    } catch (const Failure&) {
        return {};
    }
}

} // namespace cxxime
