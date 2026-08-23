#pragma once

#include <string>
#include <utility>
#include <variant>

namespace th {

/// Error value carried by Result. Kept deliberately small: a message that is
/// meaningful to a user plus an optional machine readable code.
struct Error
{
    std::string message;
    int code = 0;

    Error() = default;
    explicit Error(std::string text, int errorCode = 0) : message(std::move(text)), code(errorCode) {}
};

/// Minimal expected-like type. Parsers return Result<T> at their public
/// boundary; inside a parser exceptions (ReadError) are fine.
template <typename T>
class Result
{
public:
    Result(T value) : m_value(std::move(value)) {}
    Result(Error error) : m_value(std::move(error)) {}

    [[nodiscard]] bool ok() const { return std::holds_alternative<T>(m_value); }
    explicit operator bool() const { return ok(); }

    [[nodiscard]] T& value() { return std::get<T>(m_value); }
    [[nodiscard]] const T& value() const { return std::get<T>(m_value); }
    [[nodiscard]] T& operator*() { return value(); }
    [[nodiscard]] const T& operator*() const { return value(); }
    [[nodiscard]] T* operator->() { return &value(); }
    [[nodiscard]] const T* operator->() const { return &value(); }

    [[nodiscard]] const Error& error() const { return std::get<Error>(m_value); }

    [[nodiscard]] T valueOr(T fallback) const { return ok() ? value() : std::move(fallback); }

private:
    std::variant<T, Error> m_value;
};

/// Result without a value.
class Status
{
public:
    Status() = default;
    Status(Error error) : m_error(std::move(error)), m_failed(true) {}

    [[nodiscard]] bool ok() const { return !m_failed; }
    explicit operator bool() const { return ok(); }
    [[nodiscard]] const Error& error() const { return m_error; }

    static Status success() { return Status(); }

private:
    Error m_error;
    bool m_failed = false;
};

} // namespace th
