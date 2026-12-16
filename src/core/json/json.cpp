#include "core/json/json.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <locale>
#include <sstream>
#include <system_error>

// libc++ (Apple) lacks floating-point from_chars/to_chars on many versions;
// it then does not define __cpp_lib_to_chars and we use locale-free streams.
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L && !defined(WW_JSON_NO_CHARCONV)
#define WW_JSON_CHARCONV 1
#else
#define WW_JSON_CHARCONV 0
#endif

namespace ww::json {

Value Value::boolean(bool value)
{
    Value v;
    v.type_ = Type::Bool;
    v.bool_ = value;
    return v;
}

Value Value::number(double value)
{
    Value v;
    v.type_ = Type::Number;
    v.number_ = value;
    return v;
}

Value Value::string(std::string value)
{
    Value v;
    v.type_ = Type::String;
    v.string_ = std::move(value);
    return v;
}

Value Value::array(Array items)
{
    Value v;
    v.type_ = Type::Array;
    v.array_ = std::move(items);
    return v;
}

Value Value::object(Object members)
{
    Value v;
    v.type_ = Type::Object;
    v.object_ = std::move(members);
    return v;
}

const Value *Value::find(std::string_view key) const noexcept
{
    if (type_ != Type::Object)
        return nullptr;
    for (const auto &[name, value] : object_) {
        if (name == key)
            return &value;
    }
    return nullptr;
}

void Value::push(Value item)
{
    type_ = Type::Array;
    array_.push_back(std::move(item));
}

void Value::set(std::string key, Value value)
{
    type_ = Type::Object;
    for (auto &member : object_) {
        if (member.first == key) {
            member.second = std::move(value);
            return;
        }
    }
    object_.emplace_back(std::move(key), std::move(value));
}

namespace {

bool parseDouble(std::string_view text, double *out)
{
#if WW_JSON_CHARCONV
    const auto result = std::from_chars(text.data(), text.data() + text.size(), *out);
    return result.ec == std::errc() && result.ptr == text.data() + text.size();
#else
    std::istringstream in{std::string(text)};
    in.imbue(std::locale::classic());
    in >> *out;
    return !in.fail() && in.peek() == std::char_traits<char>::eof();
#endif
}

class Parser {
public:
    Parser(std::string_view text, const Limits &limits) : text_(text), limits_(limits) {}

    bool run(Value *out, std::string *error)
    {
        if (text_.size() > limits_.maxBytes)
            return fail("document is larger than the size limit");
        // An optional UTF-8 byte order mark is tolerated (Windows editors add it).
        if (text_.substr(0, 3) == "\xEF\xBB\xBF")
            pos_ = 3;
        skipWhitespace();
        if (!parseValue(out, 0))
            return report(error);
        skipWhitespace();
        if (pos_ != text_.size()) {
            fail("unexpected data after the document");
            return report(error);
        }
        return true;
    }

private:
    bool report(std::string *error) const
    {
        if (error)
            *error = "JSON error at byte " + std::to_string(errorPos_) + ": " + message_;
        return false;
    }

    bool fail(const char *message)
    {
        if (message_.empty()) {
            message_ = message;
            errorPos_ = pos_;
        }
        return false;
    }

    bool atEnd() const { return pos_ >= text_.size(); }
    char peek() const { return atEnd() ? '\0' : text_[pos_]; }

    void skipWhitespace()
    {
        while (!atEnd() && (text_[pos_] == ' ' || text_[pos_] == '\t' || text_[pos_] == '\n' ||
                            text_[pos_] == '\r'))
            ++pos_;
    }

    bool literal(std::string_view word)
    {
        if (text_.substr(pos_, word.size()) != word)
            return fail("invalid literal");
        pos_ += word.size();
        return true;
    }

    bool countElement()
    {
        if (++elements_ > limits_.maxElements)
            return fail("too many elements");
        return true;
    }

    bool parseValue(Value *out, int depth)
    {
        if (depth > limits_.maxDepth)
            return fail("nesting is too deep");
        switch (peek()) {
        case '{': return parseObject(out, depth);
        case '[': return parseArray(out, depth);
        case '"': {
            std::string s;
            if (!parseString(&s))
                return false;
            *out = Value::string(std::move(s));
            return true;
        }
        case 't': *out = Value::boolean(true); return literal("true");
        case 'f': *out = Value::boolean(false); return literal("false");
        case 'n': *out = Value(); return literal("null");
        default: return parseNumber(out);
        }
    }

    bool parseObject(Value *out, int depth)
    {
        ++pos_; // '{'
        Value::Object members;
        skipWhitespace();
        if (peek() == '}') {
            ++pos_;
            *out = Value::object(std::move(members));
            return true;
        }
        for (;;) {
            skipWhitespace();
            if (peek() != '"')
                return fail("expected a string key");
            std::string key;
            if (!parseString(&key))
                return false;
            for (const auto &member : members) {
                if (member.first == key)
                    return fail("duplicate key");
            }
            skipWhitespace();
            if (peek() != ':')
                return fail("expected ':'");
            ++pos_;
            skipWhitespace();
            Value value;
            if (!countElement() || !parseValue(&value, depth + 1))
                return false;
            members.emplace_back(std::move(key), std::move(value));
            skipWhitespace();
            if (peek() == ',') {
                ++pos_;
                continue;
            }
            if (peek() == '}') {
                ++pos_;
                *out = Value::object(std::move(members));
                return true;
            }
            return fail("expected ',' or '}'");
        }
    }

