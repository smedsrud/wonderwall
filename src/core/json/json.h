#pragma once

// Minimal, strict JSON for WonderWall profiles. Standard library only.
//
// Strict on purpose, because profiles are files from outside the program:
// no comments, no trailing commas, no duplicate keys, no NaN/Infinity, no
// leading zeros, UTF-8 validated, bounded depth and size. Number parsing and
// printing never depend on the C locale (a Norwegian locale uses ',').

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ww::json {

struct Limits {
    std::size_t maxBytes = 1024 * 1024;
    int maxDepth = 32;
    std::size_t maxStringBytes = 64 * 1024;
    std::size_t maxElements = 100000; // array items + object members, in total
};

class Value {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };
    using Array = std::vector<Value>;
    using Object = std::vector<std::pair<std::string, Value>>; // keeps order

    Value() = default;
    static Value boolean(bool value);
    static Value number(double value);
    static Value string(std::string value);
    static Value array(Array items = {});
    static Value object(Object members = {});

    Type type() const noexcept { return type_; }
    bool isNull() const noexcept { return type_ == Type::Null; }
    bool isBool() const noexcept { return type_ == Type::Bool; }
    bool isNumber() const noexcept { return type_ == Type::Number; }
    bool isString() const noexcept { return type_ == Type::String; }
    bool isArray() const noexcept { return type_ == Type::Array; }
    bool isObject() const noexcept { return type_ == Type::Object; }

    bool asBool() const noexcept { return bool_; }
    double asNumber() const noexcept { return number_; }
    const std::string &asString() const noexcept { return string_; }
    const Array &asArray() const noexcept { return array_; }
    const Object &asObject() const noexcept { return object_; }

    // Object member lookup; nullptr if missing or not an object.
    const Value *find(std::string_view key) const noexcept;

    // Builders.
    void push(Value item);
    void set(std::string key, Value value);

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    double number_ = 0.0;
    std::string string_;
    Array array_;
    Object object_;
};

bool parse(std::string_view text, Value *out, std::string *error = nullptr,
           const Limits &limits = Limits());

// Pretty-printed with two-space indent and a trailing newline.
std::string serialize(const Value &value);

// Shortest round-trip text for a finite double, locale independent.
std::string formatNumber(double value);

// Reads a value as an exact int (rejects fractions and out-of-range values).
bool readInt(const Value *value, int *out);

} // namespace ww::json
