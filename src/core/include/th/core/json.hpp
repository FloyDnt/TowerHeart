#pragma once

#include <th/core/result.hpp>

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace th::json {

/// Small JSON document model: enough for project files, caches and
/// exporter side-car files. Objects keep insertion order.
class Value
{
public:
    enum class Type
    {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object
    };

    using Array = std::vector<Value>;
    using Object = std::vector<std::pair<std::string, Value>>;

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool b) : m_type(Type::Bool), m_bool(b) {}
    Value(int n) : m_type(Type::Number), m_number(n) {}
    Value(unsigned n) : m_type(Type::Number), m_number(n) {}
    Value(long long n) : m_type(Type::Number), m_number(static_cast<double>(n)) {}
    Value(unsigned long long n) : m_type(Type::Number), m_number(static_cast<double>(n)) {}
    Value(double n) : m_type(Type::Number), m_number(n) {}
    Value(const char* s) : m_type(Type::String), m_string(s) {}
    Value(std::string s) : m_type(Type::String), m_string(std::move(s)) {}
    Value(std::string_view s) : m_type(Type::String), m_string(s) {}
    Value(Array a) : m_type(Type::Array), m_array(std::move(a)) {}
    Value(Object o) : m_type(Type::Object), m_object(std::move(o)) {}

    [[nodiscard]] static Value array() { return Value(Array{}); }
    [[nodiscard]] static Value object() { return Value(Object{}); }

    [[nodiscard]] Type type() const { return m_type; }
    [[nodiscard]] bool isNull() const { return m_type == Type::Null; }
    [[nodiscard]] bool isBool() const { return m_type == Type::Bool; }
    [[nodiscard]] bool isNumber() const { return m_type == Type::Number; }
    [[nodiscard]] bool isString() const { return m_type == Type::String; }
    [[nodiscard]] bool isArray() const { return m_type == Type::Array; }
    [[nodiscard]] bool isObject() const { return m_type == Type::Object; }

    [[nodiscard]] bool asBool(bool fallback = false) const { return isBool() ? m_bool : fallback; }
    [[nodiscard]] double asNumber(double fallback = 0) const { return isNumber() ? m_number : fallback; }
    [[nodiscard]] long long asInt(long long fallback = 0) const
    {
        return isNumber() ? static_cast<long long>(m_number) : fallback;
    }
    [[nodiscard]] const std::string& asString() const { return m_string; }
    [[nodiscard]] std::string asString(std::string_view fallback) const
    {
        return isString() ? m_string : std::string(fallback);
    }
    [[nodiscard]] const Array& asArray() const { return m_array; }
    [[nodiscard]] Array& asArray() { return m_array; }
    [[nodiscard]] const Object& asObject() const { return m_object; }
    [[nodiscard]] Object& asObject() { return m_object; }

    /// Object member access; `get` returns a null value for missing keys.
    [[nodiscard]] const Value& get(std::string_view key) const;
    [[nodiscard]] bool has(std::string_view key) const;
    Value& set(std::string key, Value value);
    void push(Value value);

    [[nodiscard]] size_t size() const { return isArray() ? m_array.size() : isObject() ? m_object.size() : 0; }

private:
    Type m_type = Type::Null;
    bool m_bool = false;
    double m_number = 0;
    std::string m_string;
    Array m_array;
    Object m_object;
};

/// One document; a UTF-8 byte order mark at the very start of `text` is
/// skipped, as a text editor may save one in front of a project or a recipe.
[[nodiscard]] Result<Value> parse(std::string_view text);
[[nodiscard]] std::string stringify(const Value& value, bool pretty = true);

} // namespace th::json