    bool parseArray(Value *out, int depth)
    {
        ++pos_; // '['
        Value::Array items;
        skipWhitespace();
        if (peek() == ']') {
            ++pos_;
            *out = Value::array(std::move(items));
            return true;
        }
        for (;;) {
            skipWhitespace();
            Value item;
            if (!countElement() || !parseValue(&item, depth + 1))
                return false;
            items.push_back(std::move(item));
            skipWhitespace();
            if (peek() == ',') {
                ++pos_;
                continue;
            }
            if (peek() == ']') {
                ++pos_;
                *out = Value::array(std::move(items));
                return true;
            }
            return fail("expected ',' or ']'");
        }
    }

    bool parseHex4(std::uint32_t *out)
    {
        if (text_.size() - pos_ < 4)
            return fail("truncated \\u escape");
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[pos_++];
            value <<= 4;
            if (c >= '0' && c <= '9') value |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') value |= static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') value |= static_cast<std::uint32_t>(c - 'A' + 10);
            else return fail("invalid \\u escape");
        }
        *out = value;
        return true;
    }

    static void appendUtf8(std::string *s, std::uint32_t cp)
    {
        if (cp < 0x80) {
            s->push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            s->push_back(static_cast<char>(0xC0 | (cp >> 6)));
            s->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            s->push_back(static_cast<char>(0xE0 | (cp >> 12)));
            s->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            s->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            s->push_back(static_cast<char>(0xF0 | (cp >> 18)));
            s->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            s->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            s->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    // Validates one UTF-8 sequence starting at pos_ and copies it.
    bool copyUtf8(std::string *s)
    {
        const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text_[i]); };
        const unsigned char lead = byte(pos_);
        int length = 0;
        std::uint32_t cp = 0;
        if (lead >= 0xC2 && lead <= 0xDF) { length = 2; cp = lead & 0x1F; }
        else if (lead >= 0xE0 && lead <= 0xEF) { length = 3; cp = lead & 0x0F; }
        else if (lead >= 0xF0 && lead <= 0xF4) { length = 4; cp = lead & 0x07; }
        else return fail("invalid UTF-8");
        if (text_.size() - pos_ < static_cast<std::size_t>(length))
            return fail("truncated UTF-8");
        for (int i = 1; i < length; ++i) {
            const unsigned char c = byte(pos_ + static_cast<std::size_t>(i));
            if ((c & 0xC0) != 0x80)
                return fail("invalid UTF-8");
            cp = (cp << 6) | (c & 0x3F);
        }
        // Reject overlong forms, surrogates and values beyond U+10FFFF.
        if ((length == 3 && cp < 0x800) || (length == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
            (cp >= 0xD800 && cp <= 0xDFFF))
            return fail("invalid UTF-8");
        s->append(text_.substr(pos_, static_cast<std::size_t>(length)));
        pos_ += static_cast<std::size_t>(length);
        return true;
    }

    bool parseString(std::string *out)
    {
        ++pos_; // opening quote
        std::string s;
        for (;;) {
            if (atEnd())
                return fail("unterminated string");
            if (s.size() > limits_.maxStringBytes)
                return fail("string is longer than the limit");
            const unsigned char c = static_cast<unsigned char>(text_[pos_]);
            if (c == '"') {
                ++pos_;
                *out = std::move(s);
                return true;
            }
            if (c < 0x20)
                return fail("control character in string");
            if (c >= 0x80) {
                if (!copyUtf8(&s))
                    return false;
                continue;
            }
            if (c != '\\') {
                s.push_back(static_cast<char>(c));
                ++pos_;
                continue;
            }
            ++pos_;
            if (atEnd())
                return fail("unterminated escape");
            const char e = text_[pos_++];
            switch (e) {
            case '"': s.push_back('"'); break;
            case '\\': s.push_back('\\'); break;
            case '/': s.push_back('/'); break;
            case 'b': s.push_back('\b'); break;
            case 'f': s.push_back('\f'); break;
            case 'n': s.push_back('\n'); break;
            case 'r': s.push_back('\r'); break;
            case 't': s.push_back('\t'); break;
            case 'u': {
                std::uint32_t cp = 0;
                if (!parseHex4(&cp))
                    return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    std::uint32_t low = 0;
                    if (text_.substr(pos_, 2) != "\\u")
                        return fail("unpaired surrogate");
                    pos_ += 2;
                    if (!parseHex4(&low) || low < 0xDC00 || low > 0xDFFF)
                        return fail("unpaired surrogate");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    return fail("unpaired surrogate");
                }
                if (cp == 0)
                    return fail("NUL character in string"); // would truncate C APIs
                appendUtf8(&s, cp);
                break;
            }
            default:
                return fail("invalid escape");
            }
        }
    }

    bool parseNumber(Value *out)
    {
        const std::size_t start = pos_;
        if (peek() == '-')
            ++pos_;
        if (peek() == '0') {
            ++pos_;
        } else if (peek() >= '1' && peek() <= '9') {
            while (peek() >= '0' && peek() <= '9')
                ++pos_;
        } else {
            return fail("invalid value");
        }
        if (peek() == '.') {
            ++pos_;
            if (!(peek() >= '0' && peek() <= '9'))
                return fail("invalid number");
            while (peek() >= '0' && peek() <= '9')
                ++pos_;
        }
        if (peek() == 'e' || peek() == 'E') {
            ++pos_;
            if (peek() == '+' || peek() == '-')
                ++pos_;
            if (!(peek() >= '0' && peek() <= '9'))
                return fail("invalid number");
            while (peek() >= '0' && peek() <= '9')
                ++pos_;
        }
        double value = 0.0;
        if (!parseDouble(text_.substr(start, pos_ - start), &value) || !std::isfinite(value)) {
            pos_ = start;
            return fail("number is out of range");
        }
        *out = Value::number(value);
        return true;
    }

    std::string_view text_;
    const Limits &limits_;
    std::size_t pos_ = 0;
    std::size_t elements_ = 0;
    std::string message_;
    std::size_t errorPos_ = 0;
};

void escapeString(const std::string &s, std::string *out)
{
    static const char hex[] = "0123456789abcdef";
    out->push_back('"');
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"': *out += "\\\""; break;
        case '\\': *out += "\\\\"; break;
        case '\n': *out += "\\n"; break;
        case '\r': *out += "\\r"; break;
        case '\t': *out += "\\t"; break;
        default:
            if (c < 0x20) {
                *out += "\\u00";
                out->push_back(hex[c >> 4]);
                out->push_back(hex[c & 0xF]);
            } else {
                out->push_back(ch);
            }
        }
    }
    out->push_back('"');
}

void write(const Value &value, int indent, std::string *out)
{
    const auto newline = [&](int level) {
        out->push_back('\n');
        out->append(static_cast<std::size_t>(level) * 2, ' ');
    };
    switch (value.type()) {
    case Value::Type::Null: *out += "null"; break;
    case Value::Type::Bool: *out += value.asBool() ? "true" : "false"; break;
    case Value::Type::Number: *out += formatNumber(value.asNumber()); break;
    case Value::Type::String: escapeString(value.asString(), out); break;
    case Value::Type::Array: {
        const auto &items = value.asArray();
        if (items.empty()) {
            *out += "[]";
            break;
        }
        out->push_back('[');
        for (std::size_t i = 0; i < items.size(); ++i) {
            newline(indent + 1);
            write(items[i], indent + 1, out);
            if (i + 1 < items.size())
                out->push_back(',');
        }
        newline(indent);
        out->push_back(']');
        break;
    }
    case Value::Type::Object: {
        const auto &members = value.asObject();
        if (members.empty()) {
            *out += "{}";
            break;
        }
        out->push_back('{');
        for (std::size_t i = 0; i < members.size(); ++i) {
            newline(indent + 1);
            escapeString(members[i].first, out);
            *out += ": ";
            write(members[i].second, indent + 1, out);
            if (i + 1 < members.size())
                out->push_back(',');
        }
        newline(indent);
        out->push_back('}');
        break;
    }
    }
}

} // namespace

bool parse(std::string_view text, Value *out, std::string *error, const Limits &limits)
{
    Value result;
    Parser parser(text, limits);
    if (!parser.run(&result, error))
        return false;
    if (out)
        *out = std::move(result);
    return true;
}

std::string serialize(const Value &value)
{
    std::string out;
    write(value, 0, &out);
    out.push_back('\n');
    return out;
}

std::string formatNumber(double value)
{
    if (!std::isfinite(value))
        return "null"; // JSON has no NaN/Infinity
    if (value == std::trunc(value) && std::fabs(value) < 1e15) {
        return std::to_string(static_cast<long long>(value));
    }
#if WW_JSON_CHARCONV
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, value);
    return std::string(buffer, result.ptr);
#else
    // Shortest precision that reads back to exactly the same double.
    std::string text;
    for (int precision = 1; precision <= 17; ++precision) {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out.precision(precision);
        out << value;
        text = out.str();
        double back = 0.0;
        if (parseDouble(text, &back) && back == value)
            break;
    }
    return text;
#endif
}

bool readInt(const Value *value, int *out)
{
    if (!value || !value->isNumber())
        return false;
    const double number = value->asNumber();
    if (std::trunc(number) != number ||
        number < static_cast<double>(std::numeric_limits<int>::min()) ||
        number > static_cast<double>(std::numeric_limits<int>::max()))
        return false;
    *out = static_cast<int>(number);
    return true;
}

} // namespace ww::json
